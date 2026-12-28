//! Load authenticated, decompressed Cairo 0 classes. Only exact known hint
//! strings are accepted. AP tracking and identifier resolution happen once,
//! before the C worker sees a class. No Python interpreter is involved.
use crate::{Class, Engine, Felt, Resources};
use cairo_vm_c::raw;
use serde_json::Value;
use std::{collections::HashMap, sync::OnceLock};

const PRIME: &str = "0x800000000000011000000000000000000000000000000000000000000000001";

fn kind(name: &str) -> Result<raw::CvmLegacyKind, String> {
    Ok(match name {
        "ALLOC" => raw::CVM_LEGACY_ALLOC,
        "SYSCALL" => raw::CVM_LEGACY_SYSCALL,
        "NOT_ZERO" => raw::CVM_LEGACY_NOT_ZERO,
        "NOT_EQUAL" => raw::CVM_LEGACY_NOT_EQUAL,
        "NN" => raw::CVM_LEGACY_NN,
        "IS_NN" => raw::CVM_LEGACY_IS_NN,
        "IS_NN_OUT" => raw::CVM_LEGACY_IS_NN_OUT,
        "IS_250" => raw::CVM_LEGACY_IS_250,
        "IS_SMALL" => raw::CVM_LEGACY_IS_SMALL,
        "SPLIT" => raw::CVM_LEGACY_SPLIT,
        "DIVREM" => raw::CVM_LEGACY_DIVREM,
        "SQRT" => raw::CVM_LEGACY_SQRT,
        "ARCS" => raw::CVM_LEGACY_ARCS,
        "ARC_FIRST" => raw::CVM_LEGACY_ARC_FIRST,
        "ARC_SECOND" => raw::CVM_LEGACY_ARC_SECOND,
        "ARC_LAST" => raw::CVM_LEGACY_ARC_LAST,
        "CARRY" => raw::CVM_LEGACY_CARRY,
        "ECDSA" => raw::CVM_LEGACY_ECDSA,
        "ENTER" => raw::CVM_LEGACY_ENTER,
        "EXIT" => raw::CVM_LEGACY_EXIT,
        "MEMCPY" => raw::CVM_LEGACY_MEMCPY,
        "CONTINUE" => raw::CVM_LEGACY_CONTINUE,
        "POINT" => raw::CVM_LEGACY_POINT,
        "ASSERT_LE" => raw::CVM_LEGACY_ASSERT_LE,
        "ASSERT_LE_08" => raw::CVM_LEGACY_ASSERT_LE_08,
        "ASSERT_LT" => raw::CVM_LEGACY_ASSERT_LT,
        "IS_LE" => raw::CVM_LEGACY_IS_LE,
        "POSITIVE" => raw::CVM_LEGACY_POSITIVE,
        "IS_ZERO" => raw::CVM_LEGACY_IS_ZERO,
        "SPLIT_INT" => raw::CVM_LEGACY_SPLIT_INT,
        "SPLIT_64" => raw::CVM_LEGACY_SPLIT_64,
        "SPLIT_128" => raw::CVM_LEGACY_SPLIT_128,
        "SPLIT_FELT" => raw::CVM_LEGACY_SPLIT_FELT,
        "BITS" => raw::CVM_LEGACY_BITS,
        "GE_10" => raw::CVM_LEGACY_GE_10,
        "GE_2" => raw::CVM_LEGACY_GE_2,
        "PARITY" => raw::CVM_LEGACY_PARITY,
        "POW_BIT" => raw::CVM_LEGACY_POW_BIT,
        "CARRY_LOW" => raw::CVM_LEGACY_CARRY_LOW,
        "CARRY_128" => raw::CVM_LEGACY_CARRY_128,
        "SUB_256" => raw::CVM_LEGACY_SUB_256,
        "SQRT_256" => raw::CVM_LEGACY_SQRT_256,
        "SQRT_256_FELT" => raw::CVM_LEGACY_SQRT_256_FELT,
        "NN_256" => raw::CVM_LEGACY_NN_256,
        "NN_384" => raw::CVM_LEGACY_NN_384,
        "DIV_256" => raw::CVM_LEGACY_DIV_256,
        "DIV_256_EXPANDED" => raw::CVM_LEGACY_DIV_256_EXPANDED,
        "DIV_384" => raw::CVM_LEGACY_DIV_384,
        "DIV_768" => raw::CVM_LEGACY_DIV_768,
        "BLAKE_LE" => raw::CVM_LEGACY_BLAKE_LE,
        "BLAKE_BE" => raw::CVM_LEGACY_BLAKE_BE,
        "BLAKE_SMALL" => raw::CVM_LEGACY_BLAKE_SMALL,
        "KECCAK_WRITE" => raw::CVM_LEGACY_KECCAK_WRITE,
        "SHA_WORD" => raw::CVM_LEGACY_SHA_WORD,
        "KECCAK_WORD" => raw::CVM_LEGACY_KECCAK_WORD,
        "KECCAK_PARTIAL" => raw::CVM_LEGACY_KECCAK_PARTIAL,
        "KECCAK_BYTES" => raw::CVM_LEGACY_KECCAK_BYTES,
        "KECCAK_OUTPUT" => raw::CVM_LEGACY_KECCAK_OUTPUT,
        "KECCAK_INPUT_3" => raw::CVM_LEGACY_KECCAK_INPUT_3,
        "KECCAK_INPUT_6" => raw::CVM_LEGACY_KECCAK_INPUT_6,
        "KECCAK_INPUT_9" => raw::CVM_LEGACY_KECCAK_INPUT_9,
        "KECCAK_INPUT_12" => raw::CVM_LEGACY_KECCAK_INPUT_12,
        "KECCAK_INPUT_15" => raw::CVM_LEGACY_KECCAK_INPUT_15,
        _ => return Err(format!("unknown hint {name}")),
    })
}

fn offset(s: &str) -> Result<i32, String> {
    let n = s
        .strip_prefix('(')
        .and_then(|x| x.strip_suffix(')'))
        .unwrap_or(s);
    n.parse().map_err(|_| "bad reference offset".into())
}

fn register(text: &str) -> Result<raw::CvmRef, String> {
    let (reg, extra) = text.split_once(" + ").unwrap_or((text, "0"));
    let fp = match reg {
        "ap" => 0,
        "fp" => 1,
        _ => return Err("expected ap or fp".into()),
    };
    Ok(raw::CvmRef {
        fp,
        offset: offset(extra)?,
    })
}

fn natural(v: &Value) -> Result<u64, String> {
    v.as_u64()
        .ok_or_else(|| "expected a nonnegative number".into())
}

fn reference(p: &Value, flow: &Value, name: &str) -> Result<raw::CvmExpr, String> {
    let mut ids = flow["reference_ids"]
        .as_object()
        .ok_or("missing references")?
        .iter()
        .filter(|(k, _)| k.rsplit('.').next() == Some(name));
    let (_, idx) = ids
        .next()
        .ok_or_else(|| format!("missing reference {name}"))?;
    if ids.next().is_some() {
        return Err(format!("ambiguous reference {name}"));
    }
    let src = &p["reference_manager"]["references"][natural(idx)? as usize];
    let (text, ty) = src["value"]
        .as_str()
        .and_then(|s| s.strip_prefix("[cast("))
        .and_then(|s| s.strip_suffix(")]"))
        .and_then(|s| s.split_once(", "))
        .ok_or("expected cast in Cairo 0 reference")?;
    if ty.is_empty()
        || !ty
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"_.*".contains(&b))
    {
        return Err("invalid Cairo 0 cast type".into());
    }
    let mut out = raw::CvmExpr::default();
    if let Some(nested) = text.strip_prefix('[') {
        let (base, extra) = nested.split_once(']').ok_or("bad indirect reference")?;
        out.kind = raw::CVM_DOUBLE;
        out.a = register(base)?;
        if !extra.is_empty() {
            out.b.offset = offset(extra.strip_prefix(" + ").ok_or("bad displacement")?)?;
        }
    } else {
        out.kind = raw::CVM_DEREF;
        out.a = register(text)?;
    }
    if out.a.fp == 0 {
        let start = &src["ap_tracking_data"];
        let end = &flow["ap_tracking"];
        if natural(&start["group"])? != natural(&end["group"])? {
            return Err("AP tracking group changed".into());
        }
        let corrected = i128::from(out.a.offset) + i128::from(natural(&start["offset"])?)
            - i128::from(natural(&end["offset"])?);
        out.a.offset = corrected.try_into().map_err(|_| "AP offset overflow")?;
    }
    Ok(out)
}

type Catalogue = HashMap<String, Vec<String>>;
type Constants = HashMap<String, HashMap<String, String>>;

fn hints(p: &Value) -> Result<Vec<raw::CvmLegacyHint>, String> {
    static HINTS: OnceLock<Catalogue> = OnceLock::new();
    static CONSTANTS: OnceLock<Constants> = OnceLock::new();
    let table = HINTS
        .get_or_init(|| serde_json::from_str(include_str!("../../legacy/hints.json")).unwrap());
    let constants = CONSTANTS
        .get_or_init(|| serde_json::from_str(include_str!("../../legacy/constants.json")).unwrap());
    let mut rows = Vec::new();
    for (key, group) in p["hints"].as_object().ok_or("expected hints")? {
        let pc = key.parse::<usize>().map_err(|_| "invalid hint pc")?;
        if pc.to_string() != *key {
            return Err("noncanonical hint pc".into());
        }
        for h in group.as_array().ok_or("expected hint list")? {
            let code = h["code"].as_str().ok_or("expected hint source")?;
            let desc = table
                .get(code)
                .ok_or_else(|| format!("unknown Cairo 0 hint at pc {pc}"))?;
            if let Some(required) = constants.get(&desc[0]) {
                for (name, expected) in required {
                    let n = &p["identifiers"][name]["value"];
                    if n.as_number().map(serde_json::Number::as_str) != Some(expected.as_str()) {
                        return Err(format!("unexpected Cairo 0 constant {name}"));
                    }
                }
            }
            let mut row = raw::CvmLegacyHint {
                pc,
                kind: kind(&desc[0])?,
                ..Default::default()
            };
            for (dst, name) in row.refs.iter_mut().zip(&desc[1..]) {
                *dst = reference(p, &h["flow_tracking_data"], name)
                    .map_err(|e| format!("hint pc {pc}, {name}: {e}"))?;
            }
            rows.push(row);
        }
    }
    // The map is keyed by strings. Sort numerically, preserving each group.
    rows.sort_by_key(|row| row.pc);
    Ok(rows)
}

fn felt(v: &Value) -> Result<Felt, String> {
    v.as_str()
        .ok_or("expected felt string")?
        .parse()
        .map_err(|_| "invalid felt".into())
}

fn entry_offset(v: &Value) -> Result<u64, String> {
    if let Some(s) = v.as_str().and_then(|s| s.strip_prefix("0x")) {
        return u64::from_str_radix(s, 16).map_err(|_| "bad offset".into());
    }
    natural(v)
}

/// Compile a Cairo 0 class, returning its class-hash resources and zero migration
/// resources. Use a decoded program object, including all class attributes,
/// and set `Resolved::sierra` to false. ABI 2 cannot track custom error messages.
/// ABI 3 marks affected reverts as missing text for the native host to handle.
pub fn compile_with_costs<'a>(
    engine: &'a Engine,
    class: &Value,
) -> Result<(Class<'a>, Resources, Resources), String> {
    let p = &class["program"];
    if p["prime"].as_str() != Some(PRIME) {
        return Err("missing decoded program or unexpected prime".into());
    }
    let words = p["data"]
        .as_array()
        .ok_or("missing program words")?
        .iter()
        .map(felt)
        .collect::<Result<Vec<_>, _>>()?;
    // Silently dropping these ranges can change the text of a revert.
    #[cfg(cvm_abi_3)]
    let mut messages = Vec::new();
    if !p["attributes"].is_null() {
        for attr in p["attributes"].as_array().ok_or("invalid attributes")? {
            if attr["name"].as_str().ok_or("invalid attribute name")? != "error_message" {
                continue;
            }
            #[cfg(not(cvm_abi_3))]
            return Err("Cairo 0 error messages require VM ABI 3".into());
            #[cfg(cvm_abi_3)]
            {
                let start = natural(&attr["start_pc"])? as usize;
                let end = natural(&attr["end_pc"])? as usize;
                if start >= end || end > words.len() {
                    return Err("invalid error message range".into());
                }
                messages.push(raw::CvmLegacyMessage { start, end });
            }
        }
    }
    let ops = hints(p)?;
    let list = p["builtins"].as_array().ok_or("missing builtins")?;
    let mut builtins = [raw::CVM_NONE; raw::CVM_ENTRY_BUILTINS];
    if list.len() > 6 {
        return Err("too many Cairo 0 builtins".into());
    }
    for (v, dst) in list.iter().zip(&mut builtins) {
        *dst = match v.as_str().ok_or("bad builtin")? {
            "pedersen" => raw::CVM_PEDERSEN,
            "range_check" => raw::CVM_RANGE128,
            "ecdsa" => raw::CVM_ECDSA,
            "bitwise" => raw::CVM_BITWISE,
            "ec_op" => raw::CVM_EC_OP,
            "poseidon" => raw::CVM_POSEIDON,
            _ => return Err("unknown Cairo 0 builtin".into()),
        };
    }
    let mut entries = Vec::new();
    for (name, values) in class["entry_points_by_type"]
        .as_object()
        .ok_or("missing entries")?
    {
        let kind = match name.as_str() {
            "EXTERNAL" => raw::CVM_EXTERNAL,
            "L1_HANDLER" => raw::CVM_L1_HANDLER,
            "CONSTRUCTOR" => raw::CVM_CONSTRUCTOR,
            _ => return Err("unknown entry type".into()),
        };
        for v in values.as_array().ok_or("missing entry list")? {
            entries.push(raw::CvmEntry {
                selector: raw::Felt {
                    limb: felt(&v["selector"])?.limbs(),
                },
                kind,
                pc: entry_offset(&v["offset"])?,
                count: list.len() as u64,
                builtins,
            });
        }
    }
    let image = engine
        .compile_legacy(
            &words,
            &ops,
            &entries,
            #[cfg(cvm_abi_3)]
            &messages,
        )
        .map_err(|e| e.to_string())?;
    // CompiledClassV0::estimate_casm_hash_computation_resources.
    let hashed = (2 * entries.len() + list.len() + words.len() + 1) as u64;
    let mut cost = Resources {
        steps: 8 * hashed,
        ..Resources::default()
    };
    cost.builtins[raw::CVM_PEDERSEN as usize] = hashed;
    Ok((image, cost, Resources::default()))
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn every_catalogue_entry_lowers_with_exact_arity_and_constants() {
        let engine = Engine::new().unwrap();
        let catalogue: Catalogue =
            serde_json::from_str(include_str!("../../legacy/hints.json")).unwrap();
        let constants: Constants =
            serde_json::from_str(include_str!("../../legacy/constants.json")).unwrap();
        for (code, desc) in catalogue {
            assert!((1..=5).contains(&desc.len()));
            let mut ids = json!({});
            let mut refs = Vec::new();
            for name in &desc[1..] {
                ids[name] = json!(refs.len());
                refs.push(json!({"value": format!("[cast(fp + {}, felt*)]", refs.len())}));
            }
            let mut identifiers = json!({});
            for (key, value) in constants.get(&desc[0]).into_iter().flatten() {
                identifiers[key] = json!({"value": serde_json::from_str::<Value>(value).unwrap()});
            }
            let mut class = json!({
                "program": {
                    "prime": PRIME, "data": ["0x208b7fff7fff7ffe"], "builtins": [],
                    "hints": {"0": [{"code": code, "flow_tracking_data": {"reference_ids": ids}}]},
                    "identifiers": identifiers, "reference_manager": {"references": refs}
                },
                "entry_points_by_type": {"EXTERNAL": [{"offset": 0, "selector": "0x1"}]}
            });
            compile_with_costs(&engine, &class).unwrap_or_else(|e| panic!("{desc:?}: {e}"));
            for (key, _) in constants.get(&desc[0]).into_iter().flatten() {
                let mut wrong = class.clone();
                wrong["program"]["identifiers"][key]["value"] = json!(1);
                assert!(compile_with_costs(&engine, &wrong).is_err(), "{key}");
                wrong["program"]["identifiers"][key] = Value::Null;
                assert!(compile_with_costs(&engine, &wrong).is_err(), "{key}");
            }
            if let Some(name) = desc.last().filter(|_| desc.len() > 1) {
                let mut ops = hints(&class["program"]).unwrap();
                ops[0].refs[desc.len() - 2] = raw::CvmExpr::default();
                let words = [felt(&class["program"]["data"][0]).unwrap()];
                assert!(
                    engine
                        .compile_legacy(
                            &words,
                            &ops,
                            &[],
                            #[cfg(cvm_abi_3)]
                            &[]
                        )
                        .is_err(),
                    "{desc:?}"
                );
                class["program"]["hints"]["0"][0]["flow_tracking_data"]["reference_ids"][name] =
                    Value::Null;
                assert!(compile_with_costs(&engine, &class).is_err());
            }
        }
    }

    #[test]
    fn malformed_message_ranges_are_refused() {
        let engine = Engine::new().unwrap();
        let mut class: Value =
            serde_json::from_str(include_str!("../../legacy/fixtures/account.json")).unwrap();
        for attributes in [
            json!({}),
            json!([{}]),
            json!([{"name": "error_message", "start_pc": 0}]),
            json!([{"name": "error_message", "start_pc": -1, "end_pc": 5}]),
            json!([{"name": "error_message", "start_pc": 4, "end_pc": 4}]),
            json!([{"name": "error_message", "start_pc": "0", "end_pc": 4}]),
            json!([{"name": "error_message", "start_pc": 5, "end_pc": 4}]),
            json!([{"name": "error_message", "start_pc": 0, "end_pc": 10000}]),
        ] {
            class["program"]["attributes"] = attributes;
            assert!(compile_with_costs(&engine, &class).is_err());
        }
    }

    #[test]
    fn real_classes_and_refusals() {
        let engine = Engine::new().unwrap();
        for data in [
            include_str!("../../legacy/fixtures/account.json"),
            include_str!("../../legacy/fixtures/test.json"),
            include_str!("../../legacy/fixtures/token.json"),
            include_str!("../../legacy/fixtures/security.json"),
        ] {
            let mut class: Value = serde_json::from_str(data).unwrap();
            let (image, hash, migration) = compile_with_costs(&engine, &class).unwrap();
            assert!(image.is_legacy());
            assert_eq!(hash.steps, 8 * hash.builtins[raw::CVM_PEDERSEN as usize]);
            assert_eq!(migration.steps, 0);
            class["program"]["hints"]["0"] = json!([{"code":"memory[ap] = segments.add()\npass"}]);
            assert!(compile_with_costs(&engine, &class).is_err());
        }
        let mut token: Value =
            serde_json::from_str(include_str!("../../legacy/fixtures/token.json")).unwrap();
        token["program"]["identifiers"]["starkware.cairo.common.uint256.SHIFT"]["value"] = json!(1);
        assert!(compile_with_costs(&engine, &token).is_err());
    }
}
