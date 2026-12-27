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
