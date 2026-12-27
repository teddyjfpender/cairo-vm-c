//! Compile an authenticated Starknet CASM class into the typed C ABI.
//! Only structured hints are used. No source strings are evaluated.
use cairo_vm_c::{
    blockifier::{casm_resources, Resources},
    Builtin, Class, Engine, Entry, ExprKind, Expression, Felt, Hint, HintKind, Kind, Reference,
};
use serde_json::Value;
use starknet_types_core::felt::Felt as Field;

const PRIME_HEX: &str = "800000000000011000000000000000000000000000000000000000000000001";
const PRIME_DEC: &str =
    "3618502788666131213697322783095070105623107215331596699973092056135872020481";

fn hex(s: &str) -> Option<&str> {
    s.strip_prefix("0x").or_else(|| s.strip_prefix("0X"))
}

// Check magnitude before field conversion. Field constructors may reduce
// modulo p. Only hint immediates use signed, always hexadecimal notation.
fn felt(v: &Value, immediate: bool) -> Result<Felt, String> {
    let s = v.as_str().ok_or("expected a field element string")?;
    let negative = immediate && s.starts_with('-');
    let s = if negative { &s[1..] } else { s };
    let (digits, radix, bound) = match hex(s) {
        Some(d) => (d, 16, PRIME_HEX),
        None if immediate => (s, 16, PRIME_HEX),
        None => (s, 10, PRIME_DEC),
    };
    if digits.is_empty()
        || !digits
            .bytes()
            .all(|b| b.is_ascii_digit() || radix == 16 && b.is_ascii_hexdigit())
    {
        return Err("invalid field element digits".into());
    }
    let digits = digits.trim_start_matches('0');
    if (digits.len(), digits) >= (bound.len(), bound) || (negative && digits.is_empty()) {
        return Err("field element out of range".into());
    }
    if digits.is_empty() {
        return Ok(Felt::default());
    }
    if digits.len() <= 16 && !negative {
        return Ok(Felt::from(
            u64::from_str_radix(digits, radix).map_err(|_| "invalid field element")?,
        ));
    }
    let magnitude = if radix == 16 {
        Field::from_hex(digits)
    } else {
        Field::from_dec_str(digits)
    }
    .map_err(|_| "invalid field element")?;
    let x = if negative { -magnitude } else { magnitude };
    Ok(Felt(x.to_le_digits()))
}

fn pair(v: &Value) -> Result<(&Value, &Value), String> {
    match v.as_array().map(Vec::as_slice) {
        Some([a, b]) => Ok((a, b)),
        _ => Err("expected a pair".into()),
    }
}

fn variant(v: &Value) -> Result<(&str, &Value), String> {
    let mut pairs = v.as_object().ok_or("expected a variant")?.iter();
    match (pairs.next(), pairs.next()) {
        (Some((key, value)), None) => Ok((key, value)),
        _ => Err("expected exactly one variant".into()),
    }
}

fn fields(v: &Value, count: usize) -> Result<(), String> {
    if v.as_object().is_some_and(|obj| obj.len() == count) {
        Ok(())
    } else {
        Err(format!("expected {count} fields"))
    }
}

fn offset(v: &Value) -> Result<i32, String> {
    v.as_i64()
        .and_then(|n| i16::try_from(n).ok())
        .map(i32::from)
        .ok_or_else(|| "expected a signed 16-bit offset".into())
}

fn reference(v: &Value) -> Result<Reference, String> {
    fields(v, 2)?;
    let fp = match v["register"].as_str() {
        Some("AP") => 0,
        Some("FP") => 1,
        _ => return Err("expected AP or FP".into()),
    };
    Ok(Reference {
        fp,
        offset: offset(&v["offset"])?,
    })
}

fn expression(v: &Value) -> Result<Expression, String> {
    use ExprKind::*;
    let mut e = Expression::default();
    let (tag, arg) = variant(v)?;
    e.kind = match tag {
        "Immediate" => {
            e.imm = felt(arg, true)?;
            Imm
        }
        "Deref" => {
            e.a = reference(arg)?;
            Deref
        }
        "DoubleDeref" => {
            let (a, off) = pair(arg)?;
            e.a = reference(a)?;
            e.b.offset = offset(off)?;
            Double
        }
        "BinOp" => {
            fields(arg, 3)?;
            e.a = reference(&arg["a"])?;
            let (rhs, b) = variant(&arg["b"])?;
            let (imm, reg) = match arg["op"].as_str() {
                Some("Add") => (AddImm, AddRef),
                Some("Mul") => (MulImm, MulRef),
                _ => return Err("unknown binary operation".into()),
            };
            match rhs {
                "Immediate" => {
                    e.imm = felt(b, true)?;
                    imm
                }
                "Deref" => {
                    e.b = reference(b)?;
                    reg
                }
                _ => return Err("invalid binary operand".into()),
            }
        }
        _ => return Err(format!("unsupported expression {tag}")),
    };
    Ok(e)
}

type Layout = (HintKind, &'static [&'static str], &'static [&'static str]);

// Positional ABI from include/hints.h and tools/casm.py. Keep the operand
// order independent of the JSON object's key iteration order.
#[rustfmt::skip]
fn layout(name: &str) -> Result<Layout, String> {
    use HintKind::*;
    Ok(match name {
        "AllocSegment" => (Alloc, &[], &["dst"]),
        "TestLessThan" => (Lt, &["lhs", "rhs"], &["dst"]),
        "TestLessThanOrEqual" => (Le, &["lhs", "rhs"], &["dst"]),
        "LinearSplit" => (Split, &["value", "scalar", "max_x"], &["x", "y"]),
        "DivMod" => (DivMod, &["lhs", "rhs"], &["quotient", "remainder"]),
        "WideMul128" => (Wide, &["lhs", "rhs"], &["low", "high"]),
        "Uint256DivMod" => (Div256,
            &["dividend0", "dividend1", "divisor0", "divisor1"],
            &["quotient0", "quotient1", "remainder0", "remainder1"]),
        "Uint512DivModByUint256" => (Div512,
            &["dividend0", "dividend1", "dividend2", "dividend3", "divisor0", "divisor1"],
            &["quotient0", "quotient1", "quotient2", "quotient3", "remainder0", "remainder1"]),
        "SystemCall" => (Syscall, &["system"], &[]),
        "SquareRoot" => (Sqrt, &["value"], &["dst"]),
        "Uint256SquareRoot" => (Sqrt256,
            &["value_low", "value_high"],
            &["sqrt0", "sqrt1", "remainder_low", "remainder_high", "sqrt_mul_2_minus_remainder_ge_u128"]),
        "TestLessThanOrEqualAddress" => (LeAddress, &["lhs", "rhs"], &["dst"]),
        "FieldSqrt" => (FieldSqrt, &["val"], &["sqrt"]),
        "AssertLeFindSmallArcs" => (Arcs, &["range_check_ptr", "a", "b"], &[]),
        "AssertLeIsFirstArcExcluded" => (ArcFirst, &[], &["skip_exclude_a_flag"]),
        "AssertLeIsSecondArcExcluded" => (ArcSecond, &[], &["skip_exclude_b_minus_a"]),
        "AllocConstantSize" => (AllocConst, &["size"], &["dst"]),
        "AllocFelt252Dict" => (DictAlloc, &["segment_arena_ptr"], &[]),
        "Felt252DictEntryInit" => (DictInit, &["dict_ptr", "key"], &[]),
        "Felt252DictEntryUpdate" => (DictUpdate, &["dict_ptr", "value"], &[]),
        "GetSegmentArenaIndex" => (DictIndex, &["dict_end_ptr"], &["dict_index"]),
        "InitSquashData" => (DictSquash,
            &["dict_accesses", "ptr_diff", "n_accesses"],
            &["big_keys", "first_key"]),
        "GetCurrentAccessIndex" => (DictAccess, &["range_check_ptr"], &[]),
        "ShouldSkipSquashLoop" => (DictSkip, &[], &["should_skip_loop"]),
        "GetCurrentAccessDelta" => (DictDelta, &[], &["index_delta_minus1"]),
        "ShouldContinueSquashLoop" => (DictContinue, &[], &["should_continue"]),
        "GetNextDictKey" => (DictNext, &[], &["next_key"]),
        "U256InvModN" => (U256Inv,
            &["b0", "b1", "n0", "n1"],
            &["g0_or_no_inv", "g1_option", "s_or_r0", "s_or_r1", "t_or_k0", "t_or_k1"]),
        "EvalCircuit" => (Circuit,
            &["n_add_mods", "add_mod_builtin", "n_mul_mods", "mul_mod_builtin"],
            &[]),
        "RandomEcPoint" => (Point, &[], &["x", "y"]),
        _ => return Err(format!("unsupported CASM hint {name}")),
    })
}

fn hint(pc: usize, v: &Value) -> Result<Hint, String> {
    let (name, args) = variant(v)?;
    let (kind, inputs, outputs) = layout(name)?;
    fields(args, inputs.len() + outputs.len()).map_err(|e| format!("{name} {e}"))?;
    let mut h = Hint {
        pc,
        kind,
        args: [Expression::default(); 6],
        out: [Reference::default(); 6],
    };
    for (i, &key) in inputs.iter().enumerate() {
        h.args[i] = expression(&args[key]).map_err(|e| format!("{name}.{key} {e}"))?;
    }
    for (i, &key) in outputs.iter().enumerate() {
        h.out[i] = reference(&args[key]).map_err(|e| format!("{name}.{key} {e}"))?;
    }
    Ok(h)
}

fn builtin(v: &Value) -> Result<Builtin, String> {
    Ok(match v.as_str().ok_or("expected a builtin name")? {
        "range_check" => Builtin::Range128,
        "range_check96" => Builtin::Range96,
        "bitwise" => Builtin::Bitwise,
        "pedersen" => Builtin::Pedersen,
        "poseidon" => Builtin::Poseidon,
        "ec_op" => Builtin::EcOp,
        "keccak" => Builtin::Keccak,
        "segment_arena" => Builtin::Arena,
        "add_mod" => Builtin::AddMod,
        "mul_mod" => Builtin::MulMod,
        name => return Err(format!("unsupported builtin {name}")),
    })
}

fn entry(kind: Kind, v: &Value) -> Result<Entry, String> {
    let selector = felt(&v["selector"], false)?;
    let pc = v["offset"].as_u64().ok_or("invalid entry offset")?;
    let ports = v["builtins"].as_array().ok_or("expected builtins array")?;
    let builtins = ports.iter().map(builtin).collect::<Result<Vec<_>, _>>()?;
    Entry::new(kind, selector, pc, &builtins).map_err(|e| e.to_string())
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
        .map(|(i, v)| felt(v, false).map_err(|e| format!("bytecode[{i}] {e}")))
        .collect::<Result<Vec<_>, _>>()?;
    let segments = segments(raw, words.len())?;
    let mut hints = Vec::new();
    for group in raw["hints"].as_array().ok_or("expected hints array")? {
        let (pc, rows) = pair(group)?;
        let pc = index(pc)?;
        if pc >= words.len() {
            return Err(format!("hint pc {pc} outside bytecode"));
        }
        for row in rows.as_array().ok_or("expected an array of hints")? {
            hints.push(hint(pc, row).map_err(|e| format!("hint at pc {pc} {e}"))?);
        }
    }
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
    let (hash, migration) = casm_resources(&words, &entries, &segments)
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
    fn signed_immediates_and_canonical_code() {
        let max = Felt(Field::MAX.to_le_digits());
        assert_eq!(felt(&json!("-0x1"), true).unwrap(), max);
        assert_eq!(felt(&json!("10"), true).unwrap(), Felt::from(16));
        assert_eq!(felt(&json!("10"), false).unwrap(), Felt::from(10));
        assert_eq!(felt(&json!(Field::MAX.to_string()), false).unwrap(), max);
        assert!(felt(&json!("-0x1"), false).is_err());
        assert!(felt(&json!(PRIME_DEC), false).is_err());
        for text in [
            format!("0x{PRIME_HEX}"),
            format!("-0x{PRIME_HEX}"),
            "0x".into(),
            "0x1Z".into(),
        ] {
            assert!(felt(&json!(text), true).is_err());
        }
    }

    #[test]
    fn typed_operands_and_offsets() {
        let a = json!({"register":"FP", "offset":-32768});
        let b = json!({"register":"AP", "offset":32767});
        let h = hint(
            9,
            &json!({"DivMod":{
                "remainder": b, "quotient": a, "rhs": {"DoubleDeref":[b,-3]},
                "lhs":{"BinOp":{"a":a,"op":"Mul","b":{"Deref":b}}}
            }}),
        )
        .unwrap();
        assert!(matches!(h.kind, HintKind::DivMod));
        assert!(matches!(h.args[0].kind, ExprKind::MulRef));
        assert_eq!((h.args[0].a.fp, h.args[0].b.fp), (1, 0));
        assert!(matches!(h.args[1].kind, ExprKind::Double));
        assert_eq!(h.args[1].b.offset, -3);
        assert_eq!((h.out[0].offset, h.out[1].offset), (-32768, 32767));
        assert!(expression(&json!({"DoubleDeref":[a,32768]})).is_err());
        assert!(expression(&json!({"Immediate":"0x1","Deref":a})).is_err());
        assert!(hint(0, &json!({"AllocSegment":{"dst":b,"extra":a}})).is_err());
        assert!(hint(0, &json!({"Unknown":{}})).is_err());
    }

    #[test]
    fn class_costs_and_malformed_metadata() {
        let engine = Engine::new(false).unwrap();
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
