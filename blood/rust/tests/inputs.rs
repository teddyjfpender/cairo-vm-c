//! Synthetic golden projection shared with stack/modern/chain_tests.py.
use cairo_vm_blood::batch::{self, InputError, Registry};
use serde_json::{json, Value};

fn sample() -> Value {
    serde_json::from_str(include_str!("fixtures/batch.json")).unwrap()
}

#[test]
fn matches_standalone_encoder_and_reuses_classes() {
    let document = sample();
    let expected = include_bytes!("fixtures/batch.words");
    let registry = Registry::prepare(&document["classes"]).unwrap();
    let blocks = document["blocks"].as_array().unwrap();
    assert_eq!(batch::encode(&document).unwrap(), expected);
    assert_ne!(
        registry.encode(&document["parent"], &blocks[..1]).unwrap(),
        expected
    );
    assert_eq!(
        registry.encode(&document["parent"], blocks).unwrap(),
        expected
    );
}
#[test]
fn rejects_malformed_parent_and_tail() {
    let mut doc = sample();
    doc["blocks"][1]["transactions"][0]["nonce"] = json!("0x8");
    assert_eq!(batch::encode(&doc), Err(InputError("sender nonce")));
    let mut doc = sample();
    doc["blocks"][1]["parent_hash"] = json!("0x99");
    assert_eq!(batch::encode(&doc), Err(InputError("parent continuity")));
    let mut doc = sample();
    doc["blocks"][1]["transactions"][0]["version"] = json!("0x1");
    assert_eq!(
        batch::encode(&doc),
        Err(InputError("unsupported transaction profile"))
    );
    let mut doc = sample();
    let reads = doc["parent"]["reads"].as_array_mut().unwrap();
    reads.push(reads[0].clone());
    assert_eq!(batch::encode(&doc), Err(InputError("duplicate opening")));
    let mut doc = sample();
    doc["classes"]["0x42"]["class"]["hints"][0][1][0] = json!({"Unknown":{}});
    assert_eq!(batch::encode(&doc), Err(InputError("unsupported hint")));
}
