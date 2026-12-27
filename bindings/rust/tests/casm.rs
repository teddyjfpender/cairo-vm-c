//! The files of tests/classes, as the compilers wrote them, load and run.
//! tests/casm.json has each form of an operand, and files that no compiler
//! writes. The Python loader has to read them in the same way.
mod common;
use cairo_vm_c::{casm, raw::*};
use serde_json::{json, Value};
use std::{ffi::CStr, fs, path::Path, ptr};

fn read(name: &str) -> Value {
    let path = Path::new("../../tests").join(name);
    serde_json::from_str(&fs::read_to_string(path).unwrap()).unwrap()
}

fn felt(x: &Value) -> Felt {
    let digits = x.as_str().unwrap().strip_prefix("0x").unwrap();
    let mut out = Felt::default();
    for (i, digit) in digits.chars().rev().enumerate() {
        out.limb[i / 16] |= u64::from(digit.to_digit(16).unwrap()) << (4 * (i % 16));
    }
    out
}

fn entries(contract: &Value) -> Vec<CvmEntry> {
    let external = contract["entry_points_by_type"]["EXTERNAL"]
        .as_array()
        .unwrap();
    let entry = |x: &Value| {
        assert_eq!(x["builtins"], json!(["range_check", "segment_arena"]));
        let mut out = CvmEntry {
            kind: CVM_EXTERNAL,
            selector: felt(&x["selector"]),
            pc: x["offset"].as_u64().unwrap() as _,
            count: 2,
            builtins: [CVM_NONE; CVM_ENTRY_BUILTINS],
        };
        out.builtins[..2].copy_from_slice(&[CVM_RANGE128, CVM_ARENA]);
        out
    };
    external.iter().map(entry).collect()
}

fn compile(
    engine: *const CvmEngine,
    code: &[Felt],
    hints: &[CvmHint],
    entries: &[CvmEntry],
) -> (CvmError, *mut CvmClass, CvmClassError) {
    let (mut class, mut wrong) = (ptr::null_mut(), CvmClassError::default());
    // SAFETY: vectors with their lengths, and room for both answers.
    let made = unsafe {
        cvm_class_compile(
            engine,
            code.as_ptr(),
            code.len(),
            hints.as_ptr(),
            hints.len(),
            entries.as_ptr(),
            entries.len(),
            &mut class,
            &mut wrong,
        )
    };
    (made, class, wrong)
}

#[test]
fn classes_of_every_compiler_run() {
    // The compilers count on an entry charge of 10,000 gas before the first step.
    let prices = common::prices();
    let rules = common::rules(&prices);
    let host = CvmCallbacks::default();
    let (mut engine, mut worker) = (ptr::null_mut(), ptr::null_mut());
    // SAFETY: room for both results, and the version of this header.
    unsafe {
        assert_eq!(cvm_engine_create(CVM_ABI_VERSION, 0, &mut engine), CVM_OK);
        assert_eq!(cvm_worker_create(engine, ptr::null(), &mut worker), CVM_OK);
    }
    let expected = read("classes/expected.json");
    let mut strings = 0;
    for (name, rows) in expected.as_object().unwrap() {
        let contract = read(&format!("classes/{name}"));
        let code: Vec<Felt> = contract["bytecode"]
            .as_array()
            .unwrap()
            .iter()
            .map(felt)
            .collect();
        let hints = casm::hints(&contract["hints"]).unwrap();
        strings += contract["hints"].to_string().matches("[\"").count();
        let entries = entries(&contract);
        let (made, class, _) = compile(engine, &code, &hints, &entries);
        assert_eq!(made, CVM_OK, "{name}");
        for row in rows.as_array().unwrap() {
            let args: Vec<Felt> = row["args"].as_array().unwrap().iter().map(felt).collect();
            let gas = row["gas"].as_u64().unwrap();
            let request = CvmRequest {
                rules: &rules,
                host: &host,
                code: CvmCode {
                    image: class,
                    metering: CVM_BY_GAS,
                    shown: 0,
                },
                class_hash: Felt::default(),
                mode: CVM_EXECUTE,
                kind: CVM_EXTERNAL,
                selector: felt(&row["selector"]),
                caller: Felt::default(),
                contract: Felt { limb: [1, 0, 0, 0] },
                args: args.as_ptr(),
                count: args.len(),
                gas: gas + rules.entry,
                steps: 0,
                block: ptr::null(),
                tx: ptr::null(),
                flags: 0,
                seed: [0; 32],
            };
            let mut receipt = CvmReceipt::default();
            // SAFETY: everything the request points to is alive, and what the
            // receipt points to is read before the next call.
            let (status, result, steps) = unsafe {
                let status = cvm_worker_call(worker, &request, &mut receipt);
                let result = (0..receipt.result_count).map(|i| (*receipt.result.add(i)).limb);
                (
                    status,
                    result.collect::<Vec<_>>(),
                    (*cvm_call_at(worker, 0)).own.steps,
                )
            };
            if row.get("rejected_at").is_some() {
                assert_eq!(status, CVM_ENDED, "{name} {row}");
                assert_eq!(receipt.failure.reason, CVM_WHY_VM, "{name} {row}");
                continue;
            }
            let failed = row["failed"].as_bool().unwrap();
            assert_eq!(
                status,
                if failed { CVM_PANICKED } else { CVM_RETURNED },
                "{name} {row}"
            );
            let want = row["result"]
                .as_array()
                .unwrap()
                .iter()
                .map(|x| felt(x).limb);
            assert_eq!(result, want.collect::<Vec<_>>(), "{name} {row}");
            assert_eq!(Some(steps), row["steps"].as_u64(), "{name} {row}");
            let left = row["gas_left"].as_u64().unwrap();
            assert_eq!(receipt.gas_used, gas + rules.entry - left, "{name} {row}");
        }
        // SAFETY: no call runs.
        unsafe { cvm_class_destroy(class) };
    }
    assert_eq!(
        strings, 6,
        "two compilers wrote three hints without arguments"
    );
    // SAFETY: made above, and used no more.
    unsafe {
        cvm_worker_destroy(worker);
        cvm_engine_destroy(engine);
    }
}

#[test]
fn a_refused_hint_has_its_name_place_and_reason() {
    // Every refused line of the table, however many there are.
    let mut refused = 0;
    // SAFETY: constant rows and texts of the library, and NULL behind the last.
    for row in (0..).map_while(|i| unsafe { cvm_hint_info(i).as_ref() }) {
        if row.refused.is_null() {
            continue;
        }
        let [name, reason] =
            [row.name, row.refused].map(|s| unsafe { CStr::from_ptr(s) }.to_str().unwrap());
        let error = casm::hints(&json!([[0, []], [7, [{ name: { "x": 1 } }]]]))
            .err()
            .unwrap();
        assert_eq!((&*error.name, error.pc), (name, 7));
        if name != "Uint256DivMod" {
            assert_eq!(error.to_string(), format!("hint {name} at 7: {reason}"));
        }
        refused += 1;
    }
    assert_ne!(refused, 0);
}

/// Rows of tests/casm.json that pair a value with the start of an error.
fn refused<'a>(file: &'a Value, key: &str) -> impl Iterator<Item = (&'a Value, &'a str)> {
    let rows = file[key].as_array().unwrap();
    assert!(!rows.is_empty());
    rows.iter().map(|row| (&row[0], row[1].as_str().unwrap()))
}

fn refuses(table: &Value, text: &str) {
    match casm::hints(table) {
        Ok(_) => panic!("{table} loads"),
        Err(error) => assert!(error.to_string().starts_with(text), "{table}: {error}"),
    }
}

#[test]
fn a_file_that_no_compiler_writes_is_refused() {
    let file = read("casm.json");
    for operand in file["malformed"].as_array().unwrap() {
        let hint = json!({ "TestLessThan": { "lhs": operand, "rhs": { "Immediate": "0x1" },
            "dst": { "register": "AP", "offset": 0 } } });
        refuses(
            &json!([[3, [hint]]]),
            "hint TestLessThan at 3: argument lhs is malformed",
        );
    }
    for (hint, text) in refused(&file, "hints") {
        refuses(&json!([[3, [hint]]]), text);
    }
    for (table, text) in refused(&file, "tables") {
        refuses(table, text);
    }
    // These need the code, so the library finds them.
    let mut engine = ptr::null_mut();
    // SAFETY: room for the result, and the version of this header.
    unsafe {
        assert_eq!(cvm_engine_create(CVM_ABI_VERSION, 0, &mut engine), CVM_OK);
    }
    let entry = CvmEntry {
        selector: Felt { limb: [1, 0, 0, 0] },
        kind: CVM_EXTERNAL,
        pc: 0,
        count: 0,
        builtins: [CVM_NONE; CVM_ENTRY_BUILTINS],
    };
    for (table, text) in refused(&file, "two_words") {
        let hints = casm::hints(table).unwrap();
        let (made, class, wrong) = compile(engine, &[Felt::default(); 2], &hints, &[entry]);
        assert_eq!((made, class), (CVM_HINT, ptr::null_mut()), "{table}");
        // SAFETY: constant texts of the library.
        let [name, reason] =
            [wrong.name, wrong.reason].map(|s| unsafe { CStr::from_ptr(s) }.to_str().unwrap());
        assert_eq!(format!("hint {name} at {}: {reason}", wrong.pc), text);
    }
    // SAFETY: made above, and used no more.
    unsafe { cvm_engine_destroy(engine) };
}

#[test]
fn every_form_of_an_operand_is_read() {
    for row in read("casm.json")["operands"].as_array().unwrap() {
        let hint = json!({ "AssertLtAssertValidInput":
            { "a": { "Immediate": "0x0" }, "b": row["operand"] } });
        let x = casm::hints(&json!([[0, [hint]]])).unwrap()[0].args[1];
        let read = &row["read"];
        for (i, n) in [x.kind, x.a.fp, x.a.offset, x.b.fp, x.b.offset]
            .into_iter()
            .enumerate()
        {
            assert_eq!(read[i], n, "{row}");
        }
        assert_eq!(x.imm.limb, felt(&read[5]).limb, "{row}");
    }
}

#[test]
fn immediates_are_reduced_modulo_the_prime() {
    let prime = "800000000000011000000000000000000000000000000000000000000000001";
    for (text, limb) in [
        ("0x0".to_string(), [0; 4]),
        (format!("0x{prime}"), [0; 4]),
        (format!("-0x{prime}"), [0; 4]),
        // Sixteen times the prime plus five.
        (format!("0x{prime}5"), [5, 0, 0, 0]),
        ("-0x1".to_string(), [0, 0, 0, 0x0800_0000_0000_0011]),
    ] {
        let ap = json!({ "register": "AP", "offset": 0 });
        let hint = json!({ "AllocConstantSize": { "size": { "Immediate": text }, "dst": ap } });
        let hints = casm::hints(&json!([[0, [hint]]])).unwrap();
        assert_eq!(hints[0].args[0].imm.limb, limb, "{text}");
    }
}
