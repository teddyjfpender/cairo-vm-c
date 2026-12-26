//! Execute real Stone instructions via the public Rust VM API, without hints or tracing.
//! Setup, input loading, state comparison and terminal output are outside the clock.
use cairo_vm::types::relocatable::{MaybeRelocatable, Relocatable};
use cairo_vm::vm::vm_core::VirtualMachine;
use cairo_vm::Felt252;
use std::env;
use std::io::{self, BufWriter, Write};
use std::time::Instant;

fn fixture(name: &str) -> VirtualMachine {
    let (instruction, immediate): (u64, bool) = match name {
        "fib" => (0x4830_7ffe_7fff_8000, false), // [ap] = [ap-1] + [ap-2], ap++
        "mul" => (0x4850_7ffe_7fff_8000, false), // [ap] = [ap-1] * [ap-2], ap++
        "sum" => (0x4824_8001_7fff_8000, true),  // [ap] = [ap-1] + 1, ap++
        _ => panic!("unknown fixture {name}"),
    };
    let mut vm = VirtualMachine::default();
    vm.add_memory_segment();
    vm.add_memory_segment();
    let mut offset = 0;
    for _ in 0..64 {
        vm.insert_value((0, offset).into(), Felt252::from(instruction)).unwrap();
        offset += 1;
        if immediate {
            vm.insert_value((0, offset).into(), Felt252::ONE).unwrap();
            offset += 1;
        }
    }
    // jmp rel -offset
    vm.insert_value((0, offset).into(), Felt252::from(0x0107_8001_7fff_7fffu64)).unwrap();
    vm.insert_value((0, offset + 1).into(), -Felt252::from(offset as u64)).unwrap();
    vm.insert_value((1, 0).into(), Felt252::from(2u64)).unwrap();
    vm.insert_value((1, 1).into(), Felt252::from(3u64)).unwrap();
    vm.set_ap(2);
    vm.set_fp(2);
    vm
}

fn recurrence(steps: usize) -> VirtualMachine {
    assert!(steps >= 4 && (steps - 4) % 8 == 0);
    let mut vm = VirtualMachine::default();
    vm.add_memory_segment();
    vm.add_memory_segment();
    let words = include_str!("../../real.words");
    assert_eq!(words.lines().count(), 14);
    for (offset, word) in words.lines().enumerate() {
        vm.insert_value((0, offset).into(), Felt252::from_hex(word).unwrap()).unwrap();
    }
    for (i, value) in [(steps - 4) / 8, 2, 3].into_iter().enumerate() {
        vm.insert_value((1, i).into(), Felt252::from(value as u64)).unwrap();
    }
    vm.insert_value((1, 3).into(), Relocatable::from((1, 0))).unwrap();
    vm.insert_value((1, 4).into(), Relocatable::from((0, 14))).unwrap();
    vm.set_ap(5);
    vm.set_fp(5);
    vm
}

fn cell(vm: &VirtualMachine, offset: usize) -> [u64; 4] {
    let address = Relocatable::from((1, offset));
    match vm.get_maybe(&address).unwrap() {
        MaybeRelocatable::Int(felt) => {
            let bytes = felt.to_bytes_le();
            std::array::from_fn(|i| u64::from_le_bytes(bytes[i*8..i*8+8].try_into().unwrap()))
        }
        MaybeRelocatable::RelocatableValue(p) => {
            [p.segment_index as u64, p.offset as u64, 0, u64::MAX]
        }
    }
}

fn main() -> io::Result<()> {
    let args: Vec<_> = env::args().collect();
    assert_eq!(args.len(), 3, "expected WORKLOAD N");
    let steps = args[2].parse::<usize>().expect("positive integer step count");
    assert!((1..=10_000_000).contains(&steps));
    let mut vm = match args[1].as_str() {
        "recur" => recurrence(steps),
        name => fixture(name),
    };
    let start = Instant::now();
    for _ in 0..steps {
        vm.step_instruction().expect("invalid fixture step");
    }
    let elapsed = start.elapsed().as_nanos();

    // Stable wrapping checksum over the canonical little-endian execution segment.
    // A separate mode emits every cell, avoiding reliance on the checksum for parity.
    let pc = vm.get_pc();
    let ap = vm.get_ap().offset;
    let mut digest = 14_695_981_039_346_656_037u64;
    for offset in 0..ap {
        for limb in cell(&vm, offset) {
            digest ^= limb;
            digest = digest.wrapping_mul(1_099_511_628_211);
        }
    }
    let mut out = BufWriter::new(io::stdout().lock());
    writeln!(
        out,
        "{} {} {} {} {} {} {}",
        elapsed,
        vm.get_current_step(),
        pc.segment_index,
        pc.offset,
        ap,
        vm.get_fp().offset,
        digest
    )?;
    if env::var_os("CVM_BENCH_DUMP").is_some() {
        for offset in 0..ap {
            let [a,b,c,d] = cell(&vm, offset);
            writeln!(out, "0x{d:016x}{c:016x}{b:016x}{a:016x}")?;
        }
    }
    out.flush()
}
