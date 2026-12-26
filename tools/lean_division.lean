import CairoVM.Field

/-!
The field equations used by src/felt.c and the gas comparisons used by
src/engine.c and bench/contracts/routes.c. The signed-limb implementation,
termination, bounds and terminal gcd remain separate obligations.
-/
namespace CDivision
abbrev F := ZMod CairoVM.feltModulus

set_option maxRecDepth 4096 in
/-- The low-six-bit shortcut for -1/f. Adding 64 models subtraction
in the low bits even at f = 1. Every smaller shift divides 64. -/
theorem low_six : ∀ f : Fin 64, f.val % 2 = 1 →
    (1 + f.val * (f.val * (f.val * f.val + 64 - 2))) % 64 = 0 := by
  decide

/-- Start at (p, denominator, 0, numerator). An arbitrary matrix
acts on both columns, including the common inverse power of two.
The modulus correction used in coefficient limbs is zero in F. -/
inductive Batches (n d : F) : F → F → F → F → Prop where
  | start : Batches n d 0 d 0 n
  | next {u v x y} (prev : Batches n d u v x y) (a b c e : F) :
      Batches n d (a*u + b*v) (c*u + e*v) (a*x + b*y) (c*x + e*y)

theorem invariant {n d u v x y : F} (h : Batches n d u v x y) :
    x*d = u*n ∧ y*d = v*n := by
  induction h with
  | start => simp [mul_comm]
  | next _ _ _ _ _ ih =>
    simp only [add_mul, mul_assoc, ih.1, ih.2, and_self]

theorem quotient {n d u v x y : F} (h : Batches n d u v x y) (nz : d ≠ 0)
    (terminal : u = 1 ∨ u = -1) :
    (if u = 1 then x else -x) = n / d := by
  apply (eq_div_iff nz).mpr
  have eq := (invariant h).1
  split
  next pos => simpa [pos] using eq
  next neg => simpa [terminal.resolve_left neg] using congrArg Neg.neg eq

/-- Guard the refund by subtraction after comparison to avoid overflowing
a host word at raw + 10000. Both success and panic use this bound. -/
theorem refund_guard (raw left : Nat) :
    (left ≤ raw ∨ left - raw ≤ 10000) ↔ left ≤ raw + 10000 := by omega

theorem gross_accounting {gross left : Nat} (charge : 10000 ≤ gross)
    (allowed : left ≤ gross - 10000 + 10000) :
    gross - left + left = gross ∧ gross - 10000 + 10000 = gross := by omega

end CDivision
