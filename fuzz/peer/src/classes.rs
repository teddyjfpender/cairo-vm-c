//! Run the compiled classes of tests/classes on the stock Rust VM.
//!
//! The hints are read by the compiler's own types, so nothing here depends on
//! the C VM. `cargo test` compares every run with tests/classes/expected.json,
//! which the tests of the C VM must reach too. With WRITE_EXPECTED=1 it writes
//! that file.
use super::*;
use cairo_lang_utils::bigint::BigUintAsHex;
use serde_json::{json, Value as Json};
use std::{fs, path::Path};

#[derive(serde::Deserialize)]
struct Class {
    bytecode: Vec<BigUintAsHex>,
    hints: Vec<(usize, Vec<cairo_lang_casm::hints::Hint>)>,
    entry_points_by_type: std::collections::HashMap<String, Vec<Entry>>,
}

#[derive(serde::Deserialize)]
struct Entry {
    selector: String,
    offset: usize,
    builtins: Vec<String>,
}

/// The selector of `count`. The other entry point is `pair`.
const COUNT: &str = "0x2306b6ab1b4c67429442feb1e6d238135a6cfcaa471a01b0e336f01b048e38";
const RET: u64 = 0x208b_7fff_7fff_7ffe;

/// The frame of a Starknet call: the builtins, gas, the pointer for system
/// calls, start and end of the arguments, and where to return to.
fn run(class: &Class, entry: &Entry, args: &[&str], gas: u64) -> Json {
    let builtins: Vec<i32> = entry.builtins.iter().map(|name| match name.as_str() {
        "range_check" => 2,
        "segment_arena" => 9,
        name => panic!("no contract here uses {name}"),
    }).collect();
    let n = builtins.len();
    let words: Vec<Felt252> =
        class.bytecode.iter().map(|word| Felt252::from(&word.value)).collect();
    let code: Vec<Felt> = words.iter().map(Felt252::to_le_digits).chain([[RET, 0, 0, 0]]).collect();
    let felt = |x: Felt252| Value { kind: 1, payload: Payload { felt: x.to_le_digits() } };
    let addr = |seg: usize, off: usize| Addr { seg: seg as i64, off: off as u64 };
    let ptr = |seg: usize, off: usize| Value { kind: 2, payload: Payload { ptr: addr(seg, off) } };
    // Segments: code, stack, builtins, system calls, arguments, prices, the
    // end of the run, infos of the arena.
    let (system, input, prices, end, infos) = (n + 2, n + 3, n + 4, n + 5, n + 6);
    let mut seeds = vec![Seed { at: addr(0, code.len()), value: ptr(prices, 0) }];
    let mut stack = vec![];
    for (i, kind) in builtins.iter().enumerate() {
        if *kind == 9 {
            for (j, value) in
                [ptr(infos, 0), felt(Felt252::ZERO), felt(Felt252::ZERO)].into_iter().enumerate()
            {
                seeds.push(Seed { at: addr(i + 2, j), value });
            }
        }
        stack.push(ptr(i + 2, if *kind == 9 { 3 } else { 0 }));
    }
    stack.extend([felt(gas.into()), ptr(system, 0), ptr(input, 0), ptr(input, args.len())]);
    stack.extend([ptr(end, 0), ptr(end, 0)]);
    let top = stack.len();
    seeds.extend(stack.into_iter().enumerate().map(|(i, value)| Seed { at: addr(1, i), value }));
    for (i, arg) in args.iter().enumerate() {
        let value = felt(Felt252::from_hex(arg).unwrap());
        seeds.push(Seed { at: addr(input, i), value });
    }
    let case = Case {
        code: code.as_ptr(), words: code.len(),
        hints: std::ptr::NonNull::dangling().as_ptr(), hint_count: 0,
        seeds: seeds.as_ptr(), seed_count: seeds.len(),
        builtins: builtins.as_ptr(), builtin_count: n,
        points: std::ptr::NonNull::dangling().as_ptr(), pairs: 0,
        segments: n + 7,
        start: Regs { pc: addr(0, entry.offset), ap: top as u64, fp: top as u64 },
        stop: addr(end, 0),
    };
    // SAFETY: the case points to the vectors above.
    let mut peer = unsafe { Peer::new(&case) };
    let mut steps = 0;
    let mut row = json!({ "selector": entry.selector, "args": args, "gas": gas });
    while peer.vm.get_pc() != peer.stop {
        let pc = peer.vm.get_pc();
        let mut good = true;
        for (_, group) in class.hints.iter().filter(|(at, _)| pc == (0, *at).into()) {
            for hint in group {
                let cairo_lang_casm::hints::Hint::Core(hint) = hint else {
                    panic!("no contract here uses {hint:?}")
                };
                good = good && hints::execute_core_hint_base(
                    &mut peer.vm, &mut peer.scopes, hint, true).is_ok();
            }
        }
        if !good || peer.vm.step_instruction().is_err() {
            row["steps"] = steps.into();
            row["rejected_at"] = pc.offset.into();
            return row;
        }
        steps += 1;
    }
    peer.vm.compute_segments_effective_sizes();
    // Returned: the builtins, gas, system calls, failed or not, start and end.
    let top = peer.vm.get_ap();
    let number = |back: usize| *peer.vm.get_integer((top - back).unwrap()).unwrap();
    let start = peer.vm.get_relocatable((top - 2_usize).unwrap()).unwrap();
    let stop = peer.vm.get_relocatable((top - 1_usize).unwrap()).unwrap();
    let result: Vec<String> = (0..(stop - start).unwrap())
        .map(|i| peer.vm.get_integer((start + i).unwrap()).unwrap().to_hex_string()).collect();
    let range_checks = peer.vm.get_segment_used_size(2).unwrap();
    row["steps"] = steps.into();
    row["failed"] = (number(3) != Felt252::ZERO).into();
    row["result"] = result.into();
    row["gas_left"] = number(5).to_u64().unwrap().into();
    row["range_checks"] = range_checks.into();
    row
}

#[test]
fn classes_of_every_compiler() {
    let folder = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../tests/classes");
    // P-1, P-2 and P-3 with small keys take all three paths of a comparison.
    let [p1, p2, p3] = [1_u32, 2, 3].map(|n| (-Felt252::from(n)).to_hex_string());
    let half = "0x400000000000008800000000000000000000000000000000000000000000000";
    let count: [&[&str]; 7] = [
        &["0x1", "0x2", "0x3"], &["0x5", "0x5", "0x5"], &["0x0", "0x1", &p1],
        &[&p3, "0x7", &p2], &[&p1, half, &p1],
        &["0x100000000000000000000000000000000", "0xffffffffffffffffffffffffffffffff", "0x0"],
        &["0x1", "0x2"],
    ];
    // A comparison of keys a < b cuts the field into the arcs a, b-a and P-1-b.
    // Here the longest is each of them once. The second row has the arcs
    // that the oldest compilers can take, see keys_v0.cairo.
    let [short, long] = [3_544_607_988_759_775_765_608_368_578_435_044_694_u128,
        5_316_911_983_139_663_648_412_552_867_652_567_041].map(|x| Felt252::from(5) * Felt252::from(x));
    let last = -Felt252::ONE;
    let large = Felt252::from(1_u128 << 100) * Felt252::from(1_u128 << 100);
    let [a1, b1, a2, b2, a3, b3] =
        [short, last - long, last - short - long, last - short, large, large + large]
            .map(|x| x.to_hex_string());
    let pair: [&[&str]; 5] =
        [&[&a1, &b1], &[&a2, &b2], &[&a3, &b3], &["0x3", "0x4"], &["0x7", "0x7"]];
    let mut files: Vec<_> = fs::read_dir(&folder).unwrap()
        .map(|file| file.unwrap().file_name().into_string().unwrap())
        .filter(|name| name.ends_with(".casm.json")).collect();
    files.sort();
    assert!(files.len() >= 8, "the classes are missing");
    let mut table = serde_json::Map::new();
    for name in files {
        let class: Class =
            serde_json::from_str(&fs::read_to_string(folder.join(&name)).unwrap()).unwrap();
        let entries = &class.entry_points_by_type["EXTERNAL"];
        let (counts, pairs) = entries.iter().partition::<Vec<_>, _>(|e| e.selector == COUNT);
        let ([one], [two]) = (&counts[..], &pairs[..]) else { panic!("{name}: two entry points") };
        let mut runs: Vec<_> = count.iter().map(|args| run(&class, one, args, 10_000_000)).collect();
        runs.push(run(&class, one, count[0], 100));
        runs.extend(pair.iter().map(|args| run(&class, two, args, 10_000_000)));
        table.insert(name, Json::Array(runs));
    }
    let path = folder.join("expected.json");
    let table = Json::Object(table);
    if std::env::var_os("WRITE_EXPECTED").is_some() {
        let rows: Vec<String> = table.as_object().unwrap().iter().map(|(name, runs)| {
            let runs: Vec<String> =
                runs.as_array().unwrap().iter().map(|run| format!("  {run}")).collect();
            format!("{}: [\n{}\n]", json!(name), runs.join(",\n"))
        }).collect();
        fs::write(&path, format!("{{\n{}\n}}\n", rows.join(",\n"))).unwrap();
    }
    let expected: Json = serde_json::from_str(&fs::read_to_string(&path).unwrap()).unwrap();
    assert_eq!(table, expected);
}
