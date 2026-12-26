//! BLAKE2s: this C library, the compression and VM instruction of a
//! Perseverance checkout, the felt hash of starknet-types-core that Starknet
//! nodes use, and the blake2s_simd crate. All outputs are compared.
use blake2s_simd::many::{hash_many, HashManyJob};
use blake2s_simd::Params;
use cairo_vm::hint_processor::builtin_hint_processor::blake2s_hash::blake2s_compress_array;
use cairo_vm::types::relocatable::{MaybeRelocatable, Relocatable};
use cairo_vm::vm::vm_core::{VirtualMachine, VirtualMachineConfig};
use cairo_vm::Felt252 as Felt;
use starknet_types_core::hash::{Blake2Felt252, Pedersen, Poseidon, StarkHash};
use std::{ffi::c_void, hint::black_box, time::Instant};

fn keep<T>(x: T) {
    black_box(x);
}

type Limbs = [u64; 4];
#[repr(C)]
struct Message {
    data: *const Limbs,
    count: usize,
}
extern "C" {
    fn cvm_pedersen_table_new() -> *mut c_void;
    fn cvm_pedersen_fast(out: *mut Limbs, x: *const Limbs, table: *const c_void) -> i32;
    fn cvm_poseidon(out: *mut Limbs, x: *const Limbs) -> i32;
    fn cvm_blake_compress(out: *mut u32, h: *const u32, m: *const u32, count: u32, last: i32);
    fn cvm_blake_felts(out: *mut Limbs, x: *const Limbs, n: usize);
    fn cvm_blake_pairs(out: *mut Limbs, x: *const Limbs, n: usize);
    fn cvm_blake_many(out: *mut Limbs, x: *const Message, n: usize);
    fn opcode_new(code: *const Limbs, n: usize, h: *const u32, m: *const u32) -> *mut c_void;
    fn opcode_stack(r: *mut c_void, cells: *const u64, n: usize) -> i32;
    fn opcode_run(r: *mut c_void, ap: usize, fp: usize) -> i32;
    fn opcode_output(r: *const c_void, out: *mut u32);
    fn opcode_free(r: *mut c_void);
}

struct Rng(u64);
impl Rng {
    fn word(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9e37_79b9_7f4a_7c15);
        let mut z = self.0;
        z = (z ^ (z >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
        z ^ (z >> 31)
    }
    fn u32s(&mut self, n: usize) -> Vec<u32> {
        (0..n).map(|_| self.word() as u32).collect()
    }
    fn felt(&mut self) -> Felt {
        let mut b = [0; 32];
        b.chunks_mut(8)
            .for_each(|c| c.copy_from_slice(&self.word().to_le_bytes()));
        Felt::from_bytes_le(&b)
    }
}

fn limbs(x: &[Felt]) -> Vec<Limbs> {
    x.iter().map(Felt::to_le_digits).collect()
}

fn bytes(x: &[Felt]) -> Vec<u8> {
    Blake2Felt252::encode_felts_to_u32s(x)
        .iter()
        .flat_map(|w| w.to_le_bytes())
        .collect()
}

fn unpack(h: &[u8; 32]) -> Limbs {
    Felt::from_bytes_le(h).to_le_digits()
}

fn time(f: impl FnOnce()) -> f64 {
    let start = Instant::now();
    f();
    start.elapsed().as_nanos() as f64
}

/// Rotate the arms and print the median nanoseconds per unit.
fn case(name: &str, unit: &str, per: usize, arms: &mut [(&str, &mut dyn FnMut() -> f64)]) {
    let rounds = 41;
    let mut t = vec![Vec::new(); arms.len()];
    for round in 0..=rounds {
        for k in 0..arms.len() {
            let i = (k + round) % arms.len();
            let ns = arms[i].1();
            if round > 0 {
                t[i].push(ns / per as f64);
            }
        }
    }
    let row: Vec<String> = arms
        .iter()
        .zip(&mut t)
        .map(|((label, _), v)| {
            v.sort_by(f64::total_cmp);
            format!("\"{label}\":{:.1}", v[v.len() / 2])
        })
        .collect();
    println!(
        "{{\"case\":\"{name}\",\"unit\":\"ns/{unit}\",{}}}",
        row.join(",")
    );
}

fn opcodes(rng: &mut Rng) {
    const N: usize = 1000;
    let state = rng.u32s(8);
    let blocks = rng.u32s(16 * N);
    // [fp] state, [fp+1] count, [fp+2+i] message i, [ap] output, AP++.
    let word = |i: usize| -> u64 {
        let at = |x: usize| x as u64 + 32768;
        at(1) | at(0) << 16 | at(2 + i) << 32 | 0x880b << 48
    };
    let code: Vec<Limbs> = (0..N).map(|i| [word(i), 0, 0, 0]).collect();
    let mut cells: Vec<[u64; 3]> = vec![[1, 2, 0], [0, 64, 0]];
    cells.extend((0..N).map(|i| [1, 3, 16 * i as u64]));
    cells.extend((0..N).map(|i| [1, 4, 8 * i as u64]));
    let run_c = || unsafe {
        let r = opcode_new(code.as_ptr(), N, state.as_ptr(), blocks.as_ptr());
        assert!(!r.is_null());
        assert_eq!(opcode_stack(r, cells.as_ptr().cast(), cells.len()), 1);
        let ns = time(|| assert_eq!(opcode_run(r, 2 + N, 0), 1));
        let mut out = vec![0u32; 8 * N];
        opcode_output(r, out.as_mut_ptr());
        opcode_free(r);
        (ns, out)
    };
    let run_rust = || {
        let mut vm = VirtualMachine::new(&VirtualMachineConfig::default());
        for _ in 0..5 {
            vm.add_memory_segment();
        }
        let mut put = |s: isize, i: usize, x: MaybeRelocatable| {
            vm.insert_value(Relocatable::from((s, i)), x).unwrap();
        };
        for (i, x) in code.iter().enumerate() {
            put(0, i, Felt::from(x[0]).into());
        }
        for (i, x) in cells.iter().enumerate() {
            let value = if x[0] == 1 {
                Relocatable::from((x[1] as isize, x[2] as usize)).into()
            } else {
                Felt::from(x[1]).into()
            };
            put(1, i, value);
        }
        for (i, x) in state.iter().enumerate() {
            put(2, i, Felt::from(*x).into());
        }
        for (i, x) in blocks.iter().enumerate() {
            put(3, i, Felt::from(*x).into());
        }
        vm.set_pc((0, 0).into());
        vm.set_ap(2 + N);
        vm.set_fp(0);
        let ns = time(|| (0..N).for_each(|_| vm.step_instruction().unwrap()));
        let out: Vec<u32> = (0..8 * N)
            .map(|i| {
                let x = vm.get_integer((4, i).into()).unwrap();
                u64::try_from(*x).unwrap() as u32
            })
            .collect();
        (ns, out)
    };
    let want = run_c().1;
    assert_eq!(want, run_rust().1);
    let first: [u32; 8] = blake2s_compress_array(
        state[..].try_into().unwrap(),
        blocks[..16].try_into().unwrap(),
        64,
        0,
        0,
        0,
    );
    assert_eq!(first, want[..8]);
    case(
        "vm_opcode",
        "instruction",
        N,
        &mut [
            ("c", &mut || run_c().0),
            ("perseverance", &mut || run_rust().0),
        ],
    );
}

/// The hashes BLAKE2s replaces, against the starknet-types-core that nodes use.
fn others(rng: &mut Rng) {
    let pairs: Vec<[Felt; 2]> = (0..512).map(|_| [rng.felt(), rng.felt()]).collect();
    let raw: Vec<[Limbs; 2]> = pairs
        .iter()
        .map(|p| [p[0].to_le_digits(), p[1].to_le_digits()])
        .collect();
    let table = unsafe { cvm_pedersen_table_new() };
    let mut out = [0u64; 4];
    for (p, r) in pairs.iter().zip(&raw) {
        unsafe { assert_eq!(cvm_pedersen_fast(&mut out, r.as_ptr(), table), 1) };
        assert_eq!(out, Pedersen::hash(&p[0], &p[1]).to_le_digits());
    }
    case(
        "pedersen",
        "hash",
        pairs.len(),
        &mut [
            ("c", &mut || {
                time(|| {
                    for r in &raw {
                        unsafe { cvm_pedersen_fast(black_box(&mut out), r.as_ptr(), table) };
                    }
                })
            }),
            ("types_core", &mut || {
                time(|| {
                    pairs
                        .iter()
                        .for_each(|p| keep(Pedersen::hash(&p[0], &p[1])))
                })
            }),
        ],
    );
    let mut state = [pairs[0][0], pairs[0][1], pairs[1][0]];
    let mut raw = state.map(|x| x.to_le_digits());
    for _ in 0..64 {
        unsafe { assert_eq!(cvm_poseidon(raw.as_mut_ptr(), raw.as_ptr()), 1) };
        Poseidon::hades_permutation(&mut state);
        assert_eq!(raw, state.map(|x| x.to_le_digits()));
    }
    case(
        "poseidon_permutation",
        "permutation",
        256,
        &mut [
            ("c", &mut || {
                time(|| {
                    for _ in 0..256 {
                        unsafe { cvm_poseidon(raw.as_mut_ptr(), raw.as_ptr()) };
                    }
                })
            }),
            ("types_core", &mut || {
                time(|| (0..256).for_each(|_| Poseidon::hades_permutation(black_box(&mut state))))
            }),
        ],
    );
}

fn main() {
    let mut rng = Rng(0x2b);
    let block: [u32; 16] = rng.u32s(16).try_into().unwrap();
    const CHAIN: usize = 2000;
    let c_chain = || {
        let mut h = [7u32; 8];
        for i in 0..CHAIN {
            unsafe { cvm_blake_compress(h.as_mut_ptr(), h.as_ptr(), block.as_ptr(), i as u32, 0) };
        }
        h
    };
    let rust_chain = || {
        let mut h = [7u32; 8];
        for i in 0..CHAIN {
            h = blake2s_compress_array(&h, &block, i as u32, 0, 0, 0);
        }
        h
    };
    assert_eq!(c_chain(), rust_chain());
    case(
        "compression",
        "block",
        CHAIN,
        &mut [
            ("c", &mut || time(|| keep(c_chain()))),
            ("perseverance", &mut || time(|| keep(rust_chain()))),
        ],
    );
    opcodes(&mut rng);
    others(&mut rng);

    let long: Vec<Felt> = (0..2000).map(|_| rng.felt()).collect();
    let raw = limbs(&long);
    let encoded = bytes(&long);
    let mut out = [0u64; 4];
    unsafe { cvm_blake_felts(&mut out, raw.as_ptr(), raw.len()) };
    assert_eq!(out, Blake2Felt252::hash_array(&long).to_le_digits());
    assert_eq!(out, unpack(blake2s_simd::blake2s(&encoded).as_array()));
    case(
        "one_message_of_2000_felts",
        "block",
        1000,
        &mut [
            ("c", &mut || {
                time(|| unsafe { cvm_blake_felts(black_box(&mut out), raw.as_ptr(), raw.len()) })
            }),
            ("types_core", &mut || {
                time(|| keep(Blake2Felt252::hash_array(black_box(&long))))
            }),
            ("blake2s_simd_without_encoding", &mut || {
                time(|| keep(blake2s_simd::blake2s(black_box(&encoded))))
            }),
        ],
    );

    const PAIRS: usize = 1024;
    let mut one = vec![[0u64; 4]; PAIRS];
    let mut batch = one.clone();
    let want: Vec<Limbs> = (0..PAIRS)
        .map(|i| Blake2Felt252::hash(&long[i % 1000], &long[i % 999 + 1000]).to_le_digits())
        .collect();
    let input: Vec<Felt> = (0..PAIRS)
        .flat_map(|i| [long[i % 1000], long[i % 999 + 1000]])
        .collect();
    let raw_pairs = limbs(&input);
    let blocks: Vec<Vec<u8>> = input.chunks(2).map(bytes).collect();
    let params = Params::new();
    let many = |check: bool| {
        let mut jobs: Vec<_> = blocks
            .iter()
            .map(|b| HashManyJob::new(&params, b))
            .collect();
        let ns = time(|| hash_many(jobs.iter_mut()));
        if check {
            for (job, w) in jobs.iter().zip(&want) {
                assert_eq!(unpack(job.to_hash().as_array()), *w);
            }
        }
        ns
    };
    many(true);
    let singles = |out: &mut Vec<Limbs>| {
        time(|| unsafe {
            for (i, x) in out.iter_mut().enumerate() {
                cvm_blake_felts(x, raw_pairs[2 * i..].as_ptr(), 2);
            }
        })
    };
    singles(&mut one);
    unsafe { cvm_blake_pairs(batch.as_mut_ptr(), raw_pairs.as_ptr(), PAIRS) };
    assert_eq!(one, want);
    assert_eq!(batch, want);
    case(
        "trie_pairs",
        "pair",
        PAIRS,
        &mut [
            ("c_batch", &mut || {
                time(|| unsafe {
                    cvm_blake_pairs(black_box(batch.as_mut_ptr()), raw_pairs.as_ptr(), PAIRS)
                })
            }),
            ("c_one_at_a_time", &mut || singles(black_box(&mut one))),
            ("types_core", &mut || {
                time(|| {
                    for x in input.chunks_exact(2) {
                        black_box(Blake2Felt252::hash(&x[0], &x[1]));
                    }
                })
            }),
            ("blake2s_simd_without_encoding", &mut || many(false)),
        ],
    );

    // Lengths as skewed as the functions of a class, 1 to about 300 felts.
    let lengths: Vec<usize> = (0..256)
        .map(|_| 1 + (rng.word() % 18).pow(2) as usize)
        .collect();
    let mixed: Vec<Vec<Felt>> = lengths
        .iter()
        .map(|&n| {
            (0..n)
                .map(|_| {
                    if rng.word() & 1 == 0 {
                        rng.felt()
                    } else {
                        Felt::from(rng.word() >> 1)
                    }
                })
                .collect()
        })
        .collect();
    let raw_mixed: Vec<Vec<Limbs>> = mixed.iter().map(|m| limbs(m)).collect();
    let messages: Vec<Message> = raw_mixed
        .iter()
        .map(|m| Message {
            data: m.as_ptr(),
            count: m.len(),
        })
        .collect();
    let total = mixed.iter().map(|m| bytes(m).len().div_ceil(64)).sum();
    let mut out = vec![[0u64; 4]; mixed.len()];
    unsafe { cvm_blake_many(out.as_mut_ptr(), messages.as_ptr(), messages.len()) };
    for (x, m) in out.iter().zip(&mixed) {
        assert_eq!(*x, Blake2Felt252::hash_array(m).to_le_digits());
    }
    case(
        "256_messages_of_mixed_length",
        "block",
        total,
        &mut [
            ("c_batch", &mut || {
                time(|| unsafe {
                    cvm_blake_many(
                        black_box(out.as_mut_ptr()),
                        messages.as_ptr(),
                        messages.len(),
                    )
                })
            }),
            ("types_core", &mut || {
                time(|| {
                    mixed
                        .iter()
                        .for_each(|m| keep(Blake2Felt252::hash_array(m)))
                })
            }),
        ],
    );
}
