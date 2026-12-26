//! Local, trusted fixtures only. Narrow Cairo 1 host for measured entry points.
//! The public cairo-vm crate performs every instruction and builtin deduction.
use cairo_vm::cairo_run::Cairo0RunConfig;
use cairo_vm::types::builtin_name::BuiltinName;
use cairo_vm::types::program::Program;
use cairo_vm::types::relocatable::{MaybeRelocatable as Cell, Relocatable as Addr};
use cairo_vm::vm::runners::cairo_runner::CairoRunner;
use cairo_vm::vm::vm_core::VirtualMachine as Vm;
use cairo_vm::Felt252 as Felt;
use num_bigint::BigUint;
use num_integer::Integer;
use serde_json::{json, Value};
use std::io::{self, BufRead, Write};
use std::rc::Rc;
use std::time::Instant;

#[cfg(feature = "perseverance")]
#[path = "live/blocks.rs"]
mod blocks;
#[cfg(feature = "perseverance")]
#[path = "live/window.rs"]
mod window;
#[path = "live/routes.rs"]
mod routes;

fn number(x: &Value) -> usize {
    x.as_u64().unwrap().try_into().unwrap()
}

fn decimal(x: &Value) -> Felt {
    Felt::from_dec_str(x.as_str().unwrap()).unwrap()
}

fn pointer(x: &Value) -> Addr {
    (number(&x[0]) as isize, number(&x[1])).into()
}

fn at(base: Addr, offset: usize) -> Addr {
    (base + offset).unwrap()
}

fn input(vm: &Vm, p: Addr) -> Felt {
    *vm.get_integer(p).unwrap()
}

fn put(vm: &mut Vm, p: Addr, value: impl Into<Cell>) {
    vm.insert_value(p, value).unwrap();
}

fn span(vm: &Vm, p: Addr) -> Vec<Felt> {
    let start = vm.get_relocatable(p).unwrap();
    let end = vm.get_relocatable(at(p, 1)).unwrap();
    let n = (end - start).unwrap();
    (0..n).map(|i| input(vm, at(start, i))).collect()
}

#[derive(Clone, Copy)]
struct Reference {
    ap: bool,
    offset: isize,
}

impl Reference {
    fn parse(x: &Value) -> Self {
        let ap = match x["register"].as_str().unwrap() {
            "AP" => true,
            "FP" => false,
            _ => panic!("unknown register"),
        };
        Self {
            ap,
            offset: x["offset"].as_i64().unwrap().try_into().unwrap(),
        }
    }

    fn addr(self, vm: &Vm) -> Addr {
        let base = if self.ap { vm.get_ap() } else { vm.get_fp() };
        (1, base.offset.checked_add_signed(self.offset).unwrap()).into()
    }
}

enum Operand {
    Immediate(Felt),
    Read(Reference),
    Binary(Reference, bool, Box<Operand>),
}

impl Operand {
    fn parse(x: &Value) -> Self {
        if let Some(v) = x.get("Immediate") {
            let raw = v.as_str().unwrap();
            Self::Immediate(match raw.strip_prefix('-') {
                Some(unsigned) => -Felt::from_hex(unsigned).unwrap(),
                None => Felt::from_hex(raw).unwrap(),
            })
        } else if let Some(v) = x.get("Deref") {
            Self::Read(Reference::parse(v))
        } else {
            let pair = &x["BinOp"];
            let mul = match pair["op"].as_str().unwrap() {
                "Mul" => true,
                "Add" => false,
                _ => panic!("unsupported operation"),
            };
            Self::Binary(
                Reference::parse(&pair["a"]),
                mul,
                Box::new(Self::parse(&pair["b"])),
            )
        }
    }

    fn integer(&self, vm: &Vm) -> Felt {
        match self {
            Self::Immediate(x) => *x,
            Self::Read(r) => input(vm, r.addr(vm)),
            Self::Binary(r, mul, b) => {
                let x = input(vm, r.addr(vm));
                let y = b.integer(vm);
                if *mul {
                    x * y
                } else {
                    x + y
                }
            }
        }
    }

    fn system(&self, vm: &Vm) -> Addr {
        match self {
            Self::Read(r) => vm.get_relocatable(r.addr(vm)).unwrap(),
            Self::Binary(r, false, b) => {
                let base = vm.get_relocatable(r.addr(vm)).unwrap();
                at(base, b.integer(vm).try_into().unwrap())
            }
            _ => panic!("bad system operand"),
        }
    }
}

enum Hint {
    Unsupported,
    Alloc(Reference),
    Constant(Operand, Reference),
    Point(Reference, Reference),
    FieldSqrt(Operand, Reference),
    System(Operand),
    Compare(bool, Operand, Operand, Reference),
    Split(Operand, Operand, Operand, Reference, Reference),
    Div(Operand, Operand, Reference, Reference),
    Wide(Operand, Operand, Reference, Reference),
    Multi(Vec<Operand>, Vec<Operand>, Vec<Reference>, Vec<Reference>),
}

fn join(vm: &Vm, limbs: &[Operand]) -> BigUint {
    limbs.iter().rev().fold(BigUint::default(), |x, limb| {
        let value: u128 = limb.integer(vm).try_into().unwrap();
        (x << 128) + value
    })
}

fn split(vm: &mut Vm, output: &[Reference], mut value: BigUint) {
    let mask = BigUint::from(u128::MAX);
    for r in output {
        put(vm, r.addr(vm), Felt::from(&value & &mask));
        value >>= 128;
    }
    assert_eq!(value, BigUint::default());
}

impl Hint {
    fn parse(x: &Value) -> Self {
        let (name, f) = x.as_object().unwrap().iter().next().unwrap();
        let op = |k: &str| Operand::parse(&f[k]);
        let dst = |k: &str| Reference::parse(&f[k]);
        match name.as_str() {
            "AllocSegment" => Self::Alloc(dst("dst")),
            "AllocConstantSize" => Self::Constant(op("size"), dst("dst")),
            "RandomEcPoint" => Self::Point(dst("x"), dst("y")),
            "FieldSqrt" => Self::FieldSqrt(op("val"), dst("sqrt")),
            "SystemCall" => Self::System(op("system")),
            "TestLessThan" | "TestLessThanOrEqual" => Self::Compare(
                name == "TestLessThanOrEqual",
                op("lhs"),
                op("rhs"),
                dst("dst"),
            ),
            "LinearSplit" => {
                Self::Split(op("value"), op("scalar"), op("max_x"), dst("x"), dst("y"))
            }
            "DivMod" => Self::Div(op("lhs"), op("rhs"), dst("quotient"), dst("remainder")),
            "WideMul128" => Self::Wide(op("lhs"), op("rhs"), dst("high"), dst("low")),
            "Uint256DivMod" | "Uint512DivModByUint256" => {
                let width = if name == "Uint256DivMod" { 2 } else { 4 };
                Self::Multi(
                    (0..width).map(|i| op(&format!("dividend{i}"))).collect(),
                    (0..2).map(|i| op(&format!("divisor{i}"))).collect(),
                    (0..width).map(|i| dst(&format!("quotient{i}"))).collect(),
                    (0..2).map(|i| dst(&format!("remainder{i}"))).collect(),
                )
            }
            "Uint256SquareRoot" => Self::Unsupported,
            _ => panic!("unsupported hint {name}"),
        }
    }

    fn apply(&self, vm: &mut Vm, host: &mut Host) {
        match self {
            Self::Unsupported => panic!("unsupported hint reached"),
            Self::Alloc(dst) => {
                let base = vm.add_memory_segment();
                put(vm, dst.addr(vm), base);
            }
            Self::Constant(size, dst) => {
                let n: usize = size.integer(vm).try_into().unwrap();
                let base = host.constant.unwrap_or_else(|| vm.add_memory_segment());
                host.constant = Some(at(base, n));
                put(vm, dst.addr(vm), base);
            }
            Self::Point(x, y) => {
                let [px, py] =
                    host.chain.as_ref().unwrap().signed.as_ref().unwrap().points[host.point];
                host.point += 1;
                put(vm, x.addr(vm), px);
                put(vm, y.addr(vm), py);
            }
            Self::FieldSqrt(value, dst) => {
                let x = value.integer(vm);
                #[cfg(feature = "perseverance")]
                let root = cairo_vm::math_utils::field_sqrt_hint(&x).unwrap();
                #[cfg(not(feature = "perseverance"))]
                let root = x.sqrt().or_else(|| (x * Felt::from(3u64)).sqrt()).unwrap();
                put(vm, dst.addr(vm), root);
            }
            Self::System(addr) => host.call(vm, addr.system(vm)),
            Self::Compare(le, x, y, dst) => {
                let (a, b) = (x.integer(vm), y.integer(vm));
                let test = if *le { a <= b } else { a < b };
                put(vm, dst.addr(vm), Felt::from(test as u64));
            }
            Self::Split(value, scalar, limit, x, y) => {
                let v = value.integer(vm).to_biguint();
                let s = scalar.integer(vm).to_biguint();
                let q = (&v / &s).min(limit.integer(vm).to_biguint());
                put(vm, x.addr(vm), Felt::from(&q));
                put(vm, y.addr(vm), Felt::from(v - s * q));
            }
            Self::Div(a, b, q, r) => {
                let (quot, rem) = a
                    .integer(vm)
                    .to_biguint()
                    .div_rem(&b.integer(vm).to_biguint());
                put(vm, q.addr(vm), Felt::from(quot));
                put(vm, r.addr(vm), Felt::from(rem));
            }
            Self::Wide(a, b, high, low) => {
                let product = a.integer(vm).to_biguint() * b.integer(vm).to_biguint();
                split(vm, &[*low, *high], product);
            }
            Self::Multi(a, b, q, r) => {
                let (quot, rem) = join(vm, a).div_rem(&join(vm, b));
                split(vm, q, quot);
                split(vm, r, rem);
            }
        }
    }
}

struct Image {
    program: Rc<Vec<Cell>>,
    seed: Vec<(Addr, Cell)>,
    builtins: Vec<BuiltinName>,
    hints: Rc<Vec<Vec<Hint>>>,
    storage: Vec<(Felt, Felt)>,
    info: [Felt; 3],
    pc: usize,
    ap: usize,
    system: Addr,
    stop: Addr,
}

impl Image {
    fn parse(data: &Value) -> Self {
        let mut program: Vec<_> = data["program"]
            .as_array()
            .unwrap()
            .iter()
            .map(|x| Cell::Int(decimal(x)))
            .collect();
        program.push(pointer(&data["cost_ptr"]).into());
        let mut seed = Vec::new();
        for (i, cells) in data["data"].as_array().unwrap().iter().enumerate() {
            for (j, cell) in cells.as_array().unwrap().iter().enumerate() {
                let value = if let Some(p) = cell.get("ptr") {
                    pointer(p).into()
                } else {
                    Cell::Int(decimal(&cell["felt"]))
                };
                seed.push((((i + 1) as isize, j).into(), value));
            }
        }
        let builtins = data["builtins"]
            .as_array()
            .unwrap()
            .iter()
            .map(|x| match x.as_str().unwrap() {
                "pedersen" => BuiltinName::pedersen,
                "range_check" => BuiltinName::range_check,
                "bitwise" => BuiltinName::bitwise,
                _ => panic!("unknown builtin"),
            })
            .collect();
        let mut hints: Vec<Vec<Hint>> = (0..program.len()).map(|_| vec![]).collect();
        for item in data["hints"].as_array().unwrap() {
            hints[number(&item[0])].extend(item[1].as_array().unwrap().iter().map(Hint::parse));
        }
        let storage: Vec<_> = data["storage"]
            .as_array()
            .unwrap()
            .iter()
            .map(|pair| (decimal(&pair[0]), decimal(&pair[1])))
            .collect();
        assert!(storage.windows(2).all(|w| w[0].0 < w[1].0));
        let info = std::array::from_fn(|i| decimal(&data["info"][i]));
        let pc = number(&data["pc"]);
        let ap = number(&data["ap"]);
        let system = pointer(&data["data"][0][ap - 5]["ptr"]);
        let stop = pointer(&data["data"][0][ap - 1]["ptr"]);
        Self {
            program: Rc::new(program),
            seed,
            builtins,
            hints: Rc::new(hints),
            storage,
            info,
            pc,
            ap,
            system,
            stop,
        }
    }

    fn install(&self, vm: &mut Vm) {
        // Rust exposes replacement of the segment manager but no data-only reset.
        // Keep the instruction cache bound to exactly this image across runs.
        let config = Cairo0RunConfig::default().run_config().unwrap();
        let mut runner = CairoRunner::new(&Program::default(), &config);
        runner
            .initialize_function_runner_cairo_1(&self.builtins)
            .unwrap();
        vm.builtin_runners = runner.vm.builtin_runners;
        vm.segments = runner.vm.segments;
        for builtin in &vm.builtin_runners {
            builtin.add_validation_rule(&mut vm.segments.memory);
        }
        while vm.segments.num_segments() <= self.stop.segment_index as usize {
            vm.add_memory_segment();
        }
        vm.load_data((0, 0).into(), &self.program).unwrap();
    }
}

struct Host<'a> {
    image: &'a Image,
    chain: Option<&'a mut routes::Chain>,
    system: Addr,
    constant: Option<Addr>,
    point: usize,
    writes: Vec<(Felt, Felt)>,
    events: Vec<(Vec<Felt>, Vec<Felt>)>,
}

impl Host<'_> {
    fn call(&mut self, vm: &mut Vm, p: Addr) {
        assert_eq!(p, self.system);
        let name = input(vm, p).to_bytes_be();
        let selector = &name[name.iter().position(|x| *x != 0).unwrap()..];
        let gas: u64 = input(vm, at(p, 1)).try_into().unwrap();
        let (size, price) = match selector {
            b"GetExecutionInfo" => (2, 1240),
            b"StorageRead" => (4, 14070),
            b"StorageWrite" => (5, 49970),
            b"EmitEvent" | b"CallContract" => (6, 0),
            _ => panic!("unsupported syscall {selector:?}"),
        };
        if gas < price {
            // A short budget cannot validate a malformed storage request.
            if selector == b"StorageRead" || selector == b"StorageWrite" {
                assert_eq!(input(vm, at(p, 2)), Felt::ZERO);
                let _ = input(vm, at(p, 3));
                if size == 5 {
                    let _ = input(vm, at(p, 4));
                }
            }
            // Blockifier: unchanged gas, failure and 'Out of gas' in a new segment.
            if let Some(chain) = self.chain.as_mut() {
                chain.count_syscall();
            }
            let error = vm.add_memory_segment();
            put(vm, error, Felt::from_bytes_be_slice(b"Out of gas"));
            put(vm, at(p, size), Felt::from(gas));
            put(vm, at(p, size + 1), Felt::ONE);
            put(vm, at(p, size + 2), error);
            put(vm, at(p, size + 3), at(error, 1));
            self.system = at(p, size + 4);
            return;
        }
        if let Some(chain) = self.chain.as_mut() {
            if chain.dispatch(vm, p, selector, gas, self.image.info[1], &mut self.system) {
                return;
            }
        }
        let (size, debit, value) = match selector {
            b"GetExecutionInfo" => {
                let block = vm.add_memory_segment();
                let tx = vm.add_memory_segment();
                let info = vm.add_memory_segment();
                if let Some(meta) = self.chain.as_ref().and_then(|chain| chain.signed.as_ref()) {
                    meta.write(vm, tx, self.image.info[1]);
                } else if let Some(sender) = self.chain.as_ref().and_then(|chain| chain.account) {
                    let empty = vm.add_memory_segment();
                    put(vm, tx, Felt::from(3u64));
                    put(vm, at(tx, 1), sender);
                    for pos in [2, 5, 6, 7] {
                        put(vm, at(tx, pos), Felt::ZERO);
                    }
                    put(vm, at(tx, 3), empty);
                    put(vm, at(tx, 4), empty);
                }
                put(vm, info, block);
                put(vm, at(info, 1), tx);
                for (i, x) in self.image.info.iter().enumerate() {
                    put(vm, at(info, i + 2), *x);
                }
                (2, 1240, Some(Cell::from(info)))
            }
            b"StorageRead" => {
                assert_eq!(input(vm, at(p, 2)), Felt::ZERO);
                let key = input(vm, at(p, 3));
                let value = self
                    .writes
                    .iter()
                    .rev()
                    .find(|(k, _)| *k == key)
                    .map(|x| x.1)
                    .unwrap_or_else(|| {
                        let base = &self.image.storage;
                        base[base.binary_search_by_key(&key, |x| x.0).unwrap()].1
                    });
                (4, 14070, Some(Cell::Int(value)))
            }
            b"StorageWrite" => {
                assert_eq!(input(vm, at(p, 2)), Felt::ZERO);
                self.writes.push((input(vm, at(p, 3)), input(vm, at(p, 4))));
                (5, 49970, None)
            }
            b"EmitEvent" => {
                self.events.push((span(vm, at(p, 2)), span(vm, at(p, 4))));
                (6, 0, None)
            }
            _ => panic!("unsupported syscall {selector:?}"),
        };
        put(vm, at(p, size), Felt::from(gas.checked_sub(debit).unwrap()));
        put(vm, at(p, size + 1), Felt::ZERO);
        self.system = at(p, size + 2);
        if let Some(out) = value {
            put(vm, self.system, out);
            self.system = at(self.system, 1);
        }
    }
}

fn registers(vm: &Vm) -> [usize; 4] {
    let pc = vm.get_pc();
    [
        pc.segment_index.try_into().unwrap(),
        pc.offset,
        vm.get_ap().offset,
        vm.get_fp().offset,
    ]
}

struct ResultFrame {
    steps: usize,
    gas: Felt,
    output: Vec<Felt>,
    writes: Vec<(Felt, Felt)>,
    events: Vec<(Vec<Felt>, Vec<Felt>)>,
    rows: Vec<[usize; 4]>,
    panicked: bool,
}

impl Image {
    fn run(&self, vm: &mut Vm, trace: bool) -> ResultFrame {
        self.execute(vm, trace, None)
    }

    fn execute(&self, vm: &mut Vm, trace: bool, chain: Option<&mut routes::Chain>) -> ResultFrame {
        let mut host = Host {
            image: self,
            chain,
            system: self.system,
            constant: None,
            point: 0,
            writes: vec![],
            events: vec![],
        };
        self.begin(vm);
        let mut rows = Vec::new();
        let mut steps = 0;
        while vm.get_pc() != self.stop {
            assert!(steps < 32768 && vm.get_pc().segment_index == 0);
            if trace {
                rows.push(registers(vm));
            }
            for hint in &self.hints[vm.get_pc().offset] {
                hint.apply(vm, &mut host);
            }
            vm.step_instruction().unwrap();
            steps += 1;
        }
        if trace {
            rows.push(registers(vm));
        }
        self.finish(vm, host, steps, rows)
    }

    fn begin(&self, vm: &mut Vm) {
        for (p, x) in &self.seed {
            put(vm, *p, x.clone());
        }
        vm.set_pc((0, self.pc).into());
        vm.set_ap(self.ap);
        vm.set_fp(self.ap);
    }

    fn finish(&self, vm: &mut Vm, host: Host, steps: usize, rows: Vec<[usize; 4]>) -> ResultFrame {
        vm.compute_segments_effective_sizes();
        vm.verify_auto_deductions().unwrap();
        let ap = vm.get_ap().offset;
        let n = self.builtins.len();
        assert!(steps > 0 && ap >= n + 5);
        assert_eq!(vm.get_fp().offset, 0);
        assert_eq!(vm.get_segment_used_size(0), Some(self.program.len()));
        assert_eq!(vm.get_segment_used_size(1), Some(ap));
        assert_eq!(vm.get_segment_used_size(n + 2), Some(6));
        // Match the C host's return checks. The initial calldata end and
        // saved FP are immutable, as are the two empty return segments.
        let calldata_end = vm.get_relocatable((1, self.ap - 3).into()).unwrap();
        let saved_fp = vm.get_relocatable((1, self.ap - 2).into()).unwrap();
        for end in [calldata_end, saved_fp, self.stop, host.system] {
            assert_eq!(
                vm.get_segment_used_size(end.segment_index.try_into().unwrap()),
                Some(end.offset)
            );
        }
        for b in &vm.builtin_runners {
            let base = b.base();
            let n = vm.get_segment_used_size(base).unwrap();
            let width = b.cells_per_instance() as usize;
            let stop = Addr::from((base as isize, n.div_ceil(width) * width));
            let slot = (1, ap - 5 - self.builtins.len() + base - 2).into();
            assert_eq!(vm.get_relocatable(slot).unwrap(), stop);
        }
        let gas = input(vm, (1, ap - 5).into());
        let initial_gas: u64 = input(vm, (1, n).into()).try_into().unwrap();
        let panicked = input(vm, (1, ap - 3).into()) == Felt::ONE;
        // Successful calls can also return part of the entry precharge.
        assert!(gas <= Felt::from(initial_gas.saturating_add(10_000)));
        assert_eq!(vm.get_relocatable((1, ap - 4).into()).unwrap(), host.system);
        let reject = host.chain.as_ref().is_some_and(|chain| chain.rejecting);
        assert!(panicked || input(vm, (1, ap - 3).into()) == Felt::ZERO);
        assert!(if reject {
            panicked
        } else {
            host.chain.is_some() || !panicked
        });
        ResultFrame {
            steps,
            gas,
            rows,
            output: span(vm, (1, ap - 2).into()),
            writes: host.writes,
            events: host.events,
            panicked,
        }
    }
}

fn memory(vm: &Vm) -> Vec<Vec<Value>> {
    let mut data = Vec::new();
    for s in 1..vm.segments.num_segments() {
        let mut cells = Vec::new();
        for i in 0..vm.get_segment_used_size(s).unwrap() {
            let p = Addr::from((s as isize, i));
            cells.push(match vm.get_maybe(&p) {
                None => Value::Null,
                Some(Cell::Int(x)) => json!({"felt": x.to_string()}),
                Some(Cell::RelocatableValue(x)) => json!({"ptr": [x.segment_index, x.offset]}),
            });
        }
        data.push(cells);
    }
    data
}

fn cpu_ns() -> u64 {
    let mut time = libc::timespec {
        tv_sec: 0,
        tv_nsec: 0,
    };
    // SAFETY: time is writable for the entire duration of the synchronous call.
    let rc = unsafe { libc::clock_gettime(libc::CLOCK_PROCESS_CPUTIME_ID, &mut time) };
    assert_eq!(rc, 0);
    time.tv_sec as u64 * 1_000_000_000 + time.tv_nsec as u64
}

fn sample(image: &Image, vm: &mut Vm, expected: usize, repeats: usize) -> [u64; 4] {
    let mut run_ns = 0;
    let mut process_ns = 0;
    let start = Instant::now();
    let start_cpu = cpu_ns();
    for _ in 0..repeats {
        image.install(vm);
        let loaded = Instant::now();
        let loaded_cpu = cpu_ns();
        let result = image.run(vm, false);
        assert_eq!(std::hint::black_box(result).steps, expected);
        process_ns += cpu_ns() - loaded_cpu;
        run_ns += loaded.elapsed().as_nanos() as u64;
    }
    [
        run_ns,
        process_ns,
        start.elapsed().as_nanos() as u64,
        cpu_ns() - start_cpu,
    ]
}

fn observed(case: &Value) -> Value {
    let image = Image::parse(case);
    let mut vm = Vm::default();
    image.install(&mut vm);
    let result = image.run(&mut vm, true);
    let events: Vec<_> = result
        .events
        .iter()
        .map(|(k, d)| {
            (
                k.iter().map(ToString::to_string).collect::<Vec<_>>(),
                d.iter().map(ToString::to_string).collect::<Vec<_>>(),
            )
        })
        .collect();
    let writes: Vec<_> = result
        .writes
        .iter()
        .map(|(k, v)| (k.to_string(), v.to_string()))
        .collect();
    let mut out = json!({
        "registers": result.rows, "data": memory(&vm),
        "output": result.output.iter().map(ToString::to_string).collect::<Vec<_>>(),
        "gas": result.gas.to_string(), "writes": writes, "events": events,
    });
    let repeats = number(&case["repeats"]);
    let times: Vec<_> = (0..number(&case["samples"]))
        .map(|_| sample(&image, &mut vm, result.steps, repeats))
        .collect();
    out["times"] = json!(times);
    out
}

fn main() -> io::Result<()> {
    #[cfg(feature = "perseverance")]
    if std::env::args().nth(1).as_deref() == Some("--window") {
        return window::main();
    }
    let mut output = io::stdout().lock();
    let mut input = io::stdin().lock().lines();
    while let Some(line) = input.next() {
        let case: Value = serde_json::from_str(&line?).unwrap();
        let answer = if case.get("transactions").is_some() {
            let paired = case["interleave"].as_bool().unwrap_or(false);
            routes::run(&case, |before, sample| {
                if paired {
                    let park = !before
                        && sample + 1 == number(&case["samples"])
                        && case["park"].as_bool().unwrap_or(false);
                    let state = match (before, park) {
                        (true, _) => "ready",
                        (false, true) => "parked",
                        (false, false) => "done",
                    };
                    writeln!(output, "{state} {sample}").unwrap();
                    output.flush().unwrap();
                    if before {
                        let command = input.next().unwrap().unwrap();
                        assert_eq!(command, format!("go {sample}"));
                    } else if park {
                        // Serializing receipts can contend with the other
                        // timers on this CPU even after our clock stops.
                        assert_eq!(input.next().unwrap().unwrap(), "release");
                    }
                }
            })
        } else {
            observed(&case)
        };
        writeln!(output, "{answer}")?;
    }
    Ok(())
}
