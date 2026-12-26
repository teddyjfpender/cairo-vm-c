//! Offline archive peer. Each suspended frame retains its own runner. No final
//! memory, expected output, step counts or reference traces are supplied.
//! Exchange only the syscall request, its spans and host-written response.
use super::*;
use cairo_vm::vm::runners::builtin_runner::PedersenReuseHandle;
use std::collections::HashMap;

#[path = "window_hints.rs"]
mod extra;

fn now() -> u64 {
    let mut stamp = libc::timespec {
        tv_sec: 0,
        tv_nsec: 0,
    };
    // SAFETY: stamp lives through this synchronous call.
    assert_eq!(
        unsafe { libc::clock_gettime(libc::CLOCK_THREAD_CPUTIME_ID, &mut stamp) },
        0
    );
    stamp.tv_sec as u64 * 1_000_000_000 + stamp.tv_nsec as u64
}

fn receive() -> Option<Value> {
    let mut line = String::new();
    (io::stdin().read_line(&mut line).unwrap() != 0).then(|| serde_json::from_str(&line).unwrap())
}

fn send(data: Value) {
    println!("{data}");
    io::stdout().flush().unwrap();
}

fn encode(x: Cell) -> Value {
    match x {
        Cell::Int(f) => Value::String(f.to_string()),
        Cell::RelocatableValue(a) => json!([a.segment_index, a.offset]),
    }
}

fn decode(x: &Value) -> Cell {
    if x.is_array() {
        pointer(x).into()
    } else {
        decimal(x).into()
    }
}

fn words(vm: &Vm, p: Addr, n: usize) -> Vec<Value> {
    (0..n)
        .map(|i| encode(vm.get_maybe(&at(p, i)).unwrap()))
        .collect()
}

fn array(vm: &Vm, p: Addr) -> Vec<String> {
    span(vm, p).iter().map(ToString::to_string).collect()
}

struct Class {
    program: Program,
    hints: Rc<Vec<Vec<Hint>>>,
    special: HashMap<(usize, usize), Value>,
    base: Vec<Cell>,
    variants: HashMap<Addr, Rc<Vec<Cell>>>,
}

impl Class {
    fn parse(data: &Value) -> Self {
        let mut base: Vec<_> = data["bytecode"]
            .as_array()
            .unwrap()
            .iter()
            .map(|x| Cell::Int(Felt::from_hex(x.as_str().unwrap()).unwrap()))
            .collect();
        base.push(Cell::Int(Felt::from(0x208b7fff7fff7ffe_u64)));
        let mut hints: Vec<Vec<Hint>> = (0..base.len()).map(|_| vec![]).collect();
        let mut special = HashMap::new();
        for line in data["hints"].as_array().unwrap() {
            let pc = number(&line[0]);
            for h in line[1].as_array().unwrap() {
                let key = h.as_object().unwrap().keys().next().unwrap();
                let item = match key.as_str() {
                    "AllocSegment"
                    | "AllocConstantSize"
                    | "RandomEcPoint"
                    | "FieldSqrt"
                    | "SystemCall"
                    | "TestLessThan"
                    | "TestLessThanOrEqual"
                    | "LinearSplit"
                    | "DivMod"
                    | "WideMul128"
                    | "Uint256DivMod"
                    | "Uint512DivModByUint256" => Hint::parse(h),
                    _ => {
                        special.insert((pc, hints[pc].len()), h.clone());
                        Hint::Unsupported
                    }
                };
                hints[pc].push(item);
            }
        }
        Self {
            program: blocks::program(&base, &hints),
            hints: Rc::new(hints),
            special,
            base,
            variants: HashMap::new(),
        }
    }

    fn image(&mut self, data: &Value) -> Image {
        let cost = pointer(&data["cost"]);
        let program = self
            .variants
            .entry(cost)
            .or_insert_with(|| {
                let mut code = self.base.clone();
                code.push(cost.into());
                Rc::new(code)
            })
            .clone();
        let builtins = data["builtins"]
            .as_array()
            .unwrap()
            .iter()
            .map(|x| BuiltinName::from_str(x.as_str().unwrap()).unwrap())
            .collect();
        let mut seed = vec![];
        for (s, segment) in data["segments"].as_array().unwrap().iter().enumerate() {
            for (i, x) in segment.as_array().unwrap().iter().enumerate() {
                seed.push((((s + 1) as isize, i).into(), decode(x)));
            }
        }
        Image {
            program,
            seed,
            builtins,
            hints: self.hints.clone(),
            storage: vec![],
            info: [Felt::ZERO; 3],
            pc: number(&data["pc"]),
            ap: data["segments"][0].as_array().unwrap().len(),
            system: pointer(&data["system"]),
            stop: pointer(&data["stop"]),
        }
    }
}

#[derive(Default)]
struct Session {
    classes: HashMap<String, Class>,
    reuse: Option<PedersenReuseHandle>,
    point: [Felt; 2],
}

struct Frame<'a> {
    session: &'a mut Session,
    host: Host<'a>,
    class: String,
    excluded: u64,
    extra: extra::Scope,
    read_only: Vec<(Addr, usize)>,
    depth: usize,
}

impl blocks::Apply for Frame<'_> {
    fn apply(&mut self, vm: &mut Vm, code: &str) {
        let pc = code.parse::<usize>().unwrap();
        assert_eq!(pc, vm.get_pc().offset);
        let hints = self.host.image.hints.clone();
        for (i, h) in hints[pc].iter().enumerate() {
            match h {
                Hint::Point(x, y) => {
                    assert!(self.host.point < 128);
                    self.host.point += 1;
                    put(vm, x.addr(vm), self.session.point[0]);
                    put(vm, y.addr(vm), self.session.point[1]);
                }
                Hint::System(op) => self.syscall(vm, op.system(vm)),
                Hint::Unsupported => self
                    .extra
                    .apply(vm, &self.session.classes[&self.class].special[&(pc, i)]),
                _ => h.apply(vm, &mut self.host),
            }
        }
    }
}

impl Frame<'_> {
    fn syscall(&mut self, vm: &mut Vm, p: Addr) {
        let begin = now();
        assert_eq!(p, self.host.system);
        let name = input(vm, p).to_bytes_be();
        let (n, spans, size) = match &name[name.iter().position(|x| *x != 0).unwrap()..] {
            b"StorageRead" => (4, vec![], 3),
            b"StorageWrite" => (5, vec![], 2),
            b"GetExecutionInfo" => (2, vec![], 3),
            b"GetBlockHash" => (3, vec![], 3),
            b"EmitEvent" => (6, vec![array(vm, at(p, 2)), array(vm, at(p, 4))], 2),
            b"CallContract" | b"LibraryCall" => (6, vec![array(vm, at(p, 4))], 4),
            b"Deploy" => (7, vec![array(vm, at(p, 4))], 5),
            _ => panic!("unsupported syscall {name:?}"),
        };
        send(
            json!({"request":words(vm,p,n), "spans":spans, "regs":registers(vm),
                    "next":vm.segments.num_segments(), "system":encode(p.into())}),
        );
        let data = loop {
            let message = receive().expect("missing syscall reply");
            if message.get("response").is_some() {
                break message;
            }
            self.session.invoke(&message, self.depth + 1);
        };
        for segment in data["allocate"].as_array().unwrap() {
            let a = vm.add_memory_segment();
            let words = segment.as_array().unwrap();
            self.read_only.push((a, words.len()));
            for (i, x) in words.iter().enumerate() {
                put(vm, at(a, i), decode(x));
            }
        }
        let response = data["response"].as_array().unwrap();
        assert_eq!(response.len(), size);
        for (i, x) in response.iter().enumerate() {
            put(vm, at(p, n + i), decode(x));
        }
        self.host.system = at(p, n + size);
        self.excluded += now() - begin;
    }
}

impl Session {
    fn invoke(&mut self, msg: &Value, depth: usize) {
        assert!(depth <= 50);
        let key = msg["class"].as_str().unwrap().to_owned();
        if let Some(data) = msg.get("image") {
            assert!(self
                .classes
                .insert(key.clone(), Class::parse(data))
                .is_none());
        }
        let class = self.classes.get_mut(&key).unwrap();
        let image = class.image(msg);
        let mut runner = image.runner(&class.program, self.reuse.clone());
        image.begin(&mut runner.vm);
        let host = Host {
            image: &image,
            chain: None,
            system: image.system,
            constant: None,
            point: 0,
            writes: vec![],
            events: vec![],
        };
        // The initial read-only segments hold builtin prices and calldata.
        // Record their exact lengths before the frame can extend any segment.
        let calldata = runner.vm.get_relocatable((1, image.ap - 4).into()).unwrap();
        let read_only = [pointer(&msg["cost"]), calldata]
            .into_iter()
            .map(|p| {
                assert_eq!(p.offset, 0);
                let words = msg["segments"][p.segment_index as usize - 1]
                    .as_array()
                    .unwrap();
                (p, words.len())
            })
            .collect();
        let mut processor = blocks::Processor(Frame {
            session: self,
            host,
            class: key,
            excluded: 0,
            extra: extra::Scope::default(),
            read_only,
            depth,
        });
        let begin = now();
        runner.run_until_pc(image.stop, &mut processor).unwrap();
        let ns = now() - begin - processor.0.excluded;
        let system = processor.0.host.system;
        let vm = &mut runner.vm;
        vm.compute_segments_effective_sizes();
        vm.verify_auto_deductions().unwrap();
        let ap = vm.get_ap().offset;
        let n = image.builtins.len();
        assert_eq!(vm.get_segment_used_size(0), Some(image.program.len()));
        assert_eq!(vm.get_segment_used_size(1), Some(ap));
        assert_eq!(
            vm.get_segment_used_size(system.segment_index as usize),
            Some(system.offset)
        );
        assert_eq!(vm.get_relocatable((1, ap - 4).into()).unwrap(), system);
        assert_eq!(vm.get_fp().offset, 0);
        assert_eq!(vm.builtin_runners.len(), n);
        let mut stops = vec![];
        for (i, b) in vm.builtin_runners.iter().enumerate() {
            b.run_security_checks(vm).unwrap();
            let used = vm.get_segment_used_size(b.base()).unwrap();
            let width = b.cells_per_instance() as usize;
            let stop = Addr::from((b.base() as isize, used.div_ceil(width) * width));
            assert_eq!(
                vm.get_relocatable((1, ap - n - 5 + i).into()).unwrap(),
                stop
            );
            stops.push(encode(stop.into()));
        }
        // Match Blockifier's finalize_runner and read_only_segments. The
        // shared program prefix already counts as accessed in the fork.
        vm.segments
            .memory
            .mark_as_accessed((0, image.program.len() - 1).into());
        for i in 0..image.ap - 2 {
            vm.segments.memory.mark_as_accessed((1, i).into());
        }
        for (base, size) in processor.0.read_only {
            assert_eq!(
                vm.get_segment_used_size(base.segment_index as usize),
                Some(size)
            );
            for i in 0..size {
                vm.segments.memory.mark_as_accessed(at(base, i));
            }
        }
        let holes = runner.get_memory_holes().unwrap();
        let vm = &runner.vm;
        send(
            json!({"holes":holes, "output":array(vm,(1,ap-2).into()), "regs":registers(vm), "stops":stops,
                    "steps":vm.get_current_step(), "ns":ns, "gas":input(vm,(1,ap-5).into()).to_string(),
                    "failed":input(vm,(1,ap-3).into()).to_string()}),
        );
    }
}

pub(super) fn main() -> io::Result<()> {
    let mut session = Session::default();
    send(json!({"peer":"perseverance/cairo-vm/live-window/v2"}));
    while let Some(message) = receive() {
        if message.get("finish").is_some() {
            let stats = session.reuse.take().map(|table| {
                let s = table.snapshot();
                let c = s.counts.expect("missing Pedersen counts");
                assert!(!s.seen_contention_bypass && !s.seen_poison_bypass);
                assert!(!s.seen_raw_input_bypass && !s.seen_raw_result_bypass && !c.saturated);
                assert_eq!(c.hits + c.misses, c.lookups);
                assert_eq!(c.fills, c.misses);
                json!({"entries": s.table_length, "bytes": s.table_capacity_bytes,
                    "hits": c.hits, "misses": c.misses, "replacements": c.replacements})
            });
            send(json!({"finish": message["finish"], "stats": stats}));
        } else if message.get("block").is_some() {
            session.reuse =
                PedersenReuseHandle::try_with_table_byte_budget(number(&message["bytes"])).unwrap();
            session.point = std::array::from_fn(|i| decimal(&message["point"][i]));
        } else {
            session.invoke(&message, 0);
        }
    }
    Ok(())
}
