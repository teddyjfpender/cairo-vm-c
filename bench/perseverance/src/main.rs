//! Paired EC_OP deductions and FieldSqrt hints: this C VM with and without its
//! curve tables, and the cairo-vm of a Perseverance checkout. Every output is
//! compared before and after timing. Prints one JSON object.
use cairo_vm::math_utils::field_sqrt_hint;
use cairo_vm::types::relocatable::{MaybeRelocatable, Relocatable};
use cairo_vm::vm::runners::builtin_runner::{ec_op_table_cache_len, EcOpBuiltinRunner};
use cairo_vm::vm::vm_core::{VirtualMachine, VirtualMachineConfig};
use cairo_vm::Felt252 as Felt;
use std::{ffi::c_void, hint::black_box, time::Instant};

type Limbs = [u64; 4];
type Point = (Felt, Felt);
type Input = (Point, Point, Felt);

extern "C" {
    fn probe_new(input: *const Limbs, n: usize, fast: i32) -> *mut c_void;
    fn probe_free(p: *mut c_void);
    fn probe_run(p: *const c_void, cell: i32, out: *mut Limbs) -> i32;
    fn probe_roots(input: *const Limbs, n: usize, fast: i32, out: *mut Limbs) -> i32;
}

const N: usize = 200;
const BETA: Felt =
    Felt::from_hex_unchecked("0x6f21413efbe40de150e596d72f7a8c5609ad26c15c915c1f4cdfcb99cee9e89");
const G: Point = (
    Felt::from_hex_unchecked("0x1ef15c18599971b7beced415a40f0c7deacfd9b0d1819e03d723d8bc943cfca"),
    Felt::from_hex_unchecked("0x5668060aa49730b7be4801df46ec62de53ecd11abe43a32873000c36e8dc1f"),
);

struct Rng(u64);
impl Rng {
    fn word(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9e37_79b9_7f4a_7c15);
        let mut z = self.0;
        z = (z ^ (z >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
        z ^ (z >> 31)
    }
    fn felt(&mut self) -> Felt {
        let mut b = [0; 32];
        b.chunks_mut(8)
            .for_each(|c| c.copy_from_slice(&self.word().to_le_bytes()));
        Felt::from_bytes_le(&b)
    }
    fn point(&mut self) -> Point {
        loop {
            let x = self.felt();
            if let Some(y) = (x * x * x + x + BETA).sqrt() {
                return (x, y);
            }
        }
    }
}

fn limbs(x: &Felt) -> Limbs {
    x.to_le_digits()
}

struct Rust {
    vm: VirtualMachine,
    runner: EcOpBuiltinRunner,
}

impl Rust {
    fn new(input: &[Input]) -> Self {
        let mut vm = VirtualMachine::new(&VirtualMachineConfig::default());
        let mut runner = EcOpBuiltinRunner::new(Some(256), true);
        runner.initialize_segments(&mut vm.segments);
        let base = runner.base() as isize;
        for (i, (p, q, m)) in input.iter().enumerate() {
            for (j, x) in [p.0, p.1, q.0, q.1, *m].into_iter().enumerate() {
                vm.insert_value(Relocatable::from((base, 7 * i + j)), x)
                    .unwrap();
            }
        }
        Self { vm, runner }
    }
    fn run(&self, cell: usize, out: &mut [Felt]) {
        let base = self.runner.base() as isize;
        for (i, slot) in out.iter_mut().enumerate() {
            let at = Relocatable::from((base, 7 * i + 5 + cell));
            match self.runner.deduce_memory_cell(at, &self.vm.segments.memory) {
                Ok(Some(MaybeRelocatable::Int(x))) => *slot = x,
                other => panic!("{other:?}"),
            }
        }
    }
}

fn c_run(input: &[Limbs], cell: i32, fast: bool, time: bool) -> (Vec<Limbs>, f64) {
    let mut out = vec![[0; 4]; N];
    unsafe {
        let p = probe_new(input.as_ptr(), N, fast.into());
        assert!(!p.is_null());
        let t = Instant::now();
        let ok = probe_run(p, cell, out.as_mut_ptr());
        let ns = t.elapsed().as_nanos() as f64;
        assert_eq!(ok, 1);
        probe_free(p);
        (out, if time { ns / N as f64 } else { 0.0 })
    }
}

fn quantile(v: &[f64], q: f64) -> f64 {
    let mut v = v.to_vec();
    v.sort_by(f64::total_cmp);
    v[((v.len() as f64 * q).ceil() as usize).clamp(1, v.len()) - 1]
}

fn report(name: &str, samples: &[[f64; 3]]) {
    let col = |k: usize| samples.iter().map(|s| s[k]).collect::<Vec<_>>();
    let ratio = |k: usize| {
        quantile(
            &samples.iter().map(|s| s[k] / s[1]).collect::<Vec<_>>(),
            0.5,
        )
    };
    println!(
        "  {{\"case\":\"{name}\",\"unit\":\"ns/call\",\"c_reference\":{:.0},\"c_tables\":{:.0},\"c_tables_p95\":{:.0},\"perseverance\":{:.0},\"perseverance_p95\":{:.0},\"reference_over_tables\":{:.2},\"perseverance_over_tables\":{:.2}}}",
        quantile(&col(0), 0.5), quantile(&col(1), 0.5), quantile(&col(1), 0.95),
        quantile(&col(2), 0.5), quantile(&col(2), 0.95), ratio(0), ratio(2)
    );
}

fn main() {
    let rounds: usize = std::env::args().nth(1).map_or(21, |s| s.parse().unwrap());
    let mut rng = Rng(0x218);
    let keys: Vec<Point> = (0..8).map(|_| rng.point()).collect();
    for name in ["fresh", "generator", "known_key"] {
        let mut samples = Vec::new();
        /* One untimed round warms tables, the known keys and the code. */
        for round in 0..=rounds {
            let input: Vec<Input> = (0..N)
                .map(|i| {
                    let q = match name {
                        "fresh" => rng.point(),
                        "generator" => G,
                        _ => keys[i % 8],
                    };
                    (rng.point(), q, rng.felt())
                })
                .collect();
            let flat: Vec<Limbs> = input
                .iter()
                .flat_map(|(p, q, m)| [p.0, p.1, q.0, q.1, *m].map(|x| limbs(&x)))
                .collect();
            let mut t = [0.0; 3];
            let mut out = [Vec::new(), Vec::new(), Vec::new()];
            for k in 0..3 {
                let arm = (k + round) % 3;
                if arm < 2 {
                    (out[arm], t[arm]) = c_run(&flat, 0, arm == 1, true);
                } else {
                    let vm = Rust::new(&input);
                    let mut x = vec![Felt::ZERO; N];
                    let start = Instant::now();
                    vm.run(0, black_box(&mut x));
                    t[2] = start.elapsed().as_nanos() as f64 / N as f64;
                    out[2] = x.iter().map(limbs).collect();
                    vm.run(1, &mut x);
                    let y: Vec<Limbs> = x.iter().map(limbs).collect();
                    assert_eq!(y, c_run(&flat, 1, true, false).0);
                }
            }
            assert_eq!(out[0], out[1]);
            assert_eq!(out[1], out[2]);
            if round > 0 {
                samples.push(t);
            }
        }
        report(name, &samples);
    }
    for name in ["sqrt_residue", "sqrt_nonresidue"] {
        let mut samples = Vec::new();
        for round in 0..=rounds {
            let input: Vec<Felt> = (0..N)
                .map(|_| {
                    let x = rng.felt();
                    x * x * Felt::from(if name == "sqrt_residue" { 1u64 } else { 3 })
                })
                .collect();
            let flat: Vec<Limbs> = input.iter().map(limbs).collect();
            let mut t = [0.0; 3];
            let mut out = vec![vec![[0u64; 4]; N]; 3];
            for k in 0..3 {
                let arm = (k + round) % 3;
                let mut x = vec![Felt::ZERO; N];
                let start = Instant::now();
                if arm < 2 {
                    let ok =
                        unsafe { probe_roots(flat.as_ptr(), N, arm as i32, out[arm].as_mut_ptr()) };
                    assert_eq!(ok, 1);
                } else {
                    for (slot, v) in x.iter_mut().zip(&input) {
                        *slot = field_sqrt_hint(black_box(v)).unwrap();
                    }
                }
                t[arm] = start.elapsed().as_nanos() as f64 / N as f64;
                if arm == 2 {
                    out[2] = x.iter().map(limbs).collect();
                }
            }
            assert_eq!(out[0], out[1]);
            assert_eq!(out[1], out[2]);
            if round > 0 {
                samples.push(t);
            }
        }
        report(name, &samples);
    }
    assert!(
        ec_op_table_cache_len().0 >= 8,
        "Perseverance did not cache the eight keys"
    );
}
