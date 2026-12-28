//! Compile the live adapter with exactly the node's types, then consume
//! previously verified detached manifests through its own store.
pub mod capture;
pub mod node;
pub mod perseverance;
pub mod starknet;

#[test]
fn node_store_decodes_the_verified_window() {
    use generate_pie::ExecutionCaptureStore;
    use starknet_types_core::felt::Felt;
    use std::{collections::BTreeMap, fs, path::PathBuf};

    let dirs: Vec<PathBuf> =
        serde_json::from_str(&std::env::var("BF_NODE_CAPTURES").unwrap()).unwrap();
    assert!(!dirs.is_empty());
    let mut reference = None;
    for directory in dirs {
        assert!(directory.is_dir());
        let store = ExecutionCaptureStore::open(&directory).unwrap();
        let mut blocks = BTreeMap::new();
        let mut total = 0;
        for entry in fs::read_dir(&directory).unwrap() {
            let path = entry.unwrap().path();
            let Some(name) = path
                .file_name()
                .unwrap()
                .to_str()
                .unwrap()
                .strip_suffix(".capture")
            else {
                continue;
            };
            let (number, hash) = name.split_once('-').unwrap();
            let number = number.parse::<u64>().unwrap();
            let hash = Felt::from_hex(hash).unwrap();
            assert_eq!(name, format!("{number:020}-{hash:#066x}"));
            let record = store.load(number, hash).unwrap();
            assert_eq!(record.anchor().block_number, number);
            assert_eq!(record.anchor().block_hash, hash);
            let bytes = record.encode().unwrap();
            let body: serde_json::Value = serde_json::from_slice(&bytes[40..]).unwrap();
            total += body["transactions"].as_array().unwrap().len();
            assert!(blocks.insert(number, record).is_none());
        }
        assert_eq!(total, 374);
        assert!(blocks.keys().copied().eq(20_061_000..=20_061_099));
        for n in 20_061_001..=20_061_099 {
            let a = blocks[&n].anchor();
            let p = blocks[&(n - 1)].anchor();
            assert_eq!(
                (a.parent_hash, a.parent_state_root),
                (p.block_hash, p.state_root)
            );
        }
        if let Some(first) = &reference {
            assert_eq!(&blocks, first);
        } else {
            reference = Some(blocks);
        }
    }
}

extern crate self as oracle;
#[path = "state.rs"]
mod state;
pub use state::{leaves, DictStateReader};

#[allow(dead_code, unused_imports, unused_mut)]
#[path = "window_rust.rs"]
mod replay;

/// Execute on a large native thread stack, as in the window driver.
#[test]
fn captures_equal_native_pre_finalization_retention() {
    use generate_pie::{
        types::{CaptureAnchor, RetainedExecution},
        ExecutionCaptureStore,
    };
    use std::{fs::File, io::BufReader, path::PathBuf};

    std::thread::Builder::new()
        .stack_size(1 << 29)
        .spawn(|| {
            let dirs: Vec<PathBuf> =
                serde_json::from_str(&std::env::var("BF_NODE_CAPTURES").unwrap()).unwrap();
            let stores: Vec<_> = dirs
                .iter()
                .map(|dir| {
                    assert!(dir.is_dir());
                    ExecutionCaptureStore::open(dir).unwrap()
                })
                .collect();
            assert!(!stores.is_empty());
            let input = File::open(std::env::var_os("BF_NODE_REPLAY").unwrap()).unwrap();
            let mut included = 0;
            replay::replay_live(BufReader::new(input), |row, state, reads, txs| {
                let anchor: CaptureAnchor = serde_json::from_value(row.clone()).unwrap();
                let retain = |refused| {
                    RetainedExecution::retain_borrowed(
                        anchor.block_number,
                        state,
                        reads,
                        txs,
                        refused,
                    )
                };
                assert!(retain(1).is_err());
                let expected = retain(0).unwrap().bind(anchor).unwrap();
                for store in &stores {
                    assert_eq!(
                        store.load(anchor.block_number, anchor.block_hash).unwrap(),
                        expected
                    );
                }
                included += txs.len();
            });
            assert_eq!(included, 374);
        })
        .unwrap()
        .join()
        .unwrap();
}
