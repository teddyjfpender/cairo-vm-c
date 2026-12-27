//! The safe interface: what it promises about ownership, threads, panics and
//! errors. tests/starknet.rs compares its results with Starknet's.
use cairo_vm_c::*;
use std::{
    collections::HashMap,
    error::Error as _,
    fmt, fs,
    panic::{catch_unwind, AssertUnwindSafe},
    sync::Mutex,
    thread,
};

fn felt(x: i32) -> Felt {
    Felt::from(x)
}

fn casm(name: &str) -> String {
    fs::read_to_string(format!("../../{name}")).unwrap()
}

const BLOCK: Block = Block {
    number: 1234,
    timestamp: 1_700_000_000,
    sequencer: Felt::ZERO,
};
const TX: Transaction<'static> = Transaction {
    hash: Felt::ONE,
    chain_id: Felt::short_string("SN_MAIN"),
    account: Felt::ZERO,
    nonce: Felt::ZERO,
    signature: &[],
    simulation: false,
    version: Version::Old {
        version: 1,
        max_fee: 0,
    },
};

/// The contract of tests/starknet/src/lib.cairo and whatever else runs here.
struct World {
    worker: Worker,
    code: Code,
}

fn code(class: Class) -> Code {
    Code {
        class,
        metering: Metering::Gas,
        shown: Shown::AS_IT_IS,
    }
}

impl World {
    fn new() -> World {
        let engine = Engine::new().unwrap();
        let class = Class::from_casm(&engine, casm("tests/starknet/given.casm.json")).unwrap();
        World {
            worker: Worker::new(&engine).unwrap(),
            code: code(class),
        }
    }

    /// Run that entry point, after a change of the call.
    fn run<'a, H: Host + ?Sized>(
        &'a mut self,
        host: &mut H,
        name: &str,
        args: &'a [Felt],
        change: impl FnOnce(&mut Call<'a>),
    ) -> Result<Receipt, Error> {
        let mut call = Call {
            rules: &STARKNET_0_14_4,
            code: &self.code,
            class_hash: felt(0xc1a55),
            mode: Mode::Execute,
            kind: Kind::External,
            contract: felt(0x100),
            selector: Felt::selector(name),
            caller: felt(0x77),
            args,
            gas: 1_000_000_000,
            steps: None,
            block: Some(&BLOCK),
            tx: Some(&TX),
            seed: Some([1; 32]),
            count_holes: false,
        };
        change(&mut call);
        self.worker.call(host, &call)
    }
}

/// Answers for a world in which every address below 0x1000 has the given class.
struct Node {
    code: Code,
    asked: Vec<&'static str>,
    /// The method that does this instead of answering.
    trouble: Option<(&'static str, Trouble)>,
}

#[derive(Clone, Copy)]
enum Trouble {
    Panic,
    Fail,
    Cannot,
}

#[derive(Debug)]
struct DiskIsGone;

impl fmt::Display for DiskIsGone {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("the disk is gone")
    }
}

impl std::error::Error for DiskIsGone {}

impl Node {
    fn new(world: &World) -> Node {
        Node {
            code: world.code.clone(),
            asked: Vec::new(),
            trouble: None,
        }
    }

    fn answer<T>(&mut self, name: &'static str, x: T) -> Result<T, Stop> {
        self.asked.push(name);
        match self.trouble.filter(|(place, _)| *place == name) {
            None => Ok(x),
            Some((_, Trouble::Panic)) => panic!("no {name} today"),
            Some((_, Trouble::Fail)) => Err(DiskIsGone)?,
            Some((_, Trouble::Cannot)) => Err(Stop::Cannot("it is a Cairo 0 class".into())),
        }
    }
}

impl Host for Node {
    fn storage(&mut self, _: Felt, key: Felt) -> Result<Felt, Stop> {
        self.answer("storage", key)
    }
    fn class_hash(&mut self, contract: Felt) -> Result<Felt, Stop> {
        let there = contract < felt(0x1000);
        self.answer("class_hash", if there { felt(0xc1a55) } else { Felt::ZERO })
    }
    fn class_code(&mut self, _: Felt) -> Result<Option<Code>, Stop> {
        let code = self.code.clone();
        self.answer("class_code", Some(code))
    }
    fn block_hash(&mut self, number: u64) -> Result<Felt, Stop> {
        self.answer("block_hash", number.into())
    }
    fn deploy_address(&mut self, deploy: &Deploy<'_>) -> Result<Felt, Stop> {
        self.answer("deploy_address", deploy.address())
    }
    fn meta_tx(&mut self, _: &MetaTx<'_>) -> Result<Felt, Stop> {
        self.answer("meta_tx", Felt::ONE)
    }
}

/// An entry point and arguments that need this method of the host first.
fn asks(method: &str) -> (&'static str, Vec<Felt>) {
    let info = Felt::selector("info");
    match method {
        "class_hash" => ("call", vec![felt(0x200), info, Felt::ZERO]),
        "class_code" => ("library", vec![felt(0xdead), info]),
        "block_hash" => ("block_hash", vec![felt(100)]),
        "deploy_address" => ("deploy", vec![felt(0xc1a55), Felt::ONE, Felt::ONE]),
        "meta_tx" => ("meta", vec![felt(0x200), Felt::ZERO, Felt::ZERO]),
        _ => unreachable!(),
    }
}

const METHODS: [&str; 5] = [
    "class_hash",
    "class_code",
    "block_hash",
    "deploy_address",
    "meta_tx",
];

#[test]
fn a_host_that_answers_nothing_is_named_with_the_question() {
    let mut world = World::new();
    for method in METHODS {
        let (name, args) = asks(method);
        let Err(Error::Unsupported(x)) = world.run(&mut (), name, &args, |_| {}) else {
            panic!("{method}");
        };
        assert_eq!(x.failure.reason, Reason::NoCallback, "{method}");
        assert_eq!(x.failure.field, Some(format!("host.{method}").as_str()));
        assert_eq!(x.calls.len(), 1);
        let text = Error::Unsupported(x).to_string();
        assert!(
            text.contains(&format!("`Host::{method}`, which the host does not")),
            "{text}"
        );
    }
}

#[test]
fn a_panic_of_the_host_goes_through_and_the_worker_lives_on() {
    let mut world = World::new();
    let mut node = Node::new(&world);
    for method in METHODS {
        let (name, args) = asks(method);
        node.trouble = Some((method, Trouble::Panic));
        let run = AssertUnwindSafe(|| world.run(&mut node, name, &args, |_| {}));
        let panic = catch_unwind(run).unwrap_err();
        assert_eq!(
            panic.downcast_ref::<String>().unwrap(),
            &format!("no {method} today")
        );
        assert_eq!(world.worker.revert_text(true), None, "there is no verdict");
        node.trouble = None;
        let receipt = world.run(&mut node, name, &args, |_| {}).unwrap();
        receipt.returned().unwrap();
        assert!(node.asked.contains(&method));
    }
}

#[test]
fn an_error_of_the_host_comes_back_as_it_was() {
    let mut world = World::new();
    let mut node = Node::new(&world);
    for method in METHODS {
        let (name, args) = asks(method);
        node.trouble = Some((method, Trouble::Fail));
        let error = world.run(&mut node, name, &args, |_| {}).unwrap_err();
        assert!(matches!(error, Error::Host(_)));
        assert!(error.source().unwrap().is::<DiskIsGone>());
        assert_eq!(
            error.to_string(),
            format!("Host::{method} failed: the disk is gone")
        );

        node.trouble = Some((method, Trouble::Cannot));
        let error = world.run(&mut node, name, &args, |_| {}).unwrap_err();
        let text = error.to_string();
        let Error::Unsupported(x) = error else {
            panic!("{text}");
        };
        assert_eq!(x.failure.reason, Reason::HostCannot);
        assert_eq!(x.why.as_deref(), Some("it is a Cairo 0 class"));
        assert!(
            text.ends_with("The host says: it is a Cairo 0 class"),
            "{text}"
        );
    }
}

#[test]
fn what_was_not_given_is_named_and_nothing_gets_a_default() {
    let mut world = World::new();
    let mut undecided = |name: &str, args: &[Felt], change: fn(&mut Call<'_>)| match world.run(
        &mut (),
        name,
        args,
        change,
    ) {
        Err(Error::Unsupported(x)) => (x.failure.reason, x.failure.field),
        other => panic!("{name}: {other:?}"),
    };
    let one = [Felt::ONE];
    assert_eq!(
        undecided("info", &[], |c| c.block = None),
        (Reason::NoBlock, Some("block"))
    );
    assert_eq!(
        undecided("info", &[], |c| c.tx = None),
        (Reason::NoTx, Some("tx"))
    );
    assert_eq!(
        undecided("info", &[], |c| c.gas = 0),
        (Reason::NoGas, Some("gas"))
    );
    let zero = |c: &mut Call<'_>| c.selector = Felt::ZERO;
    assert_eq!(
        undecided("info", &[], zero),
        (Reason::NoSelector, Some("selector"))
    );
    assert_eq!(undecided("ec_op", &one, |c| c.seed = None).0, Reason::Seed);

    world.code.metering = Metering::Steps;
    let error = world.run(&mut (), "pedersen", &one, |_| {}).unwrap_err();
    assert_eq!(
        error.to_string(),
        "no verdict on this call: a class metered by steps was called, but `steps` is `None` or zero"
    );
}

#[test]
fn a_wrong_call_or_price_does_not_run() {
    fn wrong<'a>(
        world: &'a mut World,
        change: impl FnOnce(&mut Call<'a>),
    ) -> (&'static str, Option<Syscall>, String) {
        let error = world.run(&mut (), "info", &[], change).unwrap_err();
        let text = error.to_string();
        match error {
            Error::BadCall { field, syscall } => (field, syscall, text),
            other => panic!("{other:?}"),
        }
    }
    let world = &mut World::new();
    let (field, _, text) = wrong(world, |c| c.contract = Felt::ZERO);
    assert_eq!(field, "contract");
    assert_eq!(text, "nothing ran, because `contract` is wrong");
    let tx = Transaction {
        version: Version::Old {
            version: 3,
            max_fee: 0,
        },
        ..TX
    };
    assert_eq!(wrong(world, |c| c.tx = Some(&tx)).0, "tx.bounds");
    let mut rules = STARKNET_0_14_4;
    rules.syscalls.storage_read = Price::Gas(0);
    let (field, syscall, text) = wrong(world, |c| c.rules = &rules);
    assert_eq!(
        (field, syscall),
        ("rules.syscalls[].base", Some(Syscall::StorageRead))
    );
    assert!(text.ends_with("for StorageRead"));
    rules = STARKNET_0_14_4;
    rules.max_events = 0;
    assert_eq!(wrong(world, |c| c.rules = &rules).0, "rules.max_events");
}

#[test]
fn limits_are_no_verdict() {
    let mut world = World::new();
    let engine = world.code.class.engine().clone();
    let limits = Limits {
        cache_pairs: 3,
        ..Limits::default()
    };
    assert!(matches!(
        Worker::with_limits(&engine, &limits),
        Err(Error::BadLimits {
            field: "limits.cache_pairs"
        })
    ));
    let limits = Limits {
        steps: 1000,
        ..Limits::default()
    };
    world.worker = Worker::with_limits(&engine, &limits).unwrap();
    match world.run(&mut (), "pedersen", &[felt(1000)], |_| {}) {
        Err(Error::Unsupported(x)) => {
            assert_eq!(x.failure.reason, Reason::Limit);
            assert_eq!(x.failure.field, Some("limits.steps"));
            let text = x.failure.to_string();
            assert!(text.contains("more than the `limits.steps`"), "{text}");
        }
        other => panic!("{other:?}"),
    }
    // The way on: the same call on a large worker.
    world.worker = Worker::with_limits(&engine, &Limits::large()).unwrap();
    let receipt = world.run(&mut (), "pedersen", &[felt(1000)], |_| {});
    receipt.unwrap().returned().unwrap();
}

#[test]
fn a_class_of_another_engine_is_refused() {
    let (mut world, other) = (World::new(), World::new());
    let (name, args) = asks("class_code");
    let mut node = Node::new(&other);
    let error = world.run(&mut node, name, &args, |_| {}).unwrap_err();
    assert_eq!(
        error.to_string(),
        "Host::class_code failed: the class was compiled with another Engine than the worker's"
    );
    let run = world.run(&mut (), "info", &[], |c| c.code = &other.code);
    assert!(matches!(
        run,
        Err(Error::BadCall {
            field: "code.image",
            ..
        })
    ));
}

#[test]
fn a_receipt_owns_all_that_happened() {
    let mut world = World::new();
    let mut node = Node::new(&world);
    let (keys, data) = ([felt(7)], [felt(8), felt(9)]);
    let args = [felt(1), keys[0], felt(2), data[0], data[1]];
    let first = world.run(&mut node, "emit", &args, |_| {}).unwrap();
    // The next calls use the same memory of the worker.
    let (name, args) = asks("deploy_address");
    let second = world.run(&mut node, name, &args, |_| {}).unwrap();
    let (name, args) = asks("block_hash");
    let third = world.run(&mut node, name, &args, |_| {}).unwrap();
    drop(world);

    let output = first.returned().unwrap();
    let event = Event {
        call: 0,
        contract: felt(0x100),
        keys: keys.to_vec(),
        data: data.to_vec(),
    };
    assert_eq!(output.events, [event]);
    assert_eq!(output.total.syscall(Syscall::EmitEvent).count, 1);
    assert_eq!(output.total.holes, None, "nobody asked for them");
    assert!(first
        .to_string()
        .contains("\nevents   0x100: [0x7] [0x8, 0x9]"));

    let output = second.returned().unwrap();
    let address = Deploy {
        deployer: felt(0x100),
        class_hash: felt(0xc1a55),
        salt: Felt::ZERO,
        args: &[Felt::ONE],
    }
    .address();
    let change = AccessKind::Deploy {
        contract: address,
        class_hash: felt(0xc1a55),
    };
    assert_eq!(output.changes().collect::<Vec<_>>(), [&change]);
    let usage = output.total.syscall(Syscall::Deploy);
    assert_eq!((usage.count, usage.items), (1, 1));
    let [outer, inner] = &second.calls[..] else {
        panic!("two calls");
    };
    assert_eq!((outer.parent, outer.via, outer.depth), (None, None, 1));
    assert_eq!((inner.parent, inner.via), (Some(0), Some(Syscall::Deploy)));
    assert_eq!(
        (inner.kind, inner.contract, &*inner.args),
        (Kind::Constructor, address, &[Felt::ONE][..])
    );
    assert_eq!(outer.own.steps + inner.own.steps, output.total.steps);

    let output = third.returned().unwrap();
    let access = AccessKind::BlockHash {
        number: 100,
        hash: felt(100),
    };
    assert_eq!(
        (output.accesses[0].what, output.accesses[0].apply),
        (access, false)
    );
    assert_eq!(output.changes().count(), 0);
}

#[test]
fn an_ended_call_pays_for_its_gas_and_says_what_it_wanted() {
    let mut world = World::new();
    let mut node = Node::new(&world);
    let (nobody, info) = (felt(0x9999), Felt::selector("info"));
    let receipt = world.run(&mut node, "call", &[nobody, info, Felt::ZERO], |_| {});
    let receipt = receipt.unwrap();
    let Outcome::Ended(failure) = &receipt.outcome else {
        panic!("{receipt}");
    };
    assert_eq!(failure.reason, Reason::NoContract);
    let refused = Refused {
        kind: Kind::External,
        via: Some(Syscall::CallContract),
        contract: nobody,
        class_hash: Felt::ZERO,
        selector: info,
    };
    assert_eq!(failure.refused, Some(refused));
    assert_eq!(receipt.gas_used + failure.gas_left, 1_000_000_000);
    assert!(receipt.gas_used > 91_360 - 10_000, "at least the syscall");
    assert_eq!(receipt.calls[0].status, Status::Open);
    assert!(receipt.calls[0].undone);
    assert!(failure.accesses.is_empty());
    let text = receipt.returned().unwrap_err().to_string();
    assert!(
        text.starts_with("the call ended: nothing is deployed at 0x9999, in CallContract, at pc "),
        "{text}"
    );
}

/// 40 + 2, in the contract of the quick start.
fn add(worker: &mut Worker, class: Class) {
    let code = code(class);
    let call = Call {
        rules: &STARKNET_0_14_4,
        code: &code,
        class_hash: Felt::ZERO,
        mode: Mode::Execute,
        kind: Kind::External,
        contract: Felt::ONE,
        selector: Felt::selector("add"),
        caller: Felt::ZERO,
        args: &[felt(40), felt(2)],
        gas: 100_000,
        steps: None,
        block: None,
        tx: None,
        seed: None,
        count_holes: false,
    };
    let receipt = worker.call(&mut (), &call).unwrap();
    assert_eq!(receipt.returned().unwrap().result, [felt(42)]);
}

/// CI runs this under ThreadSanitizer. The threads wait for nobody, so a write to
/// the shared class or engine shows.
#[test]
fn threads_run_one_class_at_once() {
    let engine = Engine::new().unwrap();
    let class = Class::from_casm(&engine, casm("examples/hello.casm.json")).unwrap();
    thread::scope(|s| {
        for _ in 0..4 {
            s.spawn(|| {
                let mut worker = Worker::new(&engine).unwrap();
                (0..50).for_each(|_| add(&mut worker, class.clone()));
            });
        }
    });
}

#[test]
fn threads_share_classes_in_a_cache() {
    fn shared<T: Send + Sync + 'static>() {}
    shared::<(Engine, Class, Code, Rules, Receipt, Error, ClassError)>();
    fn moved<T: Send + 'static>() {}
    moved::<Worker>();

    let engine = Engine::new().unwrap();
    let cache: Mutex<HashMap<&str, Class>> = Mutex::default();
    let json = casm("examples/hello.casm.json");
    thread::scope(|s| {
        for _ in 0..4 {
            s.spawn(|| {
                let mut worker = Worker::new(&engine).unwrap();
                for _ in 0..50 {
                    // Whoever comes first compiles, all others take a handle.
                    let mut cache = cache.lock().unwrap();
                    let class = cache
                        .entry("hello")
                        .or_insert_with(|| Class::from_casm(&engine, &json).unwrap());
                    let class = class.clone();
                    drop(cache);
                    add(&mut worker, class);
                }
            });
        }
    });
}

#[test]
fn handles_may_go_in_any_order() {
    let engine = Engine::new().unwrap();
    let class = Class::from_casm(&engine, casm("examples/hello.casm.json")).unwrap();
    let mut worker = Worker::new(&engine).unwrap();
    drop(engine);
    add(&mut worker, class.clone());
    drop(worker);
    // In another thread, and with the engine that the class kept.
    let run = move || add(&mut Worker::new(class.engine()).unwrap(), class.clone());
    thread::spawn(run).join().unwrap();
}

#[test]
fn a_class_that_cannot_load_says_why() {
    let engine = Engine::new().unwrap();
    let load = |json: &str| Class::from_casm(&engine, json).unwrap_err().to_string();
    let good = casm("examples/hello.casm.json");
    let start = "this is no compiled class (CASM JSON): ";
    assert!(load("{").starts_with(start));
    assert!(load("[]").ends_with("`prime` is not Starknet's"));
    assert!(load(r#"{"sierra_program": []}"#).contains("Set `casm = true` in Scarb.toml"));
    let bad = good.replace("\"0xa0680017fff8000\"", "10");
    assert_eq!(load(&bad), format!("{start}`bytecode` is no list of felts"));
    let bad = good.replace("range_check", "abacus");
    assert!(load(&bad).contains("an entry point is malformed: {\"builtins\":[\"abacus\"]"));
    let bad = good.replace("\"L1_HANDLER\"", "\"L2_HANDLER\"");
    assert!(load(&bad).ends_with("`entry_points_by_type` lacks a kind"));
    let bad = good.replace("\"hints\"", "\"tips\"");
    assert!(load(&bad).ends_with("the table of hints is no list of [pc, [hint, ...]]"));
    let bad = good.replace("TestLessThanOrEqual", "GuessTheWeather");
    assert_eq!(
        load(&bad).rsplit_once(": ").unwrap().0,
        "the class cannot load: hint GuessTheWeather at pc 0"
    );
    let bad = good.replace("\"offset\":0,\"builtins\"", "\"offset\":5000,\"builtins\"");
    assert_eq!(
        load(&bad),
        "the class cannot load: entry at pc 5000: it lies outside the code"
    );
    // Without JSON.
    let entry = Entry {
        kind: Kind::External,
        selector: Felt::ONE,
        pc: 0,
        builtins: vec![Builtin::RangeCheck; 13],
    };
    let error = Class::new(&engine, &[Felt::ONE], &[], &[entry]).unwrap_err();
    assert!(error.to_string().ends_with("it has too many builtins"));
}

/// Where a cell of a syscall's request comes from.
enum From_ {
    Arg(u64),
    /// A cell of the requests and answers so far.
    Cell(u64),
}

/// A contract that makes these syscalls, of (name, request, cells of the answer),
/// and returns the cells from `first` to `last`.
fn syscalls(
    engine: &Engine,
    list: &[(&'static str, Vec<From_>, u64)],
    (first, last): (u64, u64),
) -> Class {
    let load_arg = |i: u64| 0x4802_8000_7ffc_8000 + (i << 32); // [ap] = [[fp-4]+i]
    let load_cell = |i: u64| 0x4802_8000_7ffb_8000 + (i << 32); // [ap] = [[fp-5]+i]
    let store = |i: u64| 0x4002_8000_7ffb_7fff + (i << 32); // [[fp-5]+i] = [ap-1]
    let address = |i: u64| [Felt::from(0x4826_8001_7ffb_8000_u64), i.into()]; // [ap] = fp-5+i
    let push = |x: Felt| [Felt::from(0x4806_8001_7fff_8000_u64), x];
    let (mut code, mut hints, mut at, mut gas) = (Vec::new(), Vec::new(), 0, None);
    for (name, request, answer) in list {
        code.extend(push(Felt::short_string(name)));
        code.push(store(at).into());
        code.push(match gas {
            None => Felt::from(0x480a_7ffa_7fff_8000_u64), // [ap] = [fp-6]
            Some(cell) => load_cell(cell).into(),
        });
        code.push(store(at + 1).into());
        for (i, from) in request.iter().enumerate() {
            code.push(match from {
                From_::Arg(i) => load_arg(*i).into(),
                From_::Cell(i) => load_cell(*i).into(),
            });
            code.push(store(at + 2 + i as u64).into());
        }
        let mut hint = raw::CvmHint {
            pc: code.len(),
            kind: raw::CVM_SYSCALL,
            ..Default::default()
        };
        hint.args[0].kind = raw::CVM_ADD_IMM;
        hint.args[0].a = raw::CvmRef { fp: 1, offset: -5 };
        hint.args[0].imm.limb[0] = at;
        hints.push(hint);
        gas = Some(at + 2 + request.len() as u64);
        at += 2 + request.len() as u64 + 2 + answer;
        code.push(load_cell(gas.unwrap()).into());
    }
    code.push(load_cell(gas.unwrap()).into());
    code.extend(address(at));
    code.extend(push(Felt::ZERO)); // success
    code.extend(address(first));
    code.extend(address(last));
    code.push(Felt::from(0x208b_7fff_7fff_7ffe_u64)); // return
    let entry = Entry {
        kind: Kind::External,
        selector: Felt::selector("run"),
        pc: 0,
        builtins: vec![],
    };
    Class::new(engine, &code, &hints, &[entry]).unwrap()
}

/// Keeps the questions and answers with points of its own.
struct Curves(Vec<(Curve, SecpOp)>);

impl Host for Curves {
    fn secp(&mut self, curve: Curve, op: SecpOp) -> Result<Option<SecpPoint>, Stop> {
        self.0.push((curve, op));
        let n = self.0.len() as u64;
        let found = !matches!(op, SecpOp::FromX { x: [0, ..], .. });
        Ok(found.then_some(SecpPoint {
            x: [n, 0, 0, 0],
            y: [0, 0, 0, n],
        }))
    }
}

#[test]
fn curve_arithmetic_is_asked_for_in_types() {
    use From_::{Arg, Cell};
    let mut world = World::new();
    let engine = world.code.class.engine().clone();
    let list = [
        // Request 0 to 5, answer 6 to 9: gas, 0, 0 for a point, the point.
        ("Secp256k1New", vec![Arg(0), Arg(1), Arg(2), Arg(3)], 2),
        // 10 to 14, 15 to 18.
        ("Secp256k1GetPointFromX", vec![Arg(0), Arg(1), Arg(4)], 2),
        // 19 to 22, 23 to 25.
        ("Secp256k1Add", vec![Cell(9), Cell(18)], 1),
        // 26 to 30, 31 to 33.
        ("Secp256k1Mul", vec![Cell(25), Arg(2), Arg(3)], 1),
        // 34 to 36, 37 to 42: gas, 0, x, y.
        ("Secp256k1GetXy", vec![Cell(33)], 4),
    ];
    let class = syscalls(&engine, &list, (39, 43));
    world.code = code(class);
    let args = [1, 2, 3, 4, 1].map(felt);
    let mut host = Curves(Vec::new());
    let receipt = world.run(&mut host, "run", &args, |_| {}).unwrap();
    // x = 4, y = 4 * 2^192, each in two halves of 128 bits.
    let high = Felt::from(4_u128 << 64);
    let result = &receipt.returned().unwrap().result;
    assert_eq!(*result, [felt(4), felt(0), felt(0), high]);
    let point = |n| SecpPoint {
        x: [n, 0, 0, 0],
        y: [0, 0, 0, n],
    };
    let given = SecpPoint {
        x: [1, 0, 2, 0],
        y: [3, 0, 4, 0],
    };
    let from_x = SecpOp::FromX {
        x: [1, 0, 2, 0],
        odd: true,
    };
    let asked = [
        SecpOp::New(given),
        from_x,
        SecpOp::Add(point(1), point(2)),
        SecpOp::Mul(point(3), [3, 0, 4, 0]),
    ];
    assert_eq!(host.0, asked.map(|op| (Curve::Secp256k1, op)));

    // No such point on the other curve: the answer is 1.
    let list = [("Secp256r1GetPointFromX", vec![Arg(0), Arg(1), Arg(2)], 2)];
    world.code = code(syscalls(&engine, &list, (7, 8)));
    let args = [0, 2, 0].map(felt);
    let receipt = world.run(&mut host, "run", &args, |_| {}).unwrap();
    assert_eq!(receipt.returned().unwrap().result, [Felt::ONE]);
    assert_eq!(host.0[4].0, Curve::Secp256r1);
    let error = world.run(&mut (), "run", &args, |_| {}).unwrap_err();
    assert!(error.to_string().contains("`Host::secp`"));
}

#[test]
fn a_host_can_be_chosen_while_running() {
    let mut world = World::new();
    let node: &mut dyn Host = &mut Node::new(&world);
    let receipt = world.run(node, "block_hash", &[felt(100)], |_| {}).unwrap();
    assert_eq!(receipt.returned().unwrap().result, [felt(100)]);
}
