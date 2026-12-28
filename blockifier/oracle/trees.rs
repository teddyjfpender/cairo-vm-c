//! Whole transactions over trees of calls. Play is a contract whose arguments are a
//! script: ../fixtures/README.md. Both executors run each script, alone in a block
//! and then many in one, and check.rs compares all that Blockifier says about it.
use super::{check, starknet};
use blockifier::{
    blockifier::transaction_executor::{
        BlockExecutionSummary, TransactionExecutor, TransactionExecutorError,
    },
    bouncer::BouncerConfig,
    context::BlockContext,
    execution::contract_class::{CompiledClassV1, RunnableCompiledClass},
    transaction::{
        account_transaction::AccountTransaction, objects::TransactionExecutionInfo,
        transaction_execution::Transaction,
    },
};
use blockifier_c::{self as bf, casm, Engine, Felt as Word};
use oracle::DictStateReader;
use starknet_api::{
    abi::abi_utils::{get_fee_token_var_address, selector_from_name},
    block::{BlockHash, BlockHashAndNumber, BlockNumber, GasPrice},
    contract_class::SierraVersion,
    core::{ClassHash, ContractAddress, Nonce},
    data_availability::DataAvailabilityMode,
    executable_transaction::{AccountTransaction as Account, InvokeTransaction as Invoke},
    execution_resources::GasAmount,
    state::StorageKey,
    transaction::{
        fields::{
            AccountDeploymentData, AllResourceBounds, PaymasterData, ResourceBounds,
            TransactionSignature, ValidResourceBounds,
        },
        InvokeTransaction, InvokeTransactionV3,
    },
};
use starknet_types_core::felt::Felt;
use std::{collections::BTreeMap, fs};

const SENDER: u64 = 0x100;
const OLD_SENDER: u64 = 0x101;
const STRK: u64 = 0x400;
const FUNDS: u64 = 1_000_000_000_000_000;
/// Three play contracts that are metered by gas and one by steps.
const A: u64 = 0x1000;
const B: u64 = 0x2000;
const C: u64 = 0x3000;
const OLD: u64 = 0x4000;
const NOBODY: u64 = 0x999;
/// The class, metered by gas and by steps.
const BY_GAS: u64 = 0xc1a55;
const BY_STEPS: u64 = 0xc1a56;
const ACCOUNT: u64 = 0xacc;
const OLD_ACCOUNT: u64 = 0xacd;
const TOKEN: u64 = 0x2222;
const PASSWORD: &str = "0x50415353574f5244";
const MUCH: u64 = 900_000_000;
const ENOUGH: u64 = 1_000_000;

fn felt(n: u64) -> Felt {
    Felt::from(n)
}

/// One line of a script.
fn line(what: u64, arguments: &[u64]) -> Vec<Felt> {
    std::iter::once(&what)
        .chain(arguments)
        .map(|n| felt(*n))
        .collect()
}

/// A line that ends in the script of another call.
fn below(what: u64, arguments: &[u64], script: &[Vec<Felt>]) -> Vec<Felt> {
    let script = script.concat();
    [
        line(what, arguments),
        vec![felt(script.len() as u64)],
        script,
    ]
    .concat()
}

#[derive(Clone)]
struct Case {
    name: String,
    sender: u64,
    contract: u64,
    password: &'static str,
    gas: u64,
    /// The bound of L1 data gas.
    data: u64,
    /// Instead of the script, pay this much to somebody.
    spend: Option<u64>,
    script: Vec<Felt>,
}

fn case(name: &str, script: Vec<Vec<Felt>>) -> Case {
    Case {
        name: name.into(),
        sender: SENDER,
        contract: A,
        password: PASSWORD,
        gas: MUCH,
        data: ENOUGH,
        spend: None,
        script: script.concat(),
    }
}

fn chosen() -> Vec<Case> {
    let traces = || [line(2, &[2, 7]), line(3, &[1, 2]), line(4, &[0xe7, 2])].concat();
    let deep =
        |calls: usize| (0..calls).fold(vec![], |inner, i| vec![below(5, &[[A, B][i % 2]], &inner)]);
    let mut cases = vec![
        case("nothing", vec![]),
        case(
            "storage",
            vec![
                line(1, &[2]),
                line(1, &[3]),
                line(2, &[2, 9]),
                line(1, &[2]),
                line(2, &[2, A + 2]),
                line(2, &[3, 0]),
                line(2, &[4, 0]),
                line(1, &[2]),
            ],
        ),
        case(
            "events",
            vec![
                line(3, &[0, 0]),
                line(3, &[2, 3]),
                below(5, &[B], &[line(3, &[1, 1])]),
                line(3, &[50, 300]),
            ],
        ),
        case("too_many_keys", vec![traces(), line(3, &[51, 0])]),
        case(
            "messages",
            vec![
                line(4, &[1, 0]),
                below(5, &[B], &[line(4, &[2, 3])]),
                line(4, &[3, 1]),
            ],
        ),
        case(
            "undone",
            vec![
                traces(),
                below(5, &[B], &[traces(), line(1, &[2]), line(0, &[1])]),
                line(1, &[2]),
                traces(),
            ],
        ),
        case(
            "undone_below",
            vec![
                below(
                    5,
                    &[B],
                    &[traces(), below(5, &[C], &[traces()]), line(0, &[1])],
                ),
                below(5, &[C], &[line(1, &[2])]),
            ],
        ),
        case(
            "library",
            vec![
                below(6, &[BY_GAS], &[line(14, &[]), traces()]),
                line(1, &[2]),
            ],
        ),
        case(
            "deploy",
            vec![
                below(7, &[BY_GAS, 5, 0], &[line(14, &[]), traces()]),
                below(7, &[BY_GAS, 6, 1], &[]),
                below(7, &[BY_STEPS, 6, 0], &[traces()]),
            ],
        ),
        case(
            "deploy_fails",
            vec![
                traces(),
                below(
                    7,
                    &[BY_GAS, 5, 0],
                    &[traces(), line(10, &[34]), line(0, &[3])],
                ),
            ],
        ),
        case(
            "deploy_twice",
            vec![
                below(7, &[BY_GAS, 5, 0], &[]),
                below(7, &[BY_GAS, 5, 0], &[]),
            ],
        ),
        case(
            "classes",
            vec![
                line(9, &[A]),
                line(9, &[NOBODY]),
                line(8, &[BY_STEPS]),
                line(9, &[A]),
                below(5, &[A], &[line(14, &[])]),
                line(8, &[BY_GAS]),
                line(9, &[A]),
            ],
        ),
        case("replaced", vec![line(8, &[BY_STEPS])]),
        // The class is known from a contract that never runs. It is read all the same.
        case("replaced_by_address", vec![line(9, &[OLD]), line(8, &[BY_STEPS])]),
        case(
            "library_by_address",
            vec![line(9, &[OLD]), below(6, &[BY_STEPS], &[line(0, &[1])])],
        ),
        case("class_unknown", vec![line(1, &[2]), line(8, &[0xdead])]),
        case(
            "keccak",
            vec![
                line(10, &[17]),
                line(10, &[51]),
                line(10, &[0]),
                line(10, &[5]),
            ],
        ),
        case("keccak_long", vec![line(10, &[17 * 40])]),
        case("sha256", vec![line(11, &[3]), line(11, &[200])]),
        case("sha512", vec![line(12, &[3]), line(12, &[300])]),
        case(
            "block_hash",
            vec![
                line(13, &[0]),
                line(13, &[9990]),
                line(13, &[9991]),
                line(13, &[9990]),
            ],
        ),
        case(
            "meta",
            vec![
                below(15, &[B], &[line(14, &[]), traces()]),
                below(15, &[B], &[line(0, &[4])]),
            ],
        ),
        case("curve_k1", vec![line(16, &[0, 12345])]),
        case("curve_k1_odd", vec![line(16, &[1, 0])]),
        case("curve_r1", vec![line(17, &[0, 12345])]),
        case("curve_r1_odd", vec![line(17, &[1, 1])]),
        case("dictionary", vec![line(18, &[40])]),
        case("lists", vec![line(19, &[20, 500])]),
        case("builtins", vec![line(20, &[7, 8, 9, 10])]),
        case("panic", vec![traces(), line(0, &[5])]),
        case(
            "panic_late",
            vec![
                traces(),
                line(10, &[170]),
                line(20, &[50, 50, 50, 50]),
                line(0, &[5]),
            ],
        ),
        case(
            "mixed",
            vec![
                traces(),
                below(5, &[OLD], &[traces(), below(5, &[B], &[traces()])]),
                below(5, &[B], &[line(10, &[17])]),
            ],
        ),
        case(
            "mixed_undone",
            vec![
                below(5, &[OLD], &[traces(), line(10, &[34]), line(0, &[1])]),
                below(5, &[B], &[traces()]),
            ],
        ),
        case(
            "mixed_panic",
            vec![
                below(5, &[OLD], &[line(19, &[3, 40]), traces()]),
                line(0, &[1]),
            ],
        ),
        case("nobody", vec![line(1, &[2]), below(5, &[NOBODY], &[])]),
        case(
            "nobody_below",
            vec![below(5, &[B], &[line(1, &[2]), below(5, &[NOBODY], &[])])],
        ),
        case(
            "nobody_by_steps",
            vec![below(
                5,
                &[OLD],
                &[line(19, &[3, 40]), below(5, &[NOBODY], &[])],
            )],
        ),
        // C cannot say which slots the operating system reads here: README.md.
        case(
            "nobody_after_a_write",
            vec![line(2, &[2, 7]), below(5, &[NOBODY], &[])],
        ),
        // More than the usual limits of the C executor: a larger worker runs these.
        case("many_events", vec![line(3, &[0, 0]); 249]),
        case("most_events", vec![line(3, &[0, 0]); 3000]),
        case("too_many_events", vec![line(3, &[0, 0]); 3001]),
        case("many_calls", vec![below(5, &[B], &[]); 249]),
        case("many_reads", (0..1171).map(|key| line(1, &[key])).collect()),
        case(
            "many_events_and_a_panic",
            vec![vec![line(3, &[0, 0]); 249], vec![line(0, &[6])]].concat(),
        ),
        // These succeed, and then fail the check of the fee.
        Case {
            data: 500,
            ..case("data_bound", (20..25).map(|key| line(2, &[key, 7])).collect())
        },
        Case {
            spend: Some(FUNDS - 5),
            ..case("spent", vec![])
        },
        case("deep", deep(48)),
        case("too_deep", deep(49)),
    ];
    // Out of gas, out of steps, and too little for the transaction itself.
    for (i, gas) in [50_000, 700_000, 1_200_000, 1_600_000, 2_500_000, 4_000_000]
        .into_iter()
        .enumerate()
    {
        for (sender, contract) in [
            (SENDER, A),
            (SENDER, OLD),
            (OLD_SENDER, OLD),
            (OLD_SENDER, A),
        ] {
            cases.push(Case {
                sender,
                contract,
                gas,
                ..case(
                    &format!("bounds_{i}_{sender:#x}_{contract:#x}"),
                    vec![
                        traces(),
                        below(5, &[B], &[traces()]),
                        line(19, &[0, 3000]),
                        line(0, &[1]),
                    ],
                )
            });
        }
    }
    cases.push(Case {
        contract: OLD,
        ..case(
            "old",
            vec![traces(), line(10, &[17]), below(5, &[A], &[traces()])],
        )
    });
    cases.push(Case {
        sender: OLD_SENDER,
        ..case("old_sender", vec![traces(), line(14, &[])])
    });
    cases.push(Case {
        password: "0x1",
        ..case("wrong_password", vec![traces()])
    });
    cases.push(Case {
        password: "0x1",
        sender: OLD_SENDER,
        ..case("wrong_password_old", vec![])
    });
    cases
}

/// Knuth's generator, to draw the same trees everywhere.
struct Dice(u64);
impl Dice {
    fn below(&mut self, n: u64) -> u64 {
        self.0 = self
            .0
            .wrapping_mul(6364136223846793005)
            .wrapping_add(1442695040888963407);
        (self.0 >> 33) % n
    }
    fn one_of(&mut self, list: &[u64]) -> u64 {
        list[self.below(list.len() as u64) as usize]
    }
}

/// Up to five lines, and calls up to five deep.
fn drawn(dice: &mut Dice, depth: u64) -> Vec<Vec<Felt>> {
    let mut lines = vec![];
    for _ in 0..=dice.below(5) {
        let inner = if depth < 5 { dice.below(8) } else { 0 };
        let key = dice.below(5);
        lines.push(match inner {
            1..=3 => below(
                5,
                &[dice.one_of(&[A, B, B, C, C, OLD])],
                &drawn(dice, depth + 1),
            ),
            4 => below(
                6,
                &[dice.one_of(&[BY_GAS, BY_GAS, BY_STEPS])],
                &drawn(dice, depth + 1),
            ),
            5 => {
                let class = dice.one_of(&[BY_GAS, BY_GAS, BY_STEPS]);
                let at = [class, dice.below(1 << 20), dice.below(2)];
                below(
                    7,
                    &at,
                    &if dice.below(2) == 0 {
                        vec![]
                    } else {
                        drawn(dice, depth + 2)
                    },
                )
            }
            _ => match dice.below(24) {
                0..=3 => line(1, &[key]),
                4..=8 => line(2, &[key, dice.below(3)]),
                9..=11 => line(3, &[dice.below(3), dice.below(4)]),
                12..=13 => line(4, &[dice.below(100), dice.below(3)]),
                14 => line(8, &[dice.one_of(&[BY_GAS, BY_STEPS])]),
                15 => line(9, &[dice.one_of(&[A, B, C, OLD, NOBODY])]),
                16 => line(10, &[dice.one_of(&[0, 5, 17, 34])]),
                17 => line(11, &[dice.below(150)]),
                18 => line(12, &[dice.below(150)]),
                19 => line(13, &[dice.one_of(&[0, 7, 9990, 9991])]),
                20 => below(15, &[dice.one_of(&[A, B, C])], &drawn(dice, depth + 2)),
                21 => line(18, &[dice.below(6)]),
                22 => line(14, &[]),
                _ => line(0, &[dice.below(100)]),
            },
        });
    }
    lines
}

fn random(count: u64, seed: u64) -> Vec<Case> {
    let mut dice = Dice(seed);
    (0..count)
        .map(|i| Case {
            sender: dice.one_of(&[SENDER, SENDER, OLD_SENDER]),
            contract: dice.one_of(&[A, A, OLD]),
            gas: if dice.below(4) == 0 {
                1_000_000 + dice.below(6_000_000)
            } else {
                MUCH
            },
            ..case(&format!("random_{i}"), drawn(&mut dice, 1))
        })
        .collect()
}

fn invoke(case: &Case, nonce: u64, context: &BlockContext) -> Account {
    let bounds = |amount| ResourceBounds {
        max_amount: GasAmount(amount),
        max_price_per_unit: GasPrice(1),
    };
    let n = case.script.len() as u64;
    let call = match case.spend {
        None => vec![
            felt(1),
            felt(case.contract),
            selector_from_name("play").0,
            felt(n + 1),
            felt(n),
        ],
        Some(amount) => vec![
            felt(1),
            felt(STRK),
            selector_from_name("transfer").0,
            felt(3),
            felt(NOBODY),
            felt(amount),
            felt(0),
        ],
    };
    let tx = InvokeTransaction::V3(InvokeTransactionV3 {
        sender_address: case.sender.into(),
        nonce: Nonce(felt(nonce)),
        calldata: [&call[..], &case.script].concat().into(),
        resource_bounds: ValidResourceBounds::AllResources(AllResourceBounds {
            l1_gas: bounds(1_000_000),
            l2_gas: bounds(case.gas),
            l1_data_gas: bounds(case.data),
        }),
        tip: Default::default(),
        signature: TransactionSignature(vec![Felt::from_hex(case.password).unwrap()].into()),
        nonce_data_availability_mode: DataAvailabilityMode::L1,
        fee_data_availability_mode: DataAvailabilityMode::L1,
        paymaster_data: Default::default(),
        account_deployment_data: Default::default(),
        proof_facts: Default::default(),
    });
    Account::Invoke(Invoke::create(tx, &context.chain_info().chain_id).unwrap())
}

/// The state of the Rust side, as C asks for it.
struct Snapshot<'a> {
    leaves: Vec<(bf::Key, Word)>,
    classes: Vec<(Word, bf::Resolved<'a>)>,
}

impl<'a> Snapshot<'a> {
    fn new(state: &DictStateReader, classes: Vec<(Word, bf::Resolved<'a>)>) -> Self {
        use starknet::felt;
        let mut leaves = vec![];
        for ((at, key), value) in &state.storage_view {
            let key = bf::Key::Storage(felt((*at).into()), felt((*key).into()));
            leaves.push((key, felt(*value)));
        }
        for (at, class) in &state.address_to_class_hash {
            leaves.push((bf::Key::ClassHash(felt((*at).into())), felt(class.0)));
        }
        for (hash, _) in &classes {
            leaves.push((bf::Key::Declared(*hash), Word::ONE));
        }
        Self { leaves, classes }
    }
}

impl<'a> bf::Parent<'a> for Snapshot<'a> {
    fn read(&self, key: bf::Key) -> Option<Word> {
        let leaf = self.leaves.iter().find(|leaf| leaf.0 == key);
        Some(leaf.map_or(Word::ZERO, |leaf| leaf.1))
    }
    fn resolve(&self, hash: Word) -> Option<bf::Resolved<'a>> {
        self.classes
            .iter()
            .find(|class| class.0 == hash)
            .map(|class| class.1)
    }
    fn large(&self) -> usize {
        1 << 38
    }
}

type Outcome = Result<
    (Vec<TransactionExecutionInfo>, BlockExecutionSummary),
    (usize, TransactionExecutorError),
>;

fn rust(state: DictStateReader, context: BlockContext, payload: &[Account]) -> Outcome {
    let old = BlockHashAndNumber {
        number: BlockNumber(9990),
        hash: BlockHash(Felt::ONE),
    };
    let mut executor =
        TransactionExecutor::pre_process_and_create(state, context, Some(old), Default::default())
            .unwrap();
    let mut receipts = vec![];
    for tx in payload {
        let tx = AccountTransaction::new_with_default_flags(tx.clone());
        match executor.execute(&Transaction::Account(tx)) {
            Ok((info, _)) => receipts.push(info),
            Err(error) => return Err((receipts.len(), error)),
        }
    }
    let summary = executor.finalize().unwrap();
    Ok((receipts, summary))
}

pub fn run(folder: &str, count: u64, seed: u64, mut context: BlockContext) {
    let read = |name: &str| fs::read_to_string(format!("{folder}/{name}.casm.json")).unwrap();
    let engine = Engine::new().unwrap();
    let mut state = DictStateReader::default();
    let texts = ["account", "play", "token"].map(read);
    let compiled = texts.each_ref().map(|text| {
        casm::compile_with_costs(&engine, &serde_json::from_str(text).unwrap()).unwrap()
    });
    let mut classes = vec![];
    for (hash, file, minor) in [
        (ACCOUNT, 0, 7),
        (OLD_ACCOUNT, 0, 0),
        (BY_GAS, 1, 7),
        (BY_STEPS, 1, 0),
        (TOKEN, 2, 7),
    ] {
        let version = SierraVersion::new(1, minor, 0);
        let class = CompiledClassV1::try_from_json_string(&texts[file], version).unwrap();
        state
            .class_hash_to_class
            .insert(ClassHash(felt(hash)), RunnableCompiledClass::V1(class));
        let (class, cost, _) = &compiled[file];
        classes.push((
            Word::from(hash),
            bf::Resolved {
                class,
                compiled_hash: Word::default(),
                code_bytes: 0,
                sierra: minor >= 7,
                hash: *cost,
                migration: None,
            },
        ));
    }
    for (at, hash) in [
        (SENDER, ACCOUNT),
        (OLD_SENDER, OLD_ACCOUNT),
        (STRK, TOKEN),
        (A, BY_GAS),
        (B, BY_GAS),
        (C, BY_GAS),
        (OLD, BY_STEPS),
    ] {
        state
            .address_to_class_hash
            .insert(at.into(), ClassHash(felt(hash)));
    }
    for sender in [SENDER, OLD_SENDER] {
        let key = get_fee_token_var_address(ContractAddress::from(sender));
        state.storage_view.insert((STRK.into(), key), felt(FUNDS));
    }
    // Even slots have a value from the start.
    for at in [A, B, C, OLD] {
        for key in [0_u64, 2, 4] {
            state
                .storage_view
                .insert((at.into(), StorageKey::from(key)), felt(at + key));
        }
    }
    for number in [0_u64, 7] {
        state.storage_view.insert(
            (1_u64.into(), StorageKey::from(number)),
            felt(number + 5000),
        );
    }
    let snapshot = Snapshot::new(&state, classes);
    context.bouncer_config = BouncerConfig::default();
    let context = context;
    let chain = &context.chain_info().chain_id;
    let block =
        starknet::block(context.block_info(), chain, STRK.into(), 0x500_u64.into()).unwrap();
    let config = bf::Config::default();
    let mut session = bf::Session::new(&engine).unwrap();
    let mut ours = |payload: &[Account]| {
        starknet::execute_verified_report(
            &mut session,
            &snapshot,
            &block,
            Some(Felt::ONE),
            &config,
            payload,
            1,
        )
    };
    let mut alone = |case: &Case| {
        println!("{}", case.name); // what a failed check below is about
        let payload = [invoke(case, 0, &context)];
        let theirs = rust(state.clone(), context.clone(), &payload);
        match (ours(&payload), theirs) {
            (Ok(valid), Ok((receipts, summary))) => {
                let reverted = valid.candidate.receipts[0].reverted;
                check::report(&valid, &receipts, summary);
                if reverted {
                    "reverted"
                } else {
                    "included"
                }
            }
            (Err(starknet::Error::Execution(error)), theirs) => match (error.reason, theirs) {
                (bf::Failure::Rejected, Err(_)) => "rejected",
                (reason, theirs) => panic!("C says {reason:?}, Rust {:?}", theirs.map(|(r, _)| r)),
            },
            (ours, theirs) => panic!("C says {ours:?}, Rust {:?}", theirs.map(|(r, _)| r)),
        }
    };
    let mut tally = BTreeMap::new();
    for case in chosen().iter().chain(&random(count, seed)) {
        let end = alone(case);
        *tally.entry(end).or_insert(0) += 1;
        match case.name.as_str() {
            "nobody_after_a_write" | "too_many_events" | "many_events_and_a_panic" | "data_bound"
            | "spent" => assert_eq!(end, "reverted"),
            "many_events" | "most_events" | "many_calls" | "many_reads" => {
                assert_eq!(end, "included")
            }
            _ => {}
        }
    }
    println!(
        "{} trees matched Blockifier, one per block: {tally:?}",
        tally.values().sum::<i32>()
    );
    // The least gas with which Blockifier includes a tree, and one unit less.
    let exact = [
        "nothing", "storage", "events", "undone", "library", "deploy", "classes", "keccak",
        "sha512", "meta", "curve_k1", "dictionary", "builtins", "mixed", "old", "many_events",
    ];
    for case in chosen().iter().filter(|c| exact.contains(&c.name.as_str())) {
        let with = |gas| Case {
            gas,
            ..case.clone()
        };
        let (mut low, mut high) = (0, MUCH);
        while high - low > 1 {
            let middle = (low + high) / 2;
            let payload = [invoke(&with(middle), 0, &context)];
            match rust(state.clone(), context.clone(), &payload) {
                Ok((receipts, _)) if !receipts[0].is_reverted() => high = middle,
                _ => low = middle,
            }
        }
        assert_eq!(alone(&with(high)), "included");
        assert_ne!(alone(&with(low)), "included");
    }
    println!("{} trees matched at the limit of their gas and one unit below", exact.len());
    // Envelopes that a gateway refuses. Blockifier has no such rule and includes them, so
    // C may not call them wrong: it has to say that it does not know.
    type Change = fn(&mut InvokeTransactionV3);
    fn all(tx: &mut InvokeTransactionV3) -> &mut AllResourceBounds {
        let ValidResourceBounds::AllResources(bounds) = &mut tx.resource_bounds else {
            unreachable!()
        };
        bounds
    }
    let unusual: [(&str, Change); 7] = [
        ("no price", |tx| {
            let bounds = all(tx);
            for bound in [&mut bounds.l1_gas, &mut bounds.l2_gas, &mut bounds.l1_data_gas] {
                bound.max_price_per_unit = GasPrice(0);
            }
        }),
        ("only free gas", |tx| {
            let bounds = all(tx);
            bounds.l1_gas.max_amount = GasAmount(0);
            bounds.l1_data_gas.max_amount = GasAmount(0);
            bounds.l2_gas.max_price_per_unit = GasPrice(0);
        }),
        ("nonce mode", |tx| tx.nonce_data_availability_mode = DataAvailabilityMode::L2),
        ("fee mode", |tx| tx.fee_data_availability_mode = DataAvailabilityMode::L2),
        ("paymaster", |tx| tx.paymaster_data = PaymasterData(vec![Felt::ONE])),
        ("deployment", |tx| {
            tx.account_deployment_data = AccountDeploymentData(vec![Felt::ONE])
        }),
        ("only L1 gas", |tx| {
            tx.resource_bounds = ValidResourceBounds::L1Gas(ResourceBounds {
                max_amount: GasAmount(1_000_000_000),
                max_price_per_unit: GasPrice(1),
            })
        }),
    ];
    for (name, change) in unusual {
        println!("{name}");
        let Account::Invoke(mut tx) = invoke(&case(name, vec![]), 0, &context) else {
            unreachable!()
        };
        let InvokeTransaction::V3(raw) = &mut tx.tx else {
            unreachable!()
        };
        change(raw);
        let tx = Account::Invoke(Invoke::create(tx.tx, chain).unwrap());
        assert!(matches!(
            ours(std::slice::from_ref(&tx)),
            Err(starknet::Error::UnsupportedTransaction(0)
                | starknet::Error::Execution(bf::Error {
                    index: 0,
                    reason: bf::Failure::Unsupported
                }))
        ));
        let mut executor = TransactionExecutor::pre_process_and_create(
            state.clone(),
            context.clone(),
            Some(BlockHashAndNumber {
                number: BlockNumber(9990),
                hash: BlockHash(Felt::ONE),
            }),
            Default::default(),
        )
        .unwrap();
        let tx = Transaction::Account(AccountTransaction::new_for_sequencing(tx));
        assert!(!executor.execute(&tx).unwrap().0.is_reverted());
    }
    println!("{} unusual envelopes: Blockifier includes them, C has no verdict", unusual.len());
    // The same in blocks of forty, where each starts from what the others left. Such a
    // tree can end otherwise than alone. Require the entire batch to agree.
    let (mut blocks, mut together) = (0, 0);
    for sender in [SENDER, OLD_SENDER] {
        let mut left: Vec<_> = chosen()
            .into_iter()
            .chain(random(count, seed))
            .filter(|c| c.sender == sender)
            .collect();
        left.retain(|c| c.gas == MUCH && c.data == ENOUGH && c.spend.is_none() && c.password == PASSWORD && !c.name.contains("deep"));
        let mut remaining = &left[..];
        while !remaining.is_empty() {
            let part = &remaining[..remaining.len().min(40)];
            let payload: Vec<_> = part
                .iter()
                .enumerate()
                .map(|(i, c)| invoke(c, i as u64, &context))
                .collect();
            let (valid, (receipts, summary)) = match (
                ours(&payload),
                rust(state.clone(), context.clone(), &payload),
            ) {
                (Ok(valid), Ok(result)) => (valid, result),
                (
                    Err(starknet::Error::Execution(bf::Error {
                        index,
                        reason: bf::Failure::Full,
                    })),
                    Err((at, TransactionExecutorError::BlockFull)),
                ) => {
                    assert_eq!(index, at);
                    assert!(at > 0);
                    let prefix = &payload[..at];
                    (
                        ours(prefix).unwrap(),
                        rust(state.clone(), context.clone(), prefix).unwrap(),
                    )
                }
                (a, b) => panic!("batch disagreed: C {:?}, Rust {:?}", a.err(), b.err()),
            };
            check::report(&valid, &receipts, summary);
            blocks += 1;
            together += receipts.len();
            remaining = &remaining[receipts.len()..];
        }
    }
    println!("{together} trees in {blocks} blocks matched Blockifier");
}
