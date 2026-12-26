//! Comparison for a batch of already-deployed local calls.
//! The class images, inputs and snapshot are the only supplied execution data.
use super::*;
use std::collections::HashMap;

#[cfg(feature = "perseverance")]
const REUSE_BUDGET: usize = 64 * 1024;

struct Template {
    words: HashMap<usize, Rc<Vec<Cell>>>,
    hints: Rc<Vec<Vec<Hint>>>,
    entries: HashMap<Felt, (usize, Vec<BuiltinName>)>,
    pool: HashMap<usize, Vec<Vm>>,
    #[cfg(feature = "perseverance")]
    program: Rc<Program>,
}

impl Template {
    fn parse(case: &Value) -> Self {
        let base: Vec<_> = case["program"]
            .as_array()
            .unwrap()
            .iter()
            .map(|x| Cell::Int(decimal(x)))
            .collect();
        let mut hints: Vec<Vec<Hint>> = (0..base.len()).map(|_| vec![]).collect();
        for item in case["hints"].as_array().unwrap() {
            hints[number(&item[0])].extend(item[1].as_array().unwrap().iter().map(Hint::parse));
        }
        let mut entries = HashMap::new();
        let mut words = HashMap::new();
        for item in case["entries"].as_array().unwrap() {
            let builtins: Vec<_> = item[2]
                .as_array()
                .unwrap()
                .iter()
                .map(|v| match v.as_str().unwrap() {
                    "pedersen" => BuiltinName::pedersen,
                    "bitwise" => BuiltinName::bitwise,
                    "ec_op" => BuiltinName::ec_op,
                    "range_check" => BuiltinName::range_check,
                    _ => panic!("unsupported builtin"),
                })
                .collect();
            let n = builtins.len();
            words.entry(n).or_insert_with(|| {
                let mut code = base.clone();
                code.push(Cell::from(((n + 2) as isize, 0)));
                Rc::new(code)
            });
            entries.insert(decimal(&item[0]), (number(&item[1]), builtins));
        }
        Self {
            #[cfg(feature = "perseverance")]
            program: Rc::new(blocks::program(&base, &hints)),
            words,
            hints: Rc::new(hints),
            entries,
            pool: HashMap::new(),
        }
    }

    fn frame(&self, info: [Felt; 3], args: &[Felt], gas: u64) -> Image {
        let (pc, builtins) = &self.entries[&info[2]];
        let n = builtins.len();
        let mut seed = Vec::with_capacity(n + args.len() + 12);
        let mut stack: Vec<Cell> = (0..n).map(|i| Cell::from(((i + 2) as isize, 0))).collect();
        let cost = Addr::from(((2 + n) as isize, 0));
        let system = Addr::from(((3 + n) as isize, 0));
        let data = Addr::from(((4 + n) as isize, 0));
        let ret = Addr::from(((5 + n) as isize, 0));
        let stop = Addr::from(((6 + n) as isize, 0));
        stack.extend([
            Felt::from(gas).into(),
            system.into(),
            data.into(),
            at(data, args.len()).into(),
            ret.into(),
            stop.into(),
        ]);
        for (i, x) in stack.into_iter().enumerate() {
            seed.push((Addr::from((1, i)), x));
        }
        for (i, x) in [4050u64, 583, 4085, 491, 230, 604].iter().enumerate() {
            seed.push((at(cost, i), Felt::from(*x).into()));
        }
        for (i, x) in args.iter().enumerate() {
            seed.push((at(data, i), (*x).into()));
        }
        Image {
            program: self.words[&n].clone(),
            seed,
            builtins: builtins.clone(),
            hints: self.hints.clone(),
            storage: vec![],
            info,
            pc: *pc,
            ap: n + 6,
            system,
            stop,
        }
    }
}

type Storage = HashMap<(Felt, Felt), Felt>;

#[derive(Clone)]
pub(super) struct Signed {
    sender: Felt,
    version: Felt,
    sender_version: Felt,
    hash: Felt,
    chain_id: Felt,
    nonce: Felt,
    signature: Vec<Felt>,
    pub(super) points: Vec<[Felt; 2]>,
}

impl Signed {
    fn parse(data: &Value) -> Self {
        Self {
            sender: decimal(&data["sender"]),
            version: decimal(&data["version"]),
            sender_version: decimal(&data["sender_version"]),
            hash: decimal(&data["tx_hash"]),
            chain_id: decimal(&data["chain_id"]),
            nonce: decimal(&data["nonce"]),
            signature: data["signature"]
                .as_array()
                .unwrap()
                .iter()
                .map(decimal)
                .collect(),
            points: data["points"]
                .as_array()
                .unwrap()
                .iter()
                .map(|p| [decimal(&p[0]), decimal(&p[1])])
                .collect(),
        }
    }

    pub(super) fn write(&self, vm: &mut Vm, tx: Addr, current: Felt) {
        let version = if current == self.sender {
            self.sender_version
        } else {
            self.version
        };
        let start = vm.add_memory_segment();
        for (i, word) in self.signature.iter().enumerate() {
            put(vm, at(start, i), *word);
        }
        put(vm, tx, version);
        put(vm, at(tx, 1), self.sender);
        put(vm, at(tx, 2), Felt::ZERO);
        put(vm, at(tx, 3), start);
        put(vm, at(tx, 4), at(start, self.signature.len()));
        put(vm, at(tx, 5), self.hash);
        put(vm, at(tx, 6), self.chain_id);
        put(vm, at(tx, 7), self.nonce);
    }
}

#[derive(Default)]
struct Receipt {
    steps: usize,
    calls: usize,
    syscalls: usize,
    writes: Vec<(Felt, Felt, Felt)>,
    events: Vec<(Felt, Vec<Felt>, Vec<Felt>)>,
    results: Vec<([Felt; 3], Felt, usize, Vec<Felt>)>,
    panic: Option<(Felt, Vec<Felt>)>,
}

fn decimals(values: &[Felt]) -> Vec<String> {
    values.iter().map(ToString::to_string).collect()
}

impl Receipt {
    fn export(&self) -> Value {
        let writes: Vec<_> = self
            .writes
            .iter()
            .map(|&(a, k, v)| decimals(&[a, k, v]))
            .collect();
        let events: Vec<_> = self
            .events
            .iter()
            .map(|(a, k, v)| (a.to_string(), decimals(k), decimals(v)))
            .collect();
        let results: Vec<_> = self
            .results
            .iter()
            .map(|(info, gas, steps, data)| {
                (
                    info[0].to_string(),
                    info[1].to_string(),
                    info[2].to_string(),
                    gas.to_string(),
                    steps,
                    decimals(data),
                )
            })
            .collect();
        let mut out = json!({"results":results,"steps":self.steps,"calls":self.calls,"syscalls":self.syscalls,
               "writes":writes,"events":events});
        if let Some((gas, words)) = &self.panic {
            out["panic_gas"] = json!(gas.to_string());
            out["panic"] = json!(decimals(words));
        }
        out
    }
}

pub(super) struct Chain {
    classes: Vec<Template>,
    addresses: HashMap<Felt, usize>,
    storage: Storage,
    receipt: Receipt,
    load_wall: u64,
    load_cpu: u64,
    depth: usize,
    pub(super) account: Option<Felt>,
    pub(super) signed: Option<Signed>,
    pub(super) rejecting: bool,
    gas: u64,
    trace: bool,
    /* Perseverance only. Use this harness's loop in place of run_until_pc. */
    #[cfg(feature = "perseverance")]
    stepwise: bool,
    /// Perseverance only. One Pedersen table per block, as its Blockifier keeps.
    #[cfg(feature = "perseverance")]
    reuse: Option<cairo_vm::vm::runners::builtin_runner::PedersenReuseHandle>,
    captures: Vec<Value>,
}

impl Chain {
    fn invoke(&mut self, info: [Felt; 3], args: &[Felt], gas: u64) -> ResultFrame {
        self.depth += 1;
        self.receipt.calls += 1;
        assert!(self.depth <= 12 && self.receipt.calls <= 128);
        let index = self.addresses[&info[1]];
        let class = &mut self.classes[index];
        let image = class.frame(info, args, gas);
        #[cfg(feature = "perseverance")]
        if !self.trace && !self.stepwise {
            let program = class.program.clone();
            let start = Instant::now();
            let cpu = cpu_ns();
            let mut runner = image.runner(&program, self.reuse.clone());
            self.load_cpu += cpu_ns() - cpu;
            self.load_wall += start.elapsed().as_nanos() as u64;
            let result = image.blocks(&mut runner, self);
            return self.leave(info, result);
        }
        // Only reuse the instruction cache for byte-identical code, including
        // the builtin-price pointer installed as the last word of segment zero.
        let n = image.builtins.len();
        let mut vm = class.pool.entry(n).or_default().pop().unwrap_or_default();
        let start = Instant::now();
        let cpu = cpu_ns();
        image.install(&mut vm);
        self.load_cpu += cpu_ns() - cpu;
        self.load_wall += start.elapsed().as_nanos() as u64;
        let result = image.execute(&mut vm, self.trace, Some(self));
        if self.trace {
            self.captures
                .push(json!({"registers":result.rows, "data":memory(&vm)}));
        }
        self.classes[index].pool.get_mut(&n).unwrap().push(vm);
        self.leave(info, result)
    }

    fn leave(&mut self, info: [Felt; 3], result: ResultFrame) -> ResultFrame {
        self.depth -= 1;
        self.receipt.steps += result.steps;
        if result.panicked {
            // A nested failure would end the whole transaction in the C host.
            assert!(
                self.depth == 0 || self.rejecting,
                "nested failure is not supported"
            );
            return result;
        }
        self.receipt
            .results
            .push((info, result.gas, result.steps, result.output.clone()));
        result
    }

    pub(super) fn dispatch(
        &mut self,
        vm: &mut Vm,
        p: Addr,
        name: &[u8],
        gas: u64,
        current: Felt,
        system: &mut Addr,
    ) -> bool {
        self.receipt.syscalls += 1;
        let (size, left, values) = match name {
            b"CallContract" => {
                let to = input(vm, at(p, 2));
                let entry = input(vm, at(p, 3));
                let args = span(vm, at(p, 4));
                let child = self.invoke([current, to, entry], &args, gas);
                let start = vm.add_memory_segment();
                for (i, x) in child.output.iter().enumerate() {
                    put(vm, at(start, i), *x);
                }
                let end = at(start, child.output.len());
                (6, child.gas, vec![Cell::from(start), Cell::from(end)])
            }
            b"StorageRead" => {
                assert_eq!(input(vm, at(p, 2)), Felt::ZERO);
                let key = input(vm, at(p, 3));
                let value = self
                    .receipt
                    .writes
                    .iter()
                    .rev()
                    .find(|(a, k, _)| *a == current && *k == key)
                    .map(|x| x.2)
                    .unwrap_or_else(|| {
                        self.storage
                            .get(&(current, key))
                            .copied()
                            .unwrap_or_default()
                    });
                (
                    4,
                    Felt::from(gas.checked_sub(14070).unwrap()),
                    vec![Cell::Int(value)],
                )
            }
            b"StorageWrite" => {
                assert_eq!(input(vm, at(p, 2)), Felt::ZERO);
                self.receipt
                    .writes
                    .push((current, input(vm, at(p, 3)), input(vm, at(p, 4))));
                (5, Felt::from(gas.checked_sub(49970).unwrap()), vec![])
            }
            b"EmitEvent" => {
                self.receipt
                    .events
                    .push((current, span(vm, at(p, 2)), span(vm, at(p, 4))));
                (6, Felt::from(gas), vec![])
            }
            b"GetExecutionInfo" => return false,
            _ => panic!("unsupported nested syscall"),
        };
        put(vm, at(p, size), left);
        put(vm, at(p, size + 1), Felt::ZERO);
        *system = at(p, size + 2 + values.len());
        for (i, x) in values.into_iter().enumerate() {
            put(vm, at(p, size + 2 + i), x);
        }
        true
    }

    pub(super) fn count_syscall(&mut self) {
        self.receipt.syscalls += 1;
    }

    fn new_block(&mut self, _reuse: bool) {
        #[cfg(feature = "perseverance")]
        {
            use cairo_vm::vm::runners::builtin_runner::PedersenReuseHandle;
            self.reuse = (_reuse && !self.stepwise).then(|| {
                PedersenReuseHandle::try_with_table_byte_budget(REUSE_BUDGET)
                    .expect("invalid Pedersen budget")
                    .expect("requested Pedersen reuse is unavailable")
            });
        }
    }

    #[cfg(feature = "perseverance")]
    fn reuse_stats(&self) -> Option<Value> {
        let s = self.reuse.as_ref()?.snapshot();
        let c = s.counts.expect("unavailable Pedersen snapshot");
        assert!(!s.seen_contention_bypass && !s.seen_poison_bypass);
        assert!(!s.seen_raw_input_bypass && !s.seen_raw_result_bypass && !c.saturated);
        assert_eq!(c.hits + c.misses, c.lookups);
        assert_eq!(c.fills, c.misses);
        Some(json!({
            "entries": s.table_length, "bytes": s.table_capacity_bytes,
            "hits": c.hits, "misses": c.misses, "replacements": c.replacements
        }))
    }

    fn transaction(&mut self, calls: &[([Felt; 3], Vec<Felt>)]) {
        self.receipt = Receipt::default();
        if self.account.is_some() {
            self.account = Some(calls[0].0[1]);
        }
        for (info, args) in calls {
            let frame = self.invoke(*info, args, self.gas);
            if frame.panicked {
                // The C host rolls back the transaction and reports the panic.
                self.receipt.writes.clear();
                self.receipt.events.clear();
                self.receipt.results.clear();
                self.receipt.panic = Some((frame.gas, frame.output));
                return;
            }
        }
        for &(address, key, value) in &self.receipt.writes {
            self.storage.insert((address, key), value);
        }
    }

    // These controls are single, read-only account validation calls. The
    // fully executed contract must return a panic, with no child or effects.
    fn controls(&mut self, validate: &([Felt; 3], Vec<Felt>)) -> Vec<Value> {
        let saved = self.signed.as_ref().unwrap().clone();
        let mut errors = Vec::new();
        self.rejecting = true;
        for i in 0..3 {
            let mut meta = saved.clone();
            match i {
                0 => meta.signature.clear(),
                1 => meta.hash += Felt::ONE,
                _ => meta.sender_version = meta.version,
            }
            self.signed = Some(meta);
            self.receipt = Receipt::default();
            let frame = self.invoke(validate.0, &validate.1, 1_110_000_000);
            assert!(self.receipt.writes.is_empty() && self.receipt.events.is_empty());
            assert_eq!(self.receipt.calls, 1);
            errors.push(json!({"steps":frame.steps,"output":decimals(&frame.output)}));
        }
        self.rejecting = false;
        self.signed = Some(saved);
        errors
    }
}

pub(super) fn run(case: &Value, mut boundary: impl FnMut(bool, usize)) -> Value {
    let classes = case["classes"]
        .as_array()
        .unwrap()
        .iter()
        .map(Template::parse)
        .collect();
    let addresses = case["addresses"]
        .as_array()
        .unwrap()
        .iter()
        .map(|x| (decimal(&x[0]), number(&x[1])))
        .collect();
    let storage: Storage = case["state"]
        .as_array()
        .unwrap()
        .iter()
        .map(|x| ((decimal(&x[0]), decimal(&x[1])), decimal(&x[2])))
        .collect();
    let mut chain = Chain {
        classes,
        addresses,
        storage: storage.clone(),
        receipt: Receipt::default(),
        depth: 0,
        signed: case.get("signed").map(Signed::parse),
        rejecting: false,
        gas: case
            .get("gas")
            .map_or(1_110_000_000, |x| x.as_u64().unwrap()),
        captures: vec![],
        trace: false,
        #[cfg(feature = "perseverance")]
        stepwise: std::env::var_os("CVM_STEPWISE").is_some(),
        #[cfg(feature = "perseverance")]
        reuse: None,
        account: case["account"]
            .as_bool()
            .unwrap_or(false)
            .then_some(Felt::ZERO),
        load_wall: 0,
        load_cpu: 0,
    };
    let transactions: Vec<Vec<_>> = case["transactions"]
        .as_array()
        .unwrap()
        .iter()
        .map(|tx| {
            tx.as_array()
                .unwrap()
                .iter()
                .map(|call| {
                    let info = [decimal(&call[0]), decimal(&call[1]), decimal(&call[2])];
                    let args = call[3]
                        .as_array()
                        .unwrap()
                        .iter()
                        .map(decimal)
                        .collect::<Vec<_>>();
                    (info, args)
                })
                .collect()
        })
        .collect();
    // Fresh signatures. Batch zero is checked, batch i+1 is sample i. Every
    // context covers the same number of consecutive transactions.
    let contexts: Option<Vec<Signed>> = case
        .get("contexts")
        .map(|x| x.as_array().unwrap().iter().map(Signed::parse).collect());
    let batches = number(&case["samples"]) + 1;
    let sign = |chain: &mut Chain, batch: usize, tx: usize| {
        if let Some(all) = &contexts {
            let n = all.len() / batches;
            let span = transactions.len() / n;
            chain.signed = Some(all[batch * n + tx / span].clone());
        }
    };
    if let Some(all) = &contexts {
        assert!(chain.signed.is_none() && all.len() % batches == 0);
        assert!(transactions.len() % (all.len() / batches) == 0);
    }
    let controls = if chain.signed.is_some() {
        assert!(chain.account.is_none() && transactions[0].len() == 1);
        let errors = chain.controls(&transactions[0][0]);
        chain.trace = true;
        errors
    } else {
        vec![]
    };
    let samples = number(&case["samples"]);
    let fresh = case["measure_first"].as_bool().unwrap_or(false);
    let measured = if fresh {
        // One disjoint transfer initializes the code and VM. No measured
        // wallet is executed until the timed pass over this snapshot.
        assert!(chain.signed.is_none() && chain.account.is_none());
        assert!(samples == 1 && transactions.len() >= 2);
        chain.transaction(&transactions[0]);
        &transactions[1..]
    } else {
        &transactions[..]
    };
    let mut receipts = Vec::new();
    let reuse = std::env::var_os("CVM_NO_REUSE").is_none();
    if !fresh {
        chain.new_block(reuse);
        for (i, tx) in measured.iter().enumerate() {
            sign(&mut chain, 0, i);
            chain.transaction(tx);
            receipts.push(chain.receipt.export());
        }
    }
    chain.trace = false;
    let final_state = (!fresh && samples > 0).then(|| chain.storage.clone());
    let mut times = Vec::new();
    let mut reuse_stats: Vec<Option<Value>> = Vec::with_capacity(samples);
    for sample in 0..samples {
        boundary(true, sample);
        chain.storage.clone_from(&storage);
        chain.load_wall = 0;
        chain.load_cpu = 0;
        let start = Instant::now();
        let cpu = cpu_ns();
        // Price the per-block handle and any lazy table allocation, just
        // as the C clock includes clearing the worker's cache generation.
        chain.new_block(reuse);
        for (i, tx) in measured.iter().enumerate() {
            sign(&mut chain, sample + 1, i);
            chain.transaction(tx);
            std::hint::black_box(&chain.receipt);
        }
        let full_cpu = cpu_ns() - cpu;
        let full_wall = start.elapsed().as_nanos() as u64;
        #[cfg(feature = "perseverance")]
        reuse_stats.push(chain.reuse_stats());
        #[cfg(not(feature = "perseverance"))]
        reuse_stats.push(None);
        assert!(chain.load_cpu <= full_cpu && chain.load_wall <= full_wall);
        times.push([
            full_wall - chain.load_wall,
            full_cpu - chain.load_cpu,
            full_wall,
            full_cpu,
        ]);
        if let Some(expected) = &final_state {
            assert_eq!(&chain.storage, expected);
            assert_eq!(&chain.receipt.export(), receipts.last().unwrap());
        }
        boundary(false, sample);
    }
    if fresh {
        // Check all effects on an untimed replay and ensure that the
        // measured final state matches that replay.
        let final_state = std::mem::replace(&mut chain.storage, storage);
        let last = chain.receipt.export();
        chain.new_block(reuse);
        for tx in measured {
            chain.transaction(tx);
            receipts.push(chain.receipt.export());
        }
        assert_eq!(chain.storage, final_state);
        assert_eq!(&last, receipts.last().unwrap());
    }
    // Record the effective execution path, including the case where a
    // Perseverance build uses the stock single-step measurement loop.
    #[cfg(feature = "perseverance")]
    let peer = json!({
        "engine": "perseverance",
        "loop": if chain.stepwise { "step" } else { "run_until_pc" },
        "pedersen_budget": if chain.reuse.is_some() { REUSE_BUDGET } else { 0 }
    });
    #[cfg(not(feature = "perseverance"))]
    let peer = json!({"engine": "stock", "loop": "step", "pedersen_budget": 0});
    json!({"receipts":receipts,"times":times,"controls":controls,"captures":chain.captures,
           "peer":peer, "reuse_stats":reuse_stats})
}
