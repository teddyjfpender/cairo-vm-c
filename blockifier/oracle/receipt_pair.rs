//! Pairs stop at owned native records or a private PVEXCAP1 buffer.
//! No cross-engine inputs.
use super::*;
use capture::{Anchor, Probe};

pub type Records = (Vec<TransactionHash>, Vec<TransactionExecutionInfo>);

// Same timed conversion on the signed fixture and archive execution path.
pub fn execute_typed<R: StateReader + Clone + Sync>(
    runner: &mut paired::Runner<'_>,
    parent: &R,
    ctx: &BlockContext,
    old: &BlockHashAndNumber,
    payload: &[Account],
) -> (u64, node::Output, Records) {
    let clock = Instant::now();
    let (_, candidate) = runner.execute(parent, ctx, old, payload);
    let records = full::records(&candidate.report.candidate, ctx);
    (clock.elapsed().as_nanos() as u64, candidate, records)
}

pub fn check(
    expected: usize,
    height: u64,
    c: &node::Output,
    hashes: &[TransactionHash],
    infos: &[TransactionExecutionInfo],
    rust: &RustOutput,
) {
    assert_eq!(hashes.len(), expected);
    assert_eq!(hashes, rust.hashes.as_slice());
    assert_eq!(infos.len(), rust.infos.len());
    c.check_native(&rust.hashes, &rust.infos).unwrap();
    for (i, (mine, theirs)) in infos.iter().zip(&rust.infos).enumerate() {
        assert_eq!(mine, theirs, "full receipt at height {height}, index {i}");
    }
}

pub struct Pair {
    pub rust: RustOutput,
    pub c: node::Output,
    pub c_ns: u64,
    pub c_hashes: Vec<TransactionHash>,
    pub c_infos: Vec<TransactionExecutionInfo>,
    pub c_capture: Probe,
    pub rust_capture: Probe,
    rust_first: bool,
}

impl Pair {
    pub fn sample(&self, extra: [usize; 4]) -> Value {
        let arm = |ns: u64, p: &Probe| json!({
            "execution_witness_ns": ns, "retain_ns": p.retain_ns, "encode_ns": p.encode_ns,
            "total_ns": ns + p.retain_ns + p.encode_ns, "bytes": p.bytes.len(),
        });
        json!({
            "owned": self.c_capture.owned, "rust_first": self.rust_first, "transactions": self.c_infos.len(),
            "paid_reverts": self.c.report.reverts.len(),
            "additional_rust_capture_reads": extra,
            "c": arm(self.c_ns, &self.c_capture), "rust": arm(self.rust.ns, &self.rust_capture),
        })
    }
}

pub fn measure<R: StateReader + Clone + Send + Sync + 'static>(
    runner: &mut paired::Runner<'_>,
    pool: Option<&Pool<R>>,
    config: &TransactionExecutorConfig,
    parent: &R,
    ctx: &BlockContext,
    old: &BlockHashAndNumber,
    txs: &[InvokeTransaction],
    payload: &[Account],
    anchor: Anchor,
    rust_first: bool,
    owned: bool,
) -> Pair {
    assert_eq!(anchor.block_number, ctx.block_info().block_number.0);
    assert_eq!(txs.len(), payload.len());
    let rust = || {
        let mut out = execute(pool, config, parent, ctx, old, txs, true);
        let probe = Probe::measure(anchor, &out.hashes, &mut out.infos, out.witness.take().unwrap(), owned);
        (out, probe)
    };
    let mut c = || {
        let start = Instant::now();
        let (_, out, (hashes, mut infos)) = execute_typed(runner, parent, ctx, old, payload);
        let reads = out.capture_reads(parent).unwrap();
        let ns = start.elapsed().as_nanos() as u64;
        let probe = Probe::measure(anchor, &hashes, &mut infos, reads, owned);
        (out, hashes, infos, ns, probe)
    };
    let ((mut rust, mut rust_capture), (c, c_hashes, mut c_infos, c_ns, mut c_capture)) = if rust_first {
        (rust(), c())
    } else {
        let first = c();
        (rust(), first)
    };
    // All validation is outside the two measured arms, on every round.
    assert_eq!(rust_capture.owned, c_capture.owned);
    rust_capture.verify(anchor, &rust.hashes, &mut rust.infos);
    c_capture.verify(anchor, &c_hashes, &mut c_infos);
    check(txs.len(), anchor.block_number, &c, &c_hashes, &c_infos, &rust);
    rust.witness = Some(rust_capture.reads().clone());
    Pair { rust, c, c_hashes, c_infos, c_ns, c_capture, rust_capture, rust_first }
}

#[allow(dead_code)]
pub mod signed {
    include!("../../main.rs");
    use super::{measure, paired, Anchor};
    use crate::node::Registry;
    use blockifier::state::{errors::StateError, state_api::StateResult};
    use starknet_api::core::CompiledClassHash;
    use std::sync::Arc;
    use blockifier_c as bf;
    use starknet_api::{
        block::{BlockHash, BlockHashAndNumber},
        contract_class::compiled_class_hash::{HashVersion, HashableCompiledClass},
        state::StorageKey,
        transaction::fields::TransactionSignature,
    };
    use starknet_crypto::{get_public_key, rfc6979_generate_k, sign};
    include!("payment.rs");

    // Classes here were just hashed and bound by insert_verified. Match
    // the archive reader's O(1) V2 lookup during bouncer migration checks.
    // DictStateReader's default would hash the entire CASM again in Rust.
    #[derive(Clone)]
    struct Fixture(Arc<DictStateReader>);

    impl StateReader for Fixture {
        fn get_storage_at(&self, a: ContractAddress, k: StorageKey) -> StateResult<Felt> {
            self.0.get_storage_at(a, k)
        }
        fn get_nonce_at(&self, a: ContractAddress) -> StateResult<Nonce> {
            self.0.get_nonce_at(a)
        }
        fn get_class_hash_at(&self, a: ContractAddress) -> StateResult<ClassHash> {
            self.0.get_class_hash_at(a)
        }
        fn get_compiled_class(&self, h: ClassHash) -> StateResult<RunnableCompiledClass> {
            self.0.get_compiled_class(h)
        }
        fn get_compiled_class_hash(&self, h: ClassHash) -> StateResult<CompiledClassHash> {
            self.0.get_compiled_class_hash(h)
        }
        fn get_compiled_class_hash_v2(
            &self,
            h: ClassHash,
            _: &RunnableCompiledClass,
        ) -> StateResult<CompiledClassHash> {
            self.0.compiled_hashes.get(&h).copied().ok_or(StateError::UndeclaredClassHash(h))
        }
    }

    pub fn run(args: &[String]) {
        let owned = args.last().is_some_and(|arg| arg == "--owned-receipts");
        let args = if owned { &args[..args.len() - 1] } else { args };
        assert!(args.len() == 5 || (args.len() == 6 && args[5] == "--chained-os"));
        let count = args[3].parse::<usize>().unwrap();
        let rounds = args[4].parse::<usize>().unwrap();
        assert!((4..=128).contains(&count) && (1..=1000).contains(&rounds));
        assert!(env::var_os("BF_TEST_UNDEPLOYED").is_none());
        let pricing = if args.len() == 6 { bf::Pricing::Chained } else { bf::Pricing::Public };
        let engine = bf::Engine::new().unwrap();
        let mut classes = Registry::new(&engine, pricing);
        let mut parent = initial_state(&args[1], &args[2], None);
        for (hash, i, minor) in [(0x1111u64, 1, 10), (0x2222, 2, 7)] {
            let h = ClassHash(Felt::from(hash));
            let text = fs::read_to_string(&args[i]).unwrap();
            let class = CompiledClassV1::try_from_json_string(
                &text, SierraVersion::new(1, minor, 0),
            ).unwrap();
            let digest = class.hash(&HashVersion::V2);
            parent.compiled_hashes.insert(h, digest);
            parent.class_hash_to_class.insert(h, RunnableCompiledClass::V1(class));
            classes.insert_verified(h, digest, [1, minor, 0], &serde_json::from_str(&text).unwrap()).unwrap();
        }
        let key = Felt::from(0x123456789abcdefu64);
        let slot = StorageKey::try_from(selector_from_name("public_key").0).unwrap();
        parent.storage_view.insert((SENDER.into(), slot), get_public_key(&key));
        let parent = Fixture(Arc::new(parent));
        let mut ctx = context(ChainId::Mainnet);
        ctx.bouncer_config = BouncerConfig::default();
        let payload: Vec<_> = (0..count)
            .map(|i| make_tx(i, &ChainId::Mainnet, Some(key))).collect();
        let txs: Vec<_> = payload.iter().map(|a| {
            let Account::Invoke(tx) = a else { unreachable!() };
            tx.tx.clone()
        }).collect();
        let old = BlockHashAndNumber { number: BlockNumber(9990), hash: BlockHash(Felt::ONE) };
        // Synthetic framing only. This fixture cannot publish an archive capture.
        let anchor = Anchor {
            block_number: 10000, block_hash: Felt::from(11u64), state_root: Felt::from(12u64),
            parent_hash: Felt::from(13u64), parent_state_root: Felt::from(14u64),
        };
        let mut session = bf::Session::new(&engine).unwrap();
        session.full_receipts(true);
        let mut runner = paired::Runner { classes, session, workers: 1 };
        for i in 0..=rounds {
            // Cross both order choices over four rounds. Both profiles reuse
            // the same immutable classes and reader, never a mutated parent.
            let rust_first = i % 2 == 1;
            let capture_first = i % 4 >= 2;
            let mut execution_sample = None;
            let mut capture_sample = None;
            for capture in [capture_first, !capture_first] {
                runner.session.capture_execution_reads(capture);
                if !capture {
                    let rust = || super::execute(
                        None, &Default::default(), &parent, &ctx, &old, &txs, false,
                    );
                    let mut c = || super::execute_typed(&mut runner, &parent, &ctx, &old, &payload);
                    let (result, (ns, out, (hashes, infos))) = if rust_first {
                        (rust(), c())
                    } else {
                        let first = c();
                        (rust(), first)
                    };
                    assert!(out.report.candidate.execution_reads.is_none());
                    super::check(count, anchor.block_number, &out, &hashes, &infos, &result);
                    for (n, info) in infos.iter().enumerate() {
                        assert_eq!(info.is_reverted(), n % 4 == 3);
                    }
                    let sample = serde_json::json!({
                        "transactions": count, "paid_reverts": out.report.reverts.len(),
                        "rust_first": rust_first, "c_ns": ns, "rust_ns": result.ns,
                    });
                    paired::compare(out.report, out.summary, result);
                    if i != 0 {
                        execution_sample = Some(sample);
                    }
                    continue;
                }
                let mut pair = measure(
                    &mut runner, None, &Default::default(), &parent, &ctx, &old,
                    &txs, &payload, anchor, rust_first, owned,
                );
                assert_eq!(pair.c_capture.reads(), pair.rust_capture.reads());
                for (n, info) in pair.c_infos.iter().enumerate() {
                    assert_eq!(info.is_reverted(), n % 4 == 3);
                }
                let sample = pair.sample([0; 4]);
                if i == 0 {
                    // Negative controls exercise fields the compact guard cannot see.
                    let validation = pair.c_infos[0].validate_call_info.as_mut().unwrap();
                    validation.storage_access_tracker.storage_read_values.push(Felt::ZERO);
                    assert_ne!(pair.c_infos[0], pair.rust.infos[0]);
                    let transfer = pair.c_infos[1].fee_transfer_call_info.as_mut().unwrap();
                    transfer.syscalls_usage.clear();
                    assert_ne!(pair.c_infos[1], pair.rust.infos[1]);
                }
                paired::compare(pair.c.report, pair.c.summary, pair.rust);
                if i != 0 {
                    capture_sample = Some(sample);
                }
            }
            if i != 0 {
                let row = serde_json::json!({
                    "capture_first": capture_first,
                    "execution_only": execution_sample.unwrap(),
                    "capture": capture_sample.unwrap(),
                });
                println!("{row}");
            }
        }
    }
}
