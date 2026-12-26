//! Additional public CASM hints reached by the pinned window. As in live.rs,
//! reject anything outside the profile when it is first reached.
use super::*;

#[derive(Default)]
pub(super) struct Scope {
    dictionaries: HashMap<isize, (usize, HashMap<Felt, Cell>)>,
    accesses: Vec<(Felt, usize)>,
    excluded: Option<usize>,
}

impl Scope {
    pub(super) fn apply(&mut self, vm: &mut Vm, hint: &Value) {
        let (name, h) = hint.as_object().unwrap().iter().next().unwrap();
        let op = |s: &str| Operand::parse(&h[s]);
        let dst = |s: &str| Reference::parse(&h[s]);
        match name.as_str() {
            "EvalCircuit" => {
                let bases = ["add_mod_builtin", "mul_mod_builtin"].map(|s| op(s).system(vm));
                let counts = ["n_add_mods", "n_mul_mods"]
                    .map(|s| usize::try_from(op(s).integer(vm)).unwrap());
                circuit(vm, bases, counts);
            }
            "TestLessThanOrEqualAddress" => {
                let a = op("lhs").system(vm);
                let b = op("rhs").system(vm);
                put(vm, dst("dst").addr(vm), Felt::from((a <= b) as u64));
            }
            "Uint256SquareRoot" => {
                let n = join(vm, &[op("value_low"), op("value_high")]);
                let root = n.sqrt();
                let remainder = n - &root * &root;
                let high = ((&root << 1usize) - &remainder).bits() > 128;
                let (hi, lo) = root.div_rem(&(BigUint::from(1u32) << 64usize));
                put(vm, dst("sqrt0").addr(vm), Felt::from(lo));
                put(vm, dst("sqrt1").addr(vm), Felt::from(hi));
                split(
                    vm,
                    &[dst("remainder_low"), dst("remainder_high")],
                    remainder,
                );
                put(
                    vm,
                    dst("sqrt_mul_2_minus_remainder_ge_u128").addr(vm),
                    Felt::from(high as u64),
                );
            }
            "AllocFelt252Dict" => {
                let arena = op("segment_arena_ptr").system(vm);
                let info = vm.get_relocatable((arena - 3usize).unwrap()).unwrap();
                let n = usize::try_from(input(vm, (arena - 2usize).unwrap())).unwrap();
                let index = self.dictionaries.len();
                let segment = vm.add_memory_segment();
                self.dictionaries
                    .insert(segment.segment_index, (index, HashMap::new()));
                put(vm, at(info, 3 * n), segment);
            }
            "GetSegmentArenaIndex" => {
                let end = op("dict_end_ptr").system(vm);
                let index = self.dictionaries[&end.segment_index].0;
                put(vm, dst("dict_index").addr(vm), Felt::from(index as u64));
            }
            "Felt252DictEntryInit" => {
                let p = op("dict_ptr").system(vm);
                let key = op("key").integer(vm);
                let old = self.dictionaries[&p.segment_index]
                    .1
                    .get(&key)
                    .cloned()
                    .unwrap_or(Cell::Int(Felt::ZERO));
                put(vm, at(p, 1), old);
            }
            "Felt252DictEntryUpdate" => {
                let p = op("dict_ptr").system(vm);
                let key = input(vm, (p - 3usize).unwrap());
                let Operand::Read(r) = op("value") else {
                    panic!("expected dictionary value reference")
                };
                let value = vm.get_maybe(&r.addr(vm)).unwrap();
                self.dictionaries
                    .get_mut(&p.segment_index)
                    .unwrap()
                    .1
                    .insert(key, value);
            }
            "InitSquashData" => {
                let base = op("dict_accesses").system(vm);
                let n = usize::try_from(op("n_accesses").integer(vm)).unwrap();
                assert!((1..=16384).contains(&n));
                self.accesses = (0..n).map(|i| (input(vm, at(base, 3 * i)), i)).collect();
                self.accesses.sort_unstable_by(|a, b| b.cmp(a));
                let big = self.accesses[0].0 > Felt::from(u128::MAX);
                put(vm, dst("big_keys").addr(vm), Felt::from(big as u64));
                put(
                    vm,
                    dst("first_key").addr(vm),
                    self.accesses.last().unwrap().0,
                );
            }
            "GetCurrentAccessIndex" => {
                let p = op("range_check_ptr").system(vm);
                put(vm, p, Felt::from(self.accesses.last().unwrap().1 as u64));
            }
            "ShouldSkipSquashLoop" | "ShouldContinueSquashLoop" => {
                let n = self.accesses.len();
                let more = n > 1 && self.accesses[n - 1].0 == self.accesses[n - 2].0;
                let (key, bit) = if name == "ShouldSkipSquashLoop" {
                    ("should_skip_loop", !more)
                } else {
                    ("should_continue", more)
                };
                put(vm, dst(key).addr(vm), Felt::from(bit as u64));
            }
            "GetCurrentAccessDelta" | "GetNextDictKey" => {
                let prev = self.accesses.pop().unwrap();
                let next = self.accesses.last().unwrap();
                if name == "GetCurrentAccessDelta" {
                    assert_eq!(prev.0, next.0);
                    put(
                        vm,
                        dst("index_delta_minus1").addr(vm),
                        Felt::from((next.1 - prev.1 - 1) as u64),
                    );
                } else {
                    assert!(prev.0 < next.0);
                    put(vm, dst("next_key").addr(vm), next.0);
                }
            }
            "AssertLeFindSmallArcs" => {
                let p = op("range_check_ptr").system(vm);
                let (a, b) = (op("a").integer(vm), op("b").integer(vm));
                let mut arcs = [(a, 0), (b - a, 1), (Felt::MAX - b, 2)];
                arcs.sort_unstable();
                self.excluded = Some(arcs[2].1);
                for (i, scale) in [3u32, 2].into_iter().enumerate() {
                    let divisor = (Felt::MAX.to_biguint() + 1u32)
                        .div_ceil(&(BigUint::from(scale) << 128usize));
                    let (q, r) = arcs[i].0.to_biguint().div_rem(&divisor);
                    put(vm, at(p, 2 * i), Felt::from(r));
                    put(vm, at(p, 2 * i + 1), Felt::from(q));
                }
            }
            "AssertLeIsFirstArcExcluded" | "AssertLeIsSecondArcExcluded" => {
                let (key, i) = if name == "AssertLeIsFirstArcExcluded" {
                    ("skip_exclude_a_flag", 0)
                } else {
                    ("skip_exclude_b_minus_a", 1)
                };
                put(
                    vm,
                    dst(key).addr(vm),
                    Felt::from((self.excluded.unwrap() != i) as u64),
                );
            }
            _ => panic!("unsupported archive hint {name}"),
        }
    }
}

fn read96(vm: &Vm, base: Addr) -> Option<BigUint> {
    let mut value = BigUint::default();
    for i in (0..4).rev() {
        let limb = vm.get_integer(at(base, i)).ok()?.to_biguint();
        assert!(limb.bits() <= 96);
        value = (value << 96usize) + limb;
    }
    Some(value)
}

fn write96(vm: &mut Vm, base: Addr, mut value: BigUint) {
    let mask = BigUint::from((1u128 << 96) - 1);
    for i in 0..4 {
        put(vm, at(base, i), Felt::from(&value & &mask));
        value >>= 96usize;
    }
    assert_eq!(value, BigUint::default());
}

// Cairo 1 EvalCircuit produces the missing operands before the modular
// runners check the completed instance tables. A blocked addition can wait
// for a multiply. A missing multiplier represents an inverse witness.
fn circuit(vm: &mut Vm, bases: [Addr; 2], counts: [usize; 2]) {
    assert!(counts[0].checked_add(counts[1]).unwrap() <= 16384);
    let modulus = read96(vm, bases[1]).unwrap();
    let values = vm.get_relocatable(at(bases[1], 4)).unwrap();
    let offsets = [0, 1].map(|i| {
        vm.get_relocatable(at(bases[if counts[i] == 0 { 1 } else { i }], 5))
            .unwrap()
    });
    let mut prefix = counts;
    let mut done = [0usize; 2];
    while done != counts {
        let mut progress = false;
        for kind in 0..2 {
            let i = done[kind];
            if i == counts[kind] {
                continue;
            }
            let [x, y, z] = [0, 1, 2].map(|j| {
                at(
                    values,
                    usize::try_from(input(vm, at(offsets[kind], 3 * i + j))).unwrap(),
                )
            });
            let Some(rhs) = read96(vm, y) else { continue };
            if let Some(lhs) = read96(vm, x) {
                write96(
                    vm,
                    z,
                    if kind == 0 {
                        (lhs + rhs) % &modulus
                    } else {
                        (lhs * rhs) % &modulus
                    },
                );
            } else if kind == 0 {
                let Some(result) = read96(vm, z) else {
                    continue;
                };
                write96(vm, x, (result + &modulus - rhs) % &modulus);
            } else if let Some(inv) = rhs.modinv(&modulus) {
                write96(vm, x, inv);
            } else {
                prefix[1] = prefix[1].min(i);
                write96(vm, x, &modulus / rhs.gcd(&modulus));
            }
            done[kind] += 1;
            progress = true;
            break;
        }
        assert!(progress, "unsatisfied circuit gate");
    }
    for kind in 0..2 {
        for i in 0..prefix[kind] {
            let row = at(bases[kind], 7 * i);
            write96(vm, row, modulus.clone());
            put(vm, at(row, 4), values);
            put(vm, at(row, 5), at(offsets[kind], 3 * i));
            put(vm, at(row, 6), Felt::from((prefix[kind] - i) as u64));
        }
    }
}
