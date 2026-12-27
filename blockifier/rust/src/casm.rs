//! Compile an authenticated Starknet CASM class, with the costs of its hash.
//! cairo-vm-c itself knows the hints and reads them. Only what the costs and the
//! executor need besides is here.
use crate::{
    casm_resources_for, Builtin, Class, Engine, Entry, EntryKind as Kind, Felt, Pricing, Resources,
};
use cairo_vm_c::casm;
use serde_json::Value;

const PRIME_HEX: &str = "800000000000011000000000000000000000000000000000000000000000001";
const PRIME_DEC: &str =
    "3618502788666131213697322783095070105623107215331596699973092056135872020481";

fn hex(s: &str) -> Option<&str> {
    s.strip_prefix("0x").or_else(|| s.strip_prefix("0X"))
}

// Hexadecimal, or decimal as in older files. Never reduced modulo the prime.
fn felt(v: &Value) -> Result<Felt, String> {
    let s = v.as_str().ok_or("expected a field element string")?;
    let digits = hex(s).unwrap_or(s);
    if digits.is_empty() || !digits.bytes().all(|b| b.is_ascii_hexdigit()) {
        return Err("invalid field element digits".into());
    }
    s.parse().map_err(|_| "field element out of range".into())
}

fn builtin(v: &Value) -> Result<Builtin, String> {
    let name = v.as_str().ok_or("expected a builtin name")?;
    Builtin::from_name(name).ok_or_else(|| format!("unsupported builtin {name}"))
}

fn entry(kind: Kind, v: &Value) -> Result<Entry, String> {
    let selector = felt(&v["selector"])?;
    let pc = v["offset"].as_u64().ok_or("invalid entry offset")?;
    let ports = v["builtins"].as_array().ok_or("expected builtins array")?;
    let builtins = ports.iter().map(builtin).collect::<Result<Vec<_>, _>>()?;
    Ok(Entry {
        kind,
        selector,
        pc,
        builtins,
    })
}

fn index(v: &Value) -> Result<usize, String> {
    v.as_u64()
        .and_then(|x| usize::try_from(x).ok())
        .ok_or_else(|| "expected an unsigned index".into())
}

fn segments(raw: &Value, words: usize) -> Result<Vec<usize>, String> {
    match raw.get("bytecode_segment_lengths") {
        None => Ok(Vec::new()),
        Some(n) if n.is_number() && index(n)? == words => Ok(Vec::new()),
        Some(Value::Array(ns)) if !ns.is_empty() => ns.iter().map(index).collect(),
        _ => Err("invalid or nested bytecode segment lengths".into()),
    }
}

/// Returns the compiled class, current class-hash resources and migration
/// resources. All three describe the exact same bytecode and entries.
pub fn compile_with_costs<'a>(
    engine: &'a Engine,
    raw: &Value,
) -> Result<(Class<'a>, Resources, Resources), String> {
    compile_for(engine, raw, Pricing::Public)
}

/// Returns the compiled class, current class-hash resources and migration
/// resources. All three describe the exact same bytecode and entries.
pub fn compile_for<'a>(
    engine: &'a Engine,
    raw: &Value,
    pricing: Pricing,
) -> Result<(Class<'a>, Resources, Resources), String> {
    if let Some(p) = raw.get("prime") {
        let s = p.as_str().ok_or("invalid prime")?;
        if hex(s) != Some(PRIME_HEX) && s != PRIME_DEC {
            return Err("unexpected CASM field prime".into());
        }
    }
    let code = raw["bytecode"]
        .as_array()
        .ok_or("expected bytecode array")?;
    let words = code
        .iter()
        .enumerate()
        .map(|(i, v)| felt(v).map_err(|e| format!("bytecode[{i}] {e}")))
        .collect::<Result<Vec<_>, _>>()?;
    let segments = segments(raw, words.len())?;
    let hints = casm::hints(&raw["hints"]).map_err(|e| e.to_string())?;
    let mut entries = Vec::new();
    for (name, rows) in raw["entry_points_by_type"]
        .as_object()
        .ok_or("expected entry_points_by_type")?
    {
        let kind = match name.as_str() {
            "CONSTRUCTOR" => Kind::Constructor,
            "EXTERNAL" => Kind::External,
            "L1_HANDLER" => Kind::L1Handler,
            _ => return Err(format!("unsupported entry type {name}")),
        };
        for (i, row) in rows
            .as_array()
            .ok_or("expected entry array")?
            .iter()
            .enumerate()
        {
            entries.push(entry(kind, row).map_err(|e| format!("{name}[{i}] {e}"))?);
        }
    }
    let (hash, migration) = casm_resources_for(pricing, &words, &entries, &segments)
        .ok_or("invalid CASM class or segment lengths")?;
    let class = engine
        .compile(&words, &hints, &entries)
        .map_err(|e| e.to_string())?;
    Ok((class, hash, migration))
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn canonical_code() {
        let max = Felt::from_limbs([0, 0, 0, 0x0800_0000_0000_0011]).unwrap();
        let text = "0x800000000000011000000000000000000000000000000000000000000000000";
        assert_eq!(felt(&json!(text)).unwrap(), max);
        let decimal = format!("{}0", &PRIME_DEC[..PRIME_DEC.len() - 1]);
        assert_eq!(felt(&json!(decimal)).unwrap(), max);
        assert_eq!(felt(&json!("10")).unwrap(), Felt::from(10));
        assert_eq!(felt(&json!("0x10")).unwrap(), Felt::from(16));
        for text in [
            PRIME_DEC,
            &format!("0x{PRIME_HEX}"),
            "-0x1",
            "0x",
            "0x1Z",
            "1f",
            "",
        ] {
            assert!(felt(&json!(text)).is_err(), "{text}");
        }
    }

    #[test]
    fn class_costs_and_malformed_metadata() {
        let engine = Engine::new().unwrap();
        let mut raw = json!({
            "bytecode": ["0x208b7fff7fff7ffe"],
            "entry_points_by_type": {"EXTERNAL":[{"offset":0,"selector":"0x1","builtins":[]}]},
            "hints": []
        });
        let (_, leaf, _) = compile_with_costs(&engine, &raw).unwrap();
        raw["bytecode_segment_lengths"] = json!(1);
        assert_eq!(
            compile_with_costs(&engine, &raw).unwrap().1.steps,
            leaf.steps
        );
        raw["bytecode_segment_lengths"] = json!([1]);
        assert!(compile_with_costs(&engine, &raw).unwrap().1.steps > leaf.steps);
        for v in [json!([2]), json!([[1]]), json!(0), json!(null), json!([])] {
            raw["bytecode_segment_lengths"] = v;
            assert!(compile_with_costs(&engine, &raw).is_err());
        }
        raw["bytecode_segment_lengths"] = json!(1);
        raw["entry_points_by_type"]["EXTERNAL"][0]["builtins"] = json!(["unknown"]);
        assert!(compile_with_costs(&engine, &raw).is_err());
    }
}
