//! The parts of a compiled class (CASM JSON). [`crate::Class::from_casm`] is all
//! that most programs need: [`hints`] is for those that use [`crate::raw`].
//!
//! The names and arguments of hints come from the library itself, so this file
//! knows no hint. One that the library does not run is an error that names it.
use crate::{class::text, raw::*, Builtin, ClassError, Entry, Kind};
use serde_json::{Map, Value};
use std::{error, fmt};

/// Why a class cannot load: the hint, its place in the code and the reason.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct HintError {
    pub name: String,
    pub pc: usize,
    pub reason: String,
}

impl fmt::Display for HintError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "hint {} at {}: {}", self.name, self.pc, self.reason)
    }
}

impl error::Error for HintError {}

impl From<HintError> for ClassError {
    fn from(error: HintError) -> ClassError {
        if error.name == NO_NAME {
            return ClassError::NotCasm(error.reason);
        }
        ClassError::Refused {
            what: "hint",
            pc: error.pc as u64,
            name: Some(error.name),
            reason: error.reason,
        }
    }
}

/// The name of something that is no hint.
const NO_NAME: &str = "(none)";

pub(crate) struct Casm {
    pub code: Vec<crate::Felt>,
    pub hints: Vec<CvmHint>,
    pub entries: Vec<Entry>,
}

/// Read a whole file. What the file says twice is not compared, and fields that no
/// VM needs are ignored.
pub(crate) fn read(json: &[u8]) -> Result<Casm, ClassError> {
    let wrong = |why: &str| ClassError::NotCasm(why.into());
    let file: Value =
        serde_json::from_slice(json).map_err(|e| ClassError::NotCasm(e.to_string()))?;
    let prime = file["prime"].as_str();
    if prime != Some("0x800000000000011000000000000000000000000000000000000000000000001") {
        return Err(wrong(match file.get("sierra_program") {
            Some(_) => "it is a Sierra class. Set `casm = true` in Scarb.toml and take the file `*.compiled_contract_class.json`",
            None => "`prime` is not Starknet's",
        }));
    }
    let word = |x: &Value| x.as_str()?.strip_prefix("0x").and(x.as_str())?.parse().ok();
    let code = file["bytecode"].as_array();
    let code = code.and_then(|words| words.iter().map(word).collect());
    let kinds = [
        ("EXTERNAL", Kind::External),
        ("CONSTRUCTOR", Kind::Constructor),
        ("L1_HANDLER", Kind::L1Handler),
    ];
    let mut entries = Vec::new();
    for (name, kind) in kinds {
        let list = file["entry_points_by_type"][name].as_array();
        let list = list.ok_or_else(|| wrong("`entry_points_by_type` lacks a kind"))?;
        for entry in list {
            let builtin = |x: &Value| Builtin::from_name(x.as_str()?);
            let builtins = entry["builtins"].as_array();
            let read = || {
                Some(Entry {
                    kind,
                    selector: word(&entry["selector"])?,
                    pc: entry["offset"].as_u64()?,
                    builtins: builtins?.iter().map(builtin).collect::<Option<_>>()?,
                })
            };
            entries.push(
                read().ok_or_else(|| wrong(&format!("an entry point is malformed: {entry}")))?,
            );
        }
    }
    Ok(Casm {
        code: code.ok_or_else(|| wrong("`bytecode` is no list of felts"))?,
        hints: hints(&file["hints"])?,
        entries,
    })
}

/// The field `hints` of a CASM file, for [`cvm_class_compile`], which also
/// checks that they are in order and inside the code.
pub fn hints(table: &Value) -> Result<Vec<CvmHint>, HintError> {
    let malformed = |pc| HintError {
        name: NO_NAME.into(),
        pc,
        reason: "the table of hints is no list of [pc, [hint, ...]]".into(),
    };
    let known: Vec<Row> = rows().collect();
    let mut out = Vec::new();
    for row in table.as_array().ok_or_else(|| malformed(0))? {
        let row = row.as_array().map_or(&[][..], Vec::as_slice);
        let pc = row.first().and_then(Value::as_u64);
        let ([_, Value::Array(group)], Some(pc)) = (row, pc) else {
            return Err(malformed(pc.unwrap_or(0) as usize));
        };
        for item in group {
            out.push(hint(&known, pc as usize, item)?);
        }
    }
    Ok(out)
}

fn hint(known: &[Row], pc: usize, item: &Value) -> Result<CvmHint, HintError> {
    // A hint without arguments is a plain string.
    let none = Value::Object(Map::new());
    let (name, args) = match item {
        Value::String(name) => (name.as_str(), &none),
        Value::Object(one) if one.len() == 1 => {
            let (name, args) = one.iter().next().unwrap();
            (name.as_str(), args)
        }
        _ => (NO_NAME, &Value::Null),
    };
    let fail = |reason: String| HintError {
        name: name.into(),
        pc,
        reason,
    };
    let args = args
        .as_object()
        .ok_or_else(|| fail("neither a name nor a name with arguments".into()))?;
    let mut expected = None;
    for row in known.iter().filter(|row| row.name == name) {
        if let Some(reason) = row.refused {
            return Err(fail(reason.into()));
        }
        let mut names = row.inputs.iter().chain(&row.outputs);
        if args.len() != names.clone().count() || !names.all(|key| args.contains_key(*key)) {
            expected = Some([&row.inputs[..], &row.outputs].concat().join(", "));
            continue;
        }
        let mut hint = CvmHint {
            pc,
            kind: row.kind,
            ..Default::default()
        };
        for (key, out) in row.inputs.iter().zip(&mut hint.args) {
            *out =
                operand(&args[*key]).ok_or_else(|| fail(format!("argument {key} is malformed")))?;
        }
        for (key, out) in row.outputs.iter().zip(&mut hint.out) {
            *out = cell(&args[*key]).ok_or_else(|| fail(format!("argument {key} is malformed")))?;
        }
        // SAFETY: a pointer to a whole hint. The answer is a constant or NULL.
        return match unsafe { text(cvm_hint_refused(&hint)) } {
            Some(reason) => Err(fail(reason.into())),
            None => Ok(hint),
        };
    }
    Err(fail(match expected {
        Some(names) if names.is_empty() => "it has no arguments".into(),
        Some(names) => format!("its arguments must be {names}"),
        None => {
            let unknown = CvmHint {
                kind: CVM_NO_HINT,
                ..Default::default()
            };
            // SAFETY: as above.
            unsafe { text(cvm_hint_refused(&unknown)) }.unwrap().into()
        }
    }))
}

struct Row {
    name: &'static str,
    inputs: Vec<&'static str>,
    outputs: Vec<&'static str>,
    kind: CvmHintKind,
    refused: Option<&'static str>,
}

fn rows() -> impl Iterator<Item = Row> {
    // SAFETY: the library gives a constant row, or NULL behind the last.
    (0..).map_while(|i| unsafe {
        let row = cvm_hint_info(i).as_ref()?;
        let words = |s| text(s).unwrap().split_whitespace().collect();
        Some(Row {
            name: text(row.name).unwrap(),
            inputs: words(row.inputs),
            outputs: words(row.outputs),
            kind: row.kind,
            refused: text(row.refused),
        })
    })
}

/// The one field of an object with one field.
fn only(x: &Value) -> Option<(&str, &Value)> {
    let fields = x.as_object().filter(|fields| fields.len() == 1)?;
    fields
        .iter()
        .next()
        .map(|(key, value)| (key.as_str(), value))
}

fn offset(x: &Value) -> Option<i32> {
    i16::try_from(x.as_i64()?).ok().map(i32::from)
}

fn cell(x: &Value) -> Option<CvmRef> {
    let fields = x.as_object().filter(|fields| fields.len() == 2)?;
    let fp = match fields.get("register")?.as_str()? {
        "AP" => 0,
        "FP" => 1,
        _ => return None,
    };
    Some(CvmRef {
        fp,
        offset: offset(fields.get("offset")?)?,
    })
}

fn operand(x: &Value) -> Option<CvmExpr> {
    let mut out = CvmExpr::default();
    let (kind, body) = only(x)?;
    match kind {
        "Immediate" => (out.kind, out.imm) = (CVM_IMM, felt(body)?),
        "Deref" => (out.kind, out.a) = (CVM_DEREF, cell(body)?),
        "DoubleDeref" => {
            let [a, b] = body.as_array()?.as_slice() else {
                return None;
            };
            (out.kind, out.a, out.b.offset) = (CVM_DOUBLE, cell(a)?, offset(b)?);
        }
        "BinOp" if body.as_object()?.len() == 3 => {
            out.a = cell(body.get("a")?)?;
            let (right, b) = only(body.get("b")?)?;
            out.kind = match (body.get("op")?.as_str()?, right) {
                ("Add", "Immediate") => CVM_ADD_IMM,
                ("Mul", "Immediate") => CVM_MUL_IMM,
                ("Add", "Deref") => CVM_ADD_REF,
                ("Mul", "Deref") => CVM_MUL_REF,
                _ => return None,
            };
            if right == "Deref" {
                out.b = cell(b)?;
            } else {
                out.imm = felt(b)?;
            }
        }
        _ => return None,
    }
    Some(out)
}

const PRIME: [u64; 4] = [1, 0, 0, 0x0800_0000_0000_0011];

fn below(a: &[u64; 4], b: &[u64; 4]) -> bool {
    a.iter().rev().lt(b.iter().rev())
}

fn minus(a: &[u64; 4], b: &[u64; 4]) -> [u64; 4] {
    let mut out = [0; 4];
    let mut borrow = false;
    for i in 0..4 {
        let (x, low) = a[i].overflowing_sub(b[i]);
        let (x, high) = x.overflowing_sub(borrow.into());
        (out[i], borrow) = (x, low | high);
    }
    out
}

/// A hexadecimal integer of any size and sign, modulo the prime.
fn felt(x: &Value) -> Option<Felt> {
    let text = x.as_str()?;
    let (negative, text) = text
        .strip_prefix('-')
        .map_or((false, text), |rest| (true, rest));
    let digits = text
        .strip_prefix("0x")
        .filter(|digits| !digits.is_empty())?;
    let mut n = [0_u64; 4];
    for digit in digits.chars() {
        // n < 2^252, so sixteen times n plus a digit fits.
        for i in (1..4).rev() {
            n[i] = n[i] << 4 | n[i - 1] >> 60;
        }
        n[0] = n[0] << 4 | u64::from(digit.to_digit(16)?);
        while !below(&n, &PRIME) {
            n = minus(&n, &PRIME);
        }
    }
    if negative && n != [0; 4] {
        n = minus(&PRIME, &n);
    }
    Some(Felt { limb: n })
}
