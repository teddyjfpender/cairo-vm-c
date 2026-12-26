//! Local comparison for bench/assigned_cpu.py. That driver validates and binds
//! the requests, quoting felt words as decimal strings before serde_json sees
//! them. The peer receives neither a register witness nor a step count.
use cairo_vm::types::relocatable::{MaybeRelocatable, Relocatable};
use cairo_vm::vm::vm_core::VirtualMachine;
use cairo_vm::Felt252;
use serde_json::{json, Value};
use std::io::{self, BufRead, Write};

type Row = [usize; 4];
const LIMIT: usize = 100_000;

fn now() -> u64 {
    let mut t = std::mem::MaybeUninit::<libc::timespec>::uninit();
    // SAFETY: a successful POSIX clock_gettime initializes the full struct.
    unsafe {
        assert_eq!(
            libc::clock_gettime(libc::CLOCK_THREAD_CPUTIME_ID, t.as_mut_ptr()),
            0
        );
        let t = t.assume_init();
        t.tv_sec as u64 * 1_000_000_000 + t.tv_nsec as u64
    }
}

fn number(v: &Value) -> usize {
    v.as_u64().unwrap().try_into().unwrap()
}

fn address(v: &Value) -> Relocatable {
    (isize::try_from(number(&v[0])).unwrap(), number(&v[1])).into()
}

fn value(v: &Value) -> MaybeRelocatable {
    if v.is_array() {
        return address(v).into();
    }
    let text = v.as_str().unwrap();
    let x = Felt252::from_dec_str(text).unwrap();
    MaybeRelocatable::Int(x)
}

fn regs(vm: &VirtualMachine) -> Row {
    let pc = vm.get_pc();
    [
        pc.segment_index.try_into().unwrap(),
        pc.offset,
        vm.get_ap().offset,
        vm.get_fp().offset,
    ]
}

fn rewind(vm: &mut VirtualMachine, start: &Row) {
    vm.set_pc((0, start[1]).into());
    vm.set_ap(start[2]);
    vm.set_fp(start[3]);
}

fn run<const TRACE: bool>(vm: &mut VirtualMachine, stop: Relocatable, rows: &mut [Row]) -> usize {
    for done in 0..LIMIT {
        if vm.get_pc() == stop {
            return done;
        }
        if TRACE {
            rows[done] = regs(vm);
        }
        vm.step_instruction().unwrap();
    }
    assert_eq!(vm.get_pc(), stop, "assigned budget exceeded");
    LIMIT
}

fn observed(row: &Value, words: &[MaybeRelocatable], samples: usize, scratch: &mut [Row]) -> Value {
    let segments = row["segments"].as_array().unwrap();
    let start: Row = serde_json::from_value(row["initial"].clone()).unwrap();
    let stop = address(&row["stop_pc"]);
    let mut vm = VirtualMachine::default();
    for _ in segments {
        vm.add_memory_segment();
    }
    vm.load_data((0, 0).into(), words).unwrap();
    for (s, segment) in segments.iter().enumerate() {
        let base = if s == 0 { words.len() } else { 0 };
        for (offset, v) in segment.as_array().unwrap().iter().enumerate() {
            if !v.is_null() {
                vm.insert_value(Relocatable::from((s as isize, base + offset)), value(v))
                    .unwrap();
            }
        }
    }
    rewind(&mut vm, &start);
    let count = run::<true>(&mut vm, stop, scratch);
    let end = regs(&vm);
    let mut expected = scratch[..count].to_vec();
    expected.push(end);

    // Memory is write-once. A deduction into a hole must not silently turn
    // this into a different assigned frame. Check every hole and segment end.
    vm.compute_segments_effective_sizes();
    for (s, segment) in segments.iter().enumerate() {
        let base = if s == 0 { words.len() } else { 0 };
        let cells = segment.as_array().unwrap();
        let used = cells
            .iter()
            .rposition(|v| !v.is_null())
            .map_or(0, |i| i + 1);
        assert_eq!(vm.get_segment_used_size(s).unwrap(), base + used);
        for (i, v) in cells.iter().enumerate().take(used) {
            if v.is_null() {
                assert!(vm
                    .get_maybe(&Relocatable::from((s as isize, base + i)))
                    .is_none());
            }
        }
    }
    let mut times = vec![[0u64; 2]; samples];
    for (i, t) in times.iter_mut().enumerate() {
        for j in 0..2 {
            let mode = j ^ (i & 1);
            rewind(&mut vm, &start);
            let begin = now();
            let done = if mode == 0 {
                run::<false>(&mut vm, stop, scratch)
            } else {
                run::<true>(&mut vm, stop, scratch)
            };
            t[mode] = now() - begin;
            assert_eq!(done, count);
            assert_eq!(regs(&vm), end);
            if mode == 1 {
                assert_eq!(&scratch[..done], &expected[..done]);
            }
        }
    }
    json!({"registers":expected,"times":times})
}

fn main() -> io::Result<()> {
    let samples: usize = std::env::args().nth(1).unwrap().parse().unwrap();
    let mut images: Vec<Vec<MaybeRelocatable>> = Vec::new();
    let mut scratch = vec![[0; 4]; LIMIT];
    let mut dst = io::stdout().lock();
    for line in io::stdin().lock().lines() {
        let row: Value = serde_json::from_str(&line?).unwrap();
        let image = number(&row["image"]);
        if let Some(v) = row.get("words") {
            assert_eq!(image, images.len());
            images.push(v.as_array().unwrap().iter().map(value).collect());
            continue;
        }
        let result = observed(&row, &images[image], samples, &mut scratch);
        writeln!(dst, "{result}")?;
        dst.flush()?;
    }
    Ok(())
}
