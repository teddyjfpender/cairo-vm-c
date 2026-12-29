import formal.spec.Field

/-! Field arithmetic on 256-bit words that is not reduced after each step.

A word r stands for the field element x when r = x * R mod P, with R = 2^256
(P. L. Montgomery, Modular multiplication without trial division, 1985). Many
words stand for the same x, since R is almost 32 times P. That is what makes
delayed reduction possible, and what makes it go wrong: a sum that passes R
loses its top bit, and a difference below zero wraps.

`check` follows a formula with a bound for each register and refuses it if any
step could wrap. `formula` proves that a formula which passes computes in the
field, for all inputs within the bounds. So a new formula, or a skipped
reduction, needs one line: `check ... = some ...`, by evaluation. -/
namespace Spec.Reduce
open Lean.Grind Spec.Field

def R : Nat := 2^256

/-! ### Reduction: a product times 1/R -/

/-- What to add, times P, to clear the lowest k bits of t. P is 1 modulo 2^192,
so for k up to 192 this is just -t. -/
def clear (k t : Nat) : Nat := (2^k - t % 2^k) % 2^k

def lower (k t : Nat) : Nat := (t + clear k t * P) / 2^k

/-- 192 bits, then the other 64. -/
def reduce (t : Nat) : Nat := lower 64 (lower 192 t)

theorem lower_exact {k : Nat} (hk : k ≤ 192) (t : Nat) : lower k t * 2^k = t + clear k t * P := by
  have pos : 0 < 2^k := Nat.two_pow_pos k
  have p : P = 1 + 2^k * (2^(192-k) * (2^59 + 17)) := by
    rw [← Nat.mul_assoc, ← Nat.pow_add, Nat.add_sub_cancel' hk]; decide
  refine Nat.div_mul_cancel (Nat.dvd_of_mod_eq_zero ?_)
  rw [p, Nat.mul_add, Nat.mul_one, Nat.mul_left_comm, ← Nat.add_assoc, Nat.add_mul_mod_self_left]
  unfold clear
  have lt := Nat.mod_lt t pos
  rw [Nat.add_mod, Nat.mod_mod]
  by_cases z : t % 2^k = 0
  · simp [z]
  · rw [Nat.mod_eq_of_lt (show 2^k - t % 2^k < 2^k by omega), Nat.add_sub_cancel' (Nat.le_of_lt lt), Nat.mod_self]

/-- The sum that is divided is t plus less than R times P, and R divides it. -/
theorem reduce_exact (t : Nat) : ∃ m, m < R ∧ reduce t * R = t + m * P := by
  refine ⟨clear 192 t + 2^192 * clear 64 (lower 192 t), ?_, ?_⟩
  · have a : clear 192 t < 2^192 := Nat.mod_lt _ (Nat.two_pow_pos _)
    have b : clear 64 (lower 192 t) < 2^64 := Nat.mod_lt _ (Nat.two_pow_pos _)
    unfold R; omega
  · have a := lower_exact (Nat.le_refl 192) t
    have b := lower_exact (show 64 ≤ 192 by decide) (lower 192 t)
    calc reduce t * R = (lower 64 (lower 192 t) * 2^64) * 2^192 := by
          unfold reduce R; rw [Nat.mul_assoc, ← Nat.pow_add]
      _ = lower 192 t * 2^192 + 2^192 * clear 64 (lower 192 t) * P := by
          rw [b, Nat.add_mul, Nat.mul_right_comm, Nat.mul_comm (clear _ _) (2^192)]
      _ = _ := by rw [a, Nat.add_mul, Nat.add_assoc]

/-- Only one number fits, so clearing the bits in any order, one limb or three
at a time, gives the same word, not only the same field element. -/
theorem reduce_unique (t r m : Nat) (hm : m < R) (h : r * R = t + m * P) : r = reduce t := by
  obtain ⟨n, hn, e⟩ := reduce_exact t
  have inv : ∃ q, P * q % R = 1 := ⟨1 + (2^64 - 2^59 - 17) * 2^192, by decide +kernel⟩
  obtain ⟨q, hq⟩ := inv
  have key : ∀ x y : Nat, (t + x * P) % R = 0 → (t + y * P) % R = 0 → x < R → y < R → x = y := by
    intro x y hx hy lx ly
    have : (x * P) % R = (y * P) % R := by
      generalize x * P = a at hx ⊢
      generalize y * P = b at hy ⊢
      unfold R at *; omega
    have : (x * P * q) % R = (y * P * q) % R := by rw [Nat.mul_mod, this, ← Nat.mul_mod]
    have one : ∀ z, z < R → (z * P * q) % R = z := by
      intro z hz
      rw [Nat.mul_assoc, Nat.mul_mod, hq, Nat.mul_one, Nat.mod_mod, Nat.mod_eq_of_lt hz]
    rwa [one x lx, one y ly] at this
  have : m = n := key m n (by rw [← h, Nat.mul_mod_left]) (by rw [← e, Nat.mul_mod_left]) hm hn
  subst this
  exact Nat.eq_of_mul_eq_mul_right (show 0 < R by decide) (h.trans e.symm)

/-! ### Formulas on words -/

inductive Op where
  | mul (to a b : Nat)
  | add (to a b : Nat)
  | sub (to a b k : Nat)   -- a - b + k*P
  | tidy (to a : Nat)
deriving Repr

abbrev Registers (α : Type) := Nat → α

def set {α : Type} (r : Registers α) (i : Nat) (v : α) : Registers α := fun j => if j = i then v else r j

/-- What the machine does: everything is modulo R. -/
def words (r : Registers Nat) : Op → Registers Nat
  | .mul d a b => set r d (reduce (r a * r b) % R)
  | .add d a b => set r d ((r a + r b) % R)
  | .sub d a b k => set r d ((r a + (R - r b) + k * P) % R)
  | .tidy d a => set r d (r a - (r a / 2^251 - 1) * P)

/-- What it is meant to do. -/
def field (x : Registers Fp) : Op → Registers Fp
  | .mul d a b => set x d (x a * x b)
  | .add d a b => set x d (x a + x b)
  | .sub d a b _ => set x d (x a - x b)
  | .tidy d a => set x d (x a)

/-- Follow the bounds: `b i` is above every value of register i. -/
def bound (b : Registers Nat) : Op → Option (Registers Nat)
  | .mul d x y =>
    let m := ((b x - 1) * (b y - 1) + (R - 1) * P) / R + 1
    if m ≤ R then some (set b d m) else none
  | .add d x y => if b x + b y ≤ R then some (set b d (b x + b y)) else none
  | .sub d x y k => if b y ≤ k * P + 1 ∧ b x + k * P ≤ R then some (set b d (b x + k * P)) else none
  | .tidy d _ => some (set b d (2 * P))

def check (f : List Op) (b : Registers Nat) : Option (Registers Nat) := f.foldlM bound b

/-- The word r stands for x and is within its bound. -/
def Holds (r : Registers Nat) (x : Registers Fp) (b : Registers Nat) : Prop :=
  ∀ i, r i < b i ∧ b i ≤ R ∧ Fin.ofNat P (r i) = x i * Fin.ofNat P R

theorem set_holds {r x b} (h : Holds r x b) (d v y c) (lt : v < c) (le : c ≤ R)
    (eq : Fin.ofNat P v = y * Fin.ofNat P R) : Holds (set r d v) (set x d y) (set b d c) := by
  intro i
  unfold set
  split
  · exact ⟨lt, le, eq⟩
  · exact h i

theorem cast_add (a b : Nat) : Fin.ofNat P (a + b) = Fin.ofNat P a + Fin.ofNat P b := by
  apply Fin.ext; simp [Fin.val_add]
theorem cast_mul (a b : Nat) : Fin.ofNat P (a * b) = Fin.ofNat P a * Fin.ofNat P b := by
  apply Fin.ext; simp [Fin.val_mul, Nat.mul_mod]
theorem cast_p (k : Nat) : Fin.ofNat P (k * P) = 0 := by
  apply Fin.ext; simp

theorem radix_ne : Fin.ofNat P R ≠ 0 := by decide +kernel

theorem one_step {r x b c} (op : Op) (h : Holds r x b) (ok : bound b op = some c) :
    Holds (words r op) (field x op) c := by
  cases op with
  | mul d i j =>
    simp only [bound] at ok
    split at ok <;> simp only [Option.some.injEq, reduceCtorEq] at ok
    next fits =>
    subst ok
    obtain ⟨li, _, ei⟩ := h i
    obtain ⟨lj, _, ej⟩ := h j
    obtain ⟨m, hm, e⟩ := reduce_exact (r i * r j)
    have small : reduce (r i * r j) < ((b i - 1) * (b j - 1) + (R - 1) * P) / R + 1 := by
      apply Nat.lt_succ_of_le
      rw [Nat.le_div_iff_mul_le (by decide), e]
      exact Nat.add_le_add (Nat.mul_le_mul (by omega) (by omega)) (Nat.mul_le_mul_right _ (by omega))
    refine set_holds h d _ _ _ ?_ fits ?_
    · rwa [Nat.mod_eq_of_lt (Nat.lt_of_lt_of_le small fits)]
    · rw [Nat.mod_eq_of_lt (Nat.lt_of_lt_of_le small fits)]
      have q := congrArg (Fin.ofNat P) e
      rw [cast_mul, cast_add, cast_p, cast_mul, ei, ej, Semiring.add_zero] at q
      have : (Fin.ofNat P (reduce (r i * r j)) - x i * x j * Fin.ofNat P R) * Fin.ofNat P R = 0 := by grind
      exact AddCommGroup.sub_eq_zero_iff.mp ((no_zero_divisors this).resolve_right radix_ne)
  | add d i j =>
    simp only [bound] at ok
    split at ok <;> simp only [Option.some.injEq, reduceCtorEq] at ok
    next fits =>
    subst ok
    obtain ⟨li, _, ei⟩ := h i
    obtain ⟨lj, _, ej⟩ := h j
    have : r i + r j < b i + b j := by omega
    refine set_holds h d _ _ _ ?_ fits ?_ <;> rw [Nat.mod_eq_of_lt (Nat.lt_of_lt_of_le this fits)]
    · exact this
    · rw [cast_add, ei, ej, Semiring.right_distrib]
  | sub d i j k =>
    simp only [bound] at ok
    split at ok <;> simp only [Option.some.injEq, reduceCtorEq] at ok
    next fits =>
    subst ok
    obtain ⟨li, _, ei⟩ := h i
    obtain ⟨lj, wj, ej⟩ := h j
    have e : (r i + (R - r j) + k * P) % R = r i + k * P - r j := by
      rw [show r i + (R - r j) + k * P = (r i + k * P - r j) + R by omega, Nat.add_mod_right]
      exact Nat.mod_eq_of_lt (by omega)
    refine set_holds h d _ _ _ ?_ fits.2 ?_ <;> rw [e]
    · omega
    · have q : Fin.ofNat P (r i + k * P - r j) + Fin.ofNat P (r j) = Fin.ofNat P (r i) := by
        rw [← cast_add, Nat.sub_add_cancel (by omega), cast_add, cast_p, Semiring.add_zero]
      rw [ei, ej] at q; grind
  | tidy d i =>
    simp only [bound, Option.some.injEq] at ok
    subst ok
    obtain ⟨li, wi, ei⟩ := h i
    have small : (r i / 2^251 - 1) * P ≤ r i := by unfold R at wi; unfold P; omega
    refine set_holds h d _ _ _ ?_ (by decide) ?_
    · unfold R at wi; unfold P; omega
    · have q : Fin.ofNat P (r i - (r i / 2^251 - 1) * P) + Fin.ofNat P ((r i / 2^251 - 1) * P) = Fin.ofNat P (r i) := by
        rw [← cast_add, Nat.sub_add_cancel small]
      rw [cast_p, Semiring.add_zero, ei] at q; exact q

/-- THE BOUND THEOREM. A formula that passes `check` computes in the field. -/
theorem formula (f : List Op) : ∀ {r x b c}, Holds r x b → check f b = some c →
    Holds (f.foldl words r) (f.foldl field x) c := by
  induction f with
  | nil => intro r x b c h ok; simp only [check, List.foldlM_nil, pure, Option.some.injEq] at ok; exact ok ▸ h
  | cons op f ih =>
    intro r x b c h ok
    simp only [check, List.foldlM_cons, bind, Option.bind_eq_some_iff] at ok
    obtain ⟨m, one, rest⟩ := ok
    exact ih (one_step op h one) rest

/-! ### The final form -/

/-- For words below 2P: at most one subtraction. -/
def unique (r : Nat) : Nat := if r < P then r else r - P

/-- Out of the product form: times 1/R, then the one representative below P.
Without `unique` equal numbers may differ as words, P and 0 above all. -/
def out (r : Nat) : Nat := unique (reduce r)

theorem unique_eq {r : Nat} (h : r < 2 * P) : unique r = r % P := by
  unfold unique; split
  · next l => exact (Nat.mod_eq_of_lt l).symm
  · next l => rw [Nat.mod_eq_sub_mod (by omega), Nat.mod_eq_of_lt (by omega)]

theorem out_eq {r : Nat} {x : Fp} (lt : r < R) (h : Fin.ofNat P r = x * Fin.ofNat P R) : out r = x.val := by
  obtain ⟨m, hm, e⟩ := reduce_exact r
  have small : reduce r < 2 * P := by
    apply Nat.lt_of_mul_lt_mul_right (a := R)
    rw [e]; unfold R P at *; omega
  have q := congrArg (Fin.ofNat P) e
  rw [cast_mul, cast_add, cast_p, h, Semiring.add_zero] at q
  have : (Fin.ofNat P (reduce r) - x) * Fin.ofNat P R = 0 := by grind
  have := AddCommGroup.sub_eq_zero_iff.mp ((no_zero_divisors this).resolve_right radix_ne)
  rw [out, unique_eq small, ← this]; rfl

/-- A word stands for zero when it is any multiple of P, not only when it is 0. -/
theorem zero_iff {r : Nat} {x : Fp} (h : Fin.ofNat P r = x * Fin.ofNat P R) : x = 0 ↔ r % P = 0 := by
  constructor
  · rintro rfl
    rw [Semiring.zero_mul] at h
    exact congrArg Fin.val h
  · intro z
    have : x * Fin.ofNat P R = 0 := by rw [← h]; exact Fin.ext z
    exact (no_zero_divisors this).resolve_right radix_ne

/-- In a partial round w is the keyed cube. With u=x+y and v=x-y
    the first two new coordinates need only one scaled sum and a copy
    of 2*u. The final two identities recover the ordinary coordinates
    directly on the last round. These integer identities also hold
    after reducing modulo the field characteristic. -/
theorem partial_mix (x y w : Int) :
    let u := x+y
    let v := x-y
    let a := 3*x+y+w
    let b := x-y+w
    2*(u+v+w) = a+b ∧ 2*u = a-b ∧ u-2*w = x+y-2*w ∧
    2*u+(v+w) = a ∧ v+w = b := by
  dsimp only
  omega

/-- Entry into partial rounds and bounds preserved by the loose
    Montgomery representatives. Apply tidy to the scaled sum to
    recover u < 2p. The other two lanes go straight to the next
    iteration. The exit sums also fit before their final tidy. -/
theorem partial_bound {x y u v w k : Nat}
    (hx : x < 2*P) (hy : y < 2*P)
    (hu : u < 4*P) (hv : v < 8*P)
    (hw : w < 2*P) (hk : k < P) :
    x+y < 4*P ∧ y ≤ x + 2*P ∧
    x + 2*P - y < 8*P ∧
    2*(u+v+w) < R ∧ 2*u < 8*P ∧
    2*w ≤ u + 4*P ∧ u + 4*P - 2*w < 8*P ∧
    u + 4*P - 2*w + k < 9*P ∧
    2*u+(v+w) < R ∧ v+w < R := by
  unfold R P at *
  omega

/-- The last multiply of the scalar inner loop consumes twice the
    keyed input. The resulting doubled cube remains below 3p. -/
theorem double_cube {x : Nat} (hx : x < 9*P) :
    2*x < R ∧ reduce (x*x) < R ∧ reduce (reduce (x*x) * (2*x)) < 3*P := by
  obtain ⟨m, hm, hs⟩ := reduce_exact (x*x)
  obtain ⟨n, hn, ho⟩ := reduce_exact (reduce (x*x) * (2*x))
  have bound := Nat.mul_le_mul (Nat.le_of_lt hx) (Nat.le_of_lt hx)
  have second := Nat.mul_le_mul_left (reduce (x*x)) (show 2*x ≤ 18*P by omega)
  unfold R P at *
  omega

theorem double_mix {u v w2 k : Nat} (hu : u < 4*P)
    (hv : v < 8*P) (hw : w2 < 3*P)
    (hk : k < P) :
    2*(u+v)+w2 < R ∧ 2*u < 8*P ∧
    w2 ≤ u+k+4*P ∧ u+k+4*P-w2 < 9*P := by
  unfold R P at *
  omega

end Spec.Reduce

#print axioms Spec.Reduce.lower_exact
#print axioms Spec.Reduce.reduce_exact
#print axioms Spec.Reduce.reduce_unique
#print axioms Spec.Reduce.formula
#print axioms Spec.Reduce.unique_eq
#print axioms Spec.Reduce.out_eq
#print axioms Spec.Reduce.zero_iff
#print axioms Spec.Reduce.partial_mix
#print axioms Spec.Reduce.partial_bound
#print axioms Spec.Reduce.double_cube
#print axioms Spec.Reduce.double_mix
