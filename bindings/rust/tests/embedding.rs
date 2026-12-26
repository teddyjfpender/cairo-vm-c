use cairo_vm_c::*;

// Same three-packet class as tests/frame.c. The last flag selects
// return or panic after a storage write, dependent read and event.
fn class(engine: &Engine, panic: u64) -> Class<'_> {
    let mut code = [
        0x480680017fff8000,
        0,
        0x400280007ffb7fff,
        0x400380017ffb7ffa,
        0x480680017fff8000,
        0,
        0x400280027ffb7fff,
        0x480280007ffc8000,
        0x400280037ffb7fff,
        0x480280017ffc8000,
        0x400280047ffb7fff,
        0x480680017fff8000,
        0,
        0x400280077ffb7fff,
        0x480280057ffb8000,
        0x400280087ffb7fff,
        0x480680017fff8000,
        0,
        0x400280097ffb7fff,
        0x480280007ffc8000,
        0x4002800a7ffb7fff,
        0x480680017fff8000,
        0,
        0x4002800e7ffb7fff,
        0x4802800b7ffb8000,
        0x4002800f7ffb7fff,
        0x400380107ffb7ffc,
        0x400380117ffb7ffd,
        0x482680017ffb8000,
        13,
        0x400280127ffb7fff,
        0x482680017ffb8000,
        14,
        0x400280137ffb7fff,
        0x480280147ffb8000,
        0x482680017ffb8000,
        22,
        0x480680017fff8000,
        panic,
        0x482680017ffb8000,
        13,
        0x482680017ffb8000,
        14,
        0x208b7fff7fff7ffe,
    ]
    .map(Felt::from);
    code[1] = Felt([0x6167655772697465, 0x53746f72, 0, 0]);
    code[12] = Felt([0x7261676552656164, 0x53746f, 0, 0]);
    code[22] = Felt([0x6d69744576656e74, 0x45, 0, 0]);
    let hints = [(11, 0), (21, 7), (34, 14)].map(|(pc, offset)| {
        let mut args = [Expression::default(); 6];
        args[0] = Expression {
            kind: ExprKind::AddImm,
            a: Reference { fp: 1, offset: -5 },
            imm: offset.into(),
            ..Default::default()
        };
        Hint {
            pc,
            kind: HintKind::Syscall,
            args,
            out: Default::default(),
        }
    });
    let entry = Entry::new(Kind::External, 1.into(), 0, &[]).unwrap();
    engine.compile(&code, &hints, &[entry]).unwrap()
}

fn worker<'a>(image: &'a Class<'_>, flags: u64) -> Worker<'a> {
    let limits = Limits {
        segments: 7,
        stack: 32,
        cells: 24,
        calldata: 2,
        writes: 1,
        events: 1,
        steps: 33,
        flags,
        ..Default::default()
    };
    image
        .worker(Kind::External, 1.into(), Profile::Leaf, limits)
        .unwrap()
}

fn request() -> Request<'static> {
    const ARGS: [Felt; 2] = [Felt([9, 0, 0, 0]), Felt([77, 0, 0, 0])];
    const SLOT: Slot = Slot {
        key: ARGS[0],
        value: Felt([5, 0, 0, 0]),
    };
    Request {
        args: &ARGS,
        state: &[SLOT],
        gas: 75_000,
        steps: 33,
        ..Default::default()
    }
}

#[test]
fn journal_witness_and_retry() {
    let engine = Engine::new(false).unwrap();
    let image = class(&engine, 0);
    for flags in [0, Limits::TRACE, Limits::TRACE | Limits::CHECKED] {
        let mut w = worker(&image, flags);
        assert!(w.witness().is_err());
        let error = w
            .execute(Request {
                steps: 32,
                ..request()
            })
            .err()
            .unwrap();
        assert_eq!(error, Error { code: 9, steps: 32 });
        let prefix = w.witness().unwrap();
        assert_eq!(prefix.error, Some(error));
        assert_eq!(prefix.trace.len(), if flags == 0 { 0 } else { 32 });
        for _ in 0..3 {
            let r = w.execute(request()).unwrap();
            assert_eq!(r.outcome, Outcome::Return);
            assert_eq!((r.steps, r.syscalls, r.gas_left), (33, 3, 960));
            assert_eq!(r.word(0).unwrap(), 77.into());
            assert_eq!(r.word(1).unwrap_err().code, 3);
            assert_eq!(
                r.writes,
                &[Slot {
                    key: 9.into(),
                    value: 77.into()
                }]
            );
            assert_eq!(r.events.len(), 1);
            let witness = r.witness().unwrap();
            assert_eq!(witness.segment_len(4), 2);
            assert_eq!(
                witness.read(r.events[0].data.begin),
                Some(Value::Felt(77.into()))
            );
            assert_eq!(
                witness.read(Address {
                    segment: 1,
                    offset: 1
                }),
                Some(Value::Pointer(Address {
                    segment: 3,
                    offset: 0
                }))
            );
            assert_eq!(
                witness.read(Address {
                    segment: -1,
                    offset: 0
                }),
                None
            );
            assert_eq!(
                witness.final_regs.pc,
                Address {
                    segment: 6,
                    offset: 0
                }
            );
            if flags != 0 {
                assert_eq!(witness.trace[0].pc, Address::default());
            }
        }
        w.reset();
        assert!(w.witness().is_err());
    }
}

#[test]
fn panic_has_payload_without_journal() {
    let engine = Engine::new(false).unwrap();
    let image = class(&engine, 1);
    let mut w = worker(&image, Limits::TRACE);
    let r = w.execute(request()).unwrap();
    assert_eq!(r.outcome, Outcome::Panic);
    assert_eq!(r.word(0).unwrap(), 77.into());
    assert!(r.writes.is_empty() && r.events.is_empty());
    assert!(r.witness().unwrap().panicked);
}

#[test]
fn rejected_inputs_do_not_retain_receipts() {
    let engine = Engine::new(false).unwrap();
    let image = class(&engine, 0);
    let mut w = worker(&image, 0);
    assert!(Entry::new(Kind::External, 1.into(), 0, &[Builtin::Arena; 13]).is_err());
    assert!(engine.compile(&[], &[], &[]).is_err());
    assert!(image
        .worker(Kind::External, 2.into(), Profile::Leaf, Limits::default())
        .is_err());
    let req = request();
    for bad in [
        Request { gas: 9_999, ..req },
        Request { steps: 34, ..req },
        Request {
            args: &[Felt::default(); 3],
            ..req
        },
        Request {
            state: &[req.state[0]; 2],
            ..req
        },
        Request {
            points: &[[Felt::default(); 2]],
            ..req
        },
        Request {
            caller: Felt([u64::MAX; 4]),
            ..req
        },
    ] {
        assert!(w.execute(req).is_ok());
        assert!(w.execute(bad).is_err());
        assert!(w.witness().is_err());
    }
}

#[test]
fn concurrent_distinct_workers() {
    let engine = Engine::new(false).unwrap();
    let image = class(&engine, 0);
    std::thread::scope(|scope| {
        for n in 1..=4 {
            let image = &image;
            scope.spawn(move || {
                let mut w = worker(image, 0);
                let r = w
                    .execute(Request {
                        args: &[9.into(), Felt::from(n)],
                        ..request()
                    })
                    .unwrap();
                assert_eq!(r.word(0).unwrap(), Felt::from(n));
            });
        }
    });
}
