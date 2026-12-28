//! Offline adapter for oracle/window.py. Only authenticated parent data and
//! transaction inputs cross stdin. Expected results stay in the verifier.
use blockifier_c::{
    casm, legacy, Block, Class, Config, Engine, Felt, Gas, Key, Parent, Prices, Pricing, Resolved,
    Resources, Session, Transaction, Version,
};
use serde_json::{json, Value};
use std::{
    collections::HashMap,
    io::{self, BufRead},
    sync::Mutex,
    time::Instant,
};

struct Snapshot<'a> {
    state: HashMap<Key, Felt>,
    classes: &'a HashMap<Felt, (Class<'a>, Resources, Felt, bool)>,
    // Only while oracle/span.py looks for the keys of a new window.
    missing: Option<Mutex<Vec<Key>>>,
}

impl<'a> Parent<'a> for Snapshot<'a> {
    fn read(&self, key: Key) -> Option<Felt> {
        // A speculative path may ask for a leaf it will never reach
        // after a conflicting write. Only ordered misses abort replay.
        let found = self.state.get(&key).copied();
        if let (None, Some(missing)) = (found, &self.missing) {
            missing.lock().unwrap().push(key);
            return Some(Felt::default());
        }
        found
    }

    fn resolve(&self, hash: Felt) -> Option<Resolved<'a>> {
        let (class, cost, compiled_hash, sierra) = self.classes.get(&hash)?;
        Some(Resolved {
            class,
            hash: *cost,
            compiled_hash: *compiled_hash,
            sierra: *sierra,
            code_bytes: 0,   // No declarations in this profile.
            migration: None, // V2 membership checked before execution.
        })
    }
}

fn felt(v: &Value) -> Felt {
    v.as_str().unwrap().parse().unwrap()
}
fn num(v: &Value) -> u64 {
    u64::from_str_radix(v.as_str().unwrap().strip_prefix("0x").unwrap(), 16).unwrap()
}
fn words(v: &Value) -> Vec<Felt> {
    v.as_array().unwrap().iter().map(felt).collect()
}
fn strings(v: &[Felt]) -> Vec<String> {
    v.iter().map(ToString::to_string).collect()
}
fn key(v: &Value) -> Key {
    let a = felt(&v[1]);
    match v[0].as_str().unwrap() {
        "S" => Key::Storage(a, felt(&v[2])),
        "H" => Key::ClassHash(a),
        "N" => Key::Nonce(a),
        _ => panic!("unsupported key"),
    }
}

fn unkey(key: &Key) -> [String; 3] {
    let (tag, a, k) = match *key {
        Key::Storage(a, k) => ("S", a, k),
        Key::ClassHash(a) => ("H", a, Felt::default()),
        Key::Nonce(a) => ("N", a, Felt::default()),
        Key::CompiledHash(h) | Key::Declared(h) => ("C", h, Felt::default()),
    };
    [tag.into(), a.to_string(), k.to_string()]
}

fn block(v: &Value) -> Block {
    let prices = |unit: &str| Prices {
        l1: felt(&v["l1_gas_price"][unit]),
        l2: felt(&v["l2_gas_price"][unit]),
        data: felt(&v["l1_data_gas_price"][unit]),
    };
    assert_eq!(v["l1_da_mode"], "BLOB");
    Block {
        chain_id: "0x534e5f4d41494e".parse().unwrap(),
        strk: "0x4718f5a0fc34cc1af16a1cdee98ffb20c31f5cd61d6ab07201858f4287c938d"
            .parse()
            .unwrap(),
        eth: "0x49d36570d4e46f48e99674bd3fcc84644ddd6b96f7c741b1562b82f9e004dc7"
            .parse()
            .unwrap(),
        sequencer: felt(&v["sequencer_address"]),
        strk_prices: prices("price_in_fri"),
        eth_prices: prices("price_in_wei"),
        number: v["block_number"].as_u64().unwrap(),
        timestamp: v["timestamp"].as_u64().unwrap(),
        blob: 1,
        version: Version::new(v["starknet_version"].as_str().unwrap()).unwrap(),
    }
}

fn main() {
    let mut lines = io::stdin()
        .lock()
        .lines()
        .map(|line| serde_json::from_str::<Value>(&line.unwrap()).unwrap());
    let init = lines.next().unwrap();
    let engine = Engine::new().unwrap();
    let mut session = Session::new(&engine).unwrap();
    let mut state = HashMap::new();
    let mut classes = HashMap::new();
    let pricing = if init["chained"] == true {
        Pricing::Chained
    } else {
        Pricing::Public
    };
    let workers = init["workers"].as_u64().unwrap() as usize;
    let rounds = init["rounds"].as_u64().unwrap();
    for row in init["reads"].as_array().unwrap() {
        if let Some(old) = state.insert(key(row), felt(&row[3])) {
            assert_eq!(old, felt(&row[3]));
        }
    }
    let mut add_class = |row: &Value| {
        let hash = felt(&row[0]);
        let compiled = felt(&row[1]);
        // Only the explicit null version from the authenticated proxy replay
        // can describe a legacy image. A zero compiled hash is insufficient.
        let fields = row.as_array().expect("class fields");
        assert_ne!(hash, Felt::default());
        let (class, cost, _) = if fields.len() == 5 && row[4].is_null() {
            assert_eq!(compiled, Felt::default());
            assert_eq!(row[2], false);
            legacy::compile_with_costs(&engine, &row[3])
        } else {
            assert_ne!(compiled, Felt::default());
            if fields.len() != 4 {
                assert_eq!(fields.len(), 5);
                let version = [0, 1, 2].map(|i| row[4][i].as_u64().unwrap());
                assert_eq!(row[2], version >= [1, 7, 0]);
            }
            casm::compile_for(&engine, &row[3], pricing)
        }
        .unwrap_or_else(|e| panic!("class {hash} {e}"));
        assert!(classes
            .insert(hash, (class, cost, compiled, row[2].as_bool().unwrap()))
            .is_none());
        state.insert(Key::CompiledHash(hash), compiled);
        state.insert(Key::Declared(hash), 1.into());
    };
    for row in init["classes"].as_array().unwrap() {
        add_class(row);
    }
    if let Some(count) = init.get("streamed_classes") {
        assert!(init["classes"].as_array().unwrap().is_empty());
        for _ in 0..count.as_u64().unwrap() {
            add_class(&lines.next().expect("missing class"));
        }
    }
    let missing = (init["discover"] == true).then(Default::default);
    drop(init);
    let mut snapshot = Snapshot {
        state,
        classes: &classes,
        missing,
    };
    let config = Config::default();
    while let Some(row) = lines.next() {
        let b = block(&row);
        let old = Some(felt(&row["delayed"]));
        let txs = row["transactions"].as_array().unwrap();
        let spans: Vec<_> = txs
            .iter()
            .map(|t| (words(&t["signature"]), words(&t["calldata"])))
            .collect();
        let inputs: Vec<_> = txs
            .iter()
            .zip(&spans)
            .map(|(v, (signature, calldata))| {
                assert_eq!(v["type"], "INVOKE");
                assert_eq!(v["version"], "0x3");
                assert_eq!(v["nonce_data_availability_mode"], "L1");
                assert_eq!(v["fee_data_availability_mode"], "L1");
                assert_eq!(v["account_deployment_data"], json!([]));
                assert_eq!(v["paymaster_data"], json!([]));
                let r = &v["resource_bounds"];
                let amount = |k: &str| num(&r[k]["max_amount"]);
                let price = |k: &str| felt(&r[k]["max_price_per_unit"]);
                Transaction {
                    sender: felt(&v["sender_address"]),
                    nonce: felt(&v["nonce"]),
                    tip: num(&v["tip"]),
                    signature,
                    calldata,
                    bounds: Gas {
                        l1: amount("l1_gas"),
                        l2: amount("l2_gas"),
                        data: amount("l1_data_gas"),
                    },
                    prices: Prices {
                        l1: price("l1_gas"),
                        l2: price("l2_gas"),
                        data: price("l1_data_gas"),
                    },
                    ..Default::default()
                }
            })
            .collect();
        // Run with zeros for unknown values, ask for these, and repeat until none is new.
        while let Some(missing) = &snapshot.missing {
            let _ = session.run(&snapshot, &b, old, &config, &inputs, workers);
            let mut keys = std::mem::take(&mut *missing.lock().unwrap());
            if keys.is_empty() {
                break;
            }
            // A zero in place of a class hash leads to questions about a class 0.
            let class = |k: &Key| matches!(k, Key::CompiledHash(_) | Key::Declared(_));
            if !keys.iter().all(class) {
                keys.retain(|k| !class(k));
            }
            keys.sort_by_key(unkey);
            keys.dedup();
            let rows: Vec<_> = keys.iter().map(unkey).collect();
            println!("{}", json!({ "missing": rows }));
            for row in lines.next().unwrap()["reads"].as_array().unwrap() {
                snapshot.state.insert(key(row), felt(&row[3]));
            }
        }
        let mut times = Vec::new();
        let mut last = None;
        for _ in 0..rounds {
            let start = Instant::now();
            let output = session
                .run(&snapshot, &b, old, &config, &inputs, workers)
                .unwrap_or_else(|e| panic!("block {} {e:?}", b.number));
            times.push(start.elapsed().as_nanos() as u64);
            last = Some(output);
        }
        let report = last.unwrap();
        let (result, stats) = (report.candidate, report.stats);
        let mut reverts = report.reverts.into_iter();
        let receipts: Vec<_> = result.receipts.iter().enumerate().map(|(i,r)| {
            let events: Vec<_> = r.events.iter().map(|e|json!({"from_address": e.contract.to_string(),
                "keys":strings(&e.keys), "data":strings(&e.data)})).collect();
            assert!(r.messages.is_empty());
            let mut receipt = json!({"transaction_hash": r.hash.to_string(), "events":events, "messages_sent":[],
                "execution_status": if r.reverted {"REVERTED"} else {"SUCCEEDED"},
                "actual_fee":{"amount": r.fee.to_string(),"unit":"FRI"},
                "execution_resources":{"l1_gas":r.gas.l1,"l2_gas":r.gas.l2,"l1_data_gas":r.gas.data}});
            if r.reverted {
                let revert = reverts.next().unwrap();
                assert_eq!(revert.index, i);
                receipt["revert_reason"] = Value::String(revert.text
                    .unwrap_or_else(|| panic!("missing revert reason for {}", r.hash)));
            }
            receipt
        }).collect();
        assert!(reverts.next().is_none());
        let mut diff = Vec::new();
        for c in result.diff {
            let (tag, a, k) = match c.key {
                Key::Storage(a, k) => ("S", a, k),
                Key::Nonce(a) => ("N", a, Felt::default()),
                Key::ClassHash(a) => ("H", a, Felt::default()),
                _ => panic!("unexpected class update"),
            };
            assert_eq!(snapshot.state.insert(c.key, c.after), Some(c.before));
            diff.push(json!([
                tag,
                a.to_string(),
                k.to_string(),
                c.after.to_string()
            ]));
        }
        println!(
            "{}",
            json!({"number":b.number,"receipts":receipts,"diff":diff,
            "ns":times,"workers":stats.workers,"retries":stats.retries})
        );
    }
}
