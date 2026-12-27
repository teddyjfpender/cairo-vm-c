/-! The field of the Cairo machine, by definition.

Source: L. Goldberg, S. Papini, M. Riabzev, "Cairo, a Turing-complete
STARK-friendly CPU architecture", and the Starknet documentation, which fixes
the prime 2^251 + 17*2^192 + 1. That this number is prime is proven here, so
no theorem below has to assume it.

A division by zero has no value. One inversion may serve many divisions, and
the last part says when. -/
namespace Spec.Field
open Lean.Grind

def P : Nat := 2^251 + 17*2^192 + 1

abbrev Fp := Fin P

instance : NeZero P := ⟨by decide⟩

/-- A power by repeated squaring, for exponents below 2^fuel. -/
def powMod (m : Nat) : Nat → Nat → Nat → Nat
  | 0, _, _ => 1 % m
  | fuel+1, a, e =>
    let half := powMod m fuel (a*a % m) (e/2)
    if e % 2 = 1 then a*half % m else half

theorem powMod_eq (m : Nat) : ∀ fuel a e, e < 2^fuel → powMod m fuel a e = a^e % m := by
  intro fuel
  induction fuel with
  | zero => intro a e h; simp [powMod, show e = 0 by simpa using h]
  | succ n ih =>
    intro a e h
    have half : e/2 < 2^n := by rw [Nat.pow_succ] at h; omega
    have two : (a*a)^(e/2) = a^(2*(e/2)) := by rw [Nat.pow_mul, Nat.pow_two]
    simp only [powMod, ih _ _ half, ← Nat.pow_mod, two]
    split
    · next odd =>
      rw [← Nat.mul_mod_mod, Nat.mod_mod, Nat.mul_mod_mod]
      congr 1
      rw [Nat.mul_comm, ← Nat.pow_succ]
      congr 1; omega
    · next even => congr 2; omega

/-! ### The modulus is prime -/

def Prime (q : Nat) : Prop := 2 ≤ q ∧ ∀ d, d ∣ q → d = 1 ∨ d = q

theorem Prime.dvd_mul {q a b : Nat} (h : Prime q) (d : q ∣ a*b) : q ∣ a ∨ q ∣ b := by
  rcases h.2 _ (Nat.gcd_dvd_left q a) with g | g
  · exact .inr ((by have := Nat.dvd_gcd (Nat.dvd_mul_right q b) d; rwa [Nat.gcd_mul_right, g, Nat.one_mul] at this))
  · exact .inl (g ▸ Nat.gcd_dvd_right q a)

private theorem fill : ∀ {l r : List Nat}, l.Nodup → (∀ x ∈ l, x ∈ r) → r.length ≤ l.length → l.Perm r := by
  intro l
  induction l with
  | nil => intro r _ _ len; rw [List.eq_nil_of_length_eq_zero (Nat.le_zero.mp len)]
  | cons a t ih =>
    intro r nd sub len
    have ⟨out, nd⟩ := List.nodup_cons.mp nd
    have ha : a ∈ r := sub a (List.mem_cons_self ..)
    refine ((ih nd ?_ ?_).cons a).trans (List.perm_cons_erase ha).symm
    · intro x hx
      exact (List.mem_erase_of_ne (fun e => out (by rw [← e]; exact hx))).mpr (sub x (List.mem_cons_of_mem _ hx))
    · rw [List.length_erase_of_mem ha]; simp at len; omega

private theorem residues {q a : Nat} (h : Prime q) (ha : ¬ q ∣ a) :
    ((List.range' 1 (q-1)).map (fun i => a*i % q)).Perm (List.range' 1 (q-1)) := by
  have hq := h.1
  have low : ∀ i ∈ List.range' 1 (q-1), 0 < i ∧ i < q := by
    intro i hi; simp [List.mem_range'_1] at hi; omega
  have inj : ∀ i, i < q → ∀ j, j < q → i ≤ j → a*i % q = a*j % q → i = j := by
    intro i _ j hj le e
    have d : q ∣ a*(j-i) := by
      rw [Nat.mul_sub]; exact Nat.dvd_of_mod_eq_zero (Nat.sub_mod_eq_zero_of_mod_eq e.symm)
    rcases h.dvd_mul d with d | d
    · exact absurd d ha
    · by_cases z : j - i = 0
      · omega
      · have := Nat.le_of_dvd (by omega) d; omega
  have nodup : ((List.range' 1 (q-1)).map (fun i => a*i % q)).Nodup := by
    rw [List.Nodup, List.pairwise_map]
    refine List.Pairwise.imp_of_mem ?_ (List.nodup_range' (s := 1) (n := q-1))
    intro i j hi hj ne e
    rcases Nat.le_total i j with le | le
    · exact ne (inj i (low i hi).2 j (low j hj).2 le e)
    · exact ne (inj j (low j hj).2 i (low i hi).2 le e.symm).symm
  have sub : ∀ x ∈ (List.range' 1 (q-1)).map (fun i => a*i % q), x ∈ List.range' 1 (q-1) := by
    intro x hx
    obtain ⟨i, hi, rfl⟩ := List.mem_map.mp hx
    have lt := Nat.mod_lt (a*i) (show q > 0 by omega)
    have pos : a*i % q ≠ 0 := by
      intro z
      rcases h.dvd_mul (Nat.dvd_of_mod_eq_zero z) with d | d
      · exact ha d
      · have := Nat.le_of_dvd (low i hi).1 d; have := (low i hi).2; omega
    simp [List.mem_range'_1]; omega
  exact fill nodup sub (by simp)

private def product (l : List Nat) : Nat := l.foldr (· * ·) 1

/-- Fermat's little theorem. -/
theorem fermat {q a : Nat} (h : Prime q) (ha : ¬ q ∣ a) : a^(q-1) % q = 1 := by
  have scale : ∀ l : List Nat, product (l.map (fun i => a*i % q)) % q = a^l.length * product l % q := by
    intro l
    induction l with
    | nil => rfl
    | cons i t ih =>
      simp only [product, List.map_cons, List.foldr_cons, List.length_cons] at ih ⊢
      rw [Nat.mul_mod, ih, ← Nat.mul_mod, Nat.mod_mul_mod, Nat.pow_succ]
      congr 1; ac_rfl
  have free : ∀ l : List Nat, (∀ i ∈ l, 0 < i ∧ i < q) → ¬ q ∣ product l := by
    intro l
    induction l with
    | nil => intro _ d; have := Nat.le_of_dvd (by decide) d; have := h.1; simp [product] at *; omega
    | cons i t ih =>
      intro low d
      rcases h.dvd_mul (show q ∣ i * product t from d) with d | d
      · have := Nat.le_of_dvd (low i (List.mem_cons_self ..)).1 d
        have := (low i (List.mem_cons_self ..)).2; omega
      · exact ih (fun j hj => low j (List.mem_cons_of_mem _ hj)) d
  have same : product ((List.range' 1 (q-1)).map (fun i => a*i % q)) = product (List.range' 1 (q-1)) :=
    (residues h ha).foldr_eq' (fun _ _ _ _ _ => by ac_rfl) 1
  have e := scale (List.range' 1 (q-1))
  rw [same, List.length_range'] at e
  have pos : 0 < a^(q-1) := Nat.pow_pos (Nat.pos_of_ne_zero fun z => ha (z ▸ Nat.dvd_zero q))
  have d : q ∣ (a^(q-1) - 1) * product (List.range' 1 (q-1)) := by
    rw [Nat.sub_mul, Nat.one_mul]
    exact Nat.dvd_of_mod_eq_zero (Nat.sub_mod_eq_zero_of_mod_eq e.symm)
  rcases h.dvd_mul d with d | d
  · obtain ⟨k, hk⟩ := d
    have : a^(q-1) = 1 + q*k := by omega
    rw [this, Nat.add_mul_mod_self_left, Nat.mod_eq_of_lt h.1]
  · refine absurd d (free _ fun i hi => ?_)
    simp [List.mem_range'_1] at hi; omega

private theorem divisor : ∀ n, 2 ≤ n → ∃ q, Prime q ∧ q ∣ n := by
  intro n
  induction n using Nat.strongRecOn with
  | ind n ih =>
    intro h
    by_cases p : Prime n
    · exact ⟨n, p, Nat.dvd_refl n⟩
    · have ⟨d, dn, d1, dne⟩ : ∃ d, d ∣ n ∧ d ≠ 1 ∧ d ≠ n := by
        simp only [Prime, h, true_and, Classical.not_forall, _root_.not_or, _root_.exists_prop] at p
        obtain ⟨d, dn, a, b⟩ := p; exact ⟨d, dn, a, b⟩
      have le := Nat.le_of_dvd (by omega) dn
      have pos : d ≠ 0 := fun z => by rw [z, Nat.zero_dvd] at dn; omega
      obtain ⟨q, hq, qd⟩ := ih d (by omega) (by omega)
      exact ⟨q, hq, Nat.dvd_trans qd dn⟩

/-- An element whose 2^n-th power is -1 has an order divisible by 2^(n+1). -/
private theorem order (q : Nat) (hq : 2 < q) : ∀ n x m, q ∣ x^(2^n) + 1 → x^m % q = 1 → 2^(n+1) ∣ m := by
  have even : ∀ n x m, q ∣ x^(2^n) + 1 → x^m % q = 1 → m % 2 = 0 := by
    intro n x m neg one
    refine (Nat.mod_two_eq_zero_or_one m).resolve_right fun odd => ?_
    -- s = x^(2^n) is -1, so its odd power is -1, but it is also 1.
    have full : (x^(2^n))^m % q = 1 := by
      rw [← Nat.pow_mul, Nat.mul_comm, Nat.pow_mul, Nat.pow_mod, one, Nat.one_pow, Nat.mod_eq_of_lt (by omega)]
    have square : (x^(2^n))^2 % q = 1 := by
      obtain ⟨k, hk⟩ := neg
      have : (x^(2^n))^2 + 2 * (q*k) = q*k*(q*k) + 1 := by rw [← hk]; grind
      have := congrArg (· % q) this
      simp only [show 2*(q*k) = q*(2*k) by ac_rfl, Nat.add_mul_mod_self_left,
        Nat.mul_assoc q k, Nat.mul_add_mod] at this
      rwa [Nat.mod_eq_of_lt (show 1 < q by omega)] at this
    have : (x^(2^n))^m = ((x^(2^n))^2)^(m/2) * x^(2^n) := by
      rw [← Nat.pow_mul _ 2, ← Nat.pow_succ]; congr 1; omega
    rw [this, Nat.mul_mod, Nat.pow_mod, square, Nat.one_pow, Nat.mod_eq_of_lt (show 1 < q by omega),
      Nat.one_mul, Nat.mod_mod] at full
    have := Nat.mod_eq_zero_of_dvd neg
    rw [Nat.add_mod, full, Nat.mod_eq_of_lt (show 1 < q by omega), Nat.mod_eq_of_lt hq] at this
    omega
  intro n
  induction n with
  | zero => intro x m neg one; exact Nat.dvd_of_mod_eq_zero (even 0 x m neg one)
  | succ n ih =>
    intro x m neg one
    have := even _ x m neg one
    have split : m = 2*(m/2) := by omega
    have := ih (x^2) (m/2) (by rwa [← Nat.pow_mul, ← Nat.pow_succ'])
      (by rwa [← Nat.pow_mul, ← split])
    rw [split, Nat.pow_succ 2 (n+1), Nat.mul_comm 2]
    exact Nat.mul_dvd_mul_right this 2

private theorem minus_one {x k n : Nat} (h : x^(k*n) % P = P-1) : P ∣ (x^k)^n + 1 := by
  refine Nat.dvd_of_mod_eq_zero ?_
  rw [← Nat.pow_mul, Nat.add_mod, h]; decide +kernel

/-- The odd part of P-1. Irreducible, and the exponent
2^n below has a name, so that nothing tries to write these powers out. -/
@[irreducible] private def odd : Nat := (P-1)/2^192

private theorem witness {n : Nat} (hn : n = 191) : P ∣ (3^odd)^(2^n) + 1 := by
  apply minus_one
  rw [hn]
  rw [← powMod_eq P 252 3 _ (by unfold odd; decide +kernel)]
  unfold odd; decide +kernel

private theorem large {x q n : Nat} (hn : n = 191) (w : P ∣ x^(2^n) + 1) (hq : Prime q) (d : q ∣ P) : 2^192 < q := by
  have two : q ≠ 2 := fun e => absurd (e ▸ d) (by decide +kernel)
  have := hq.1
  have neg := Nat.dvd_trans d w
  have free : ¬ q ∣ x := by
    intro z
    have up : q ∣ x^(2^n) := Nat.dvd_trans z (by
      have := Nat.pow_dvd_pow x (Nat.two_pow_pos n); rwa [Nat.pow_one] at this)
    have := Nat.le_of_dvd (by decide) ((Nat.dvd_add_iff_right up).mpr neg); omega
  have := Nat.le_of_dvd (by omega) (order q (by omega) n x _ neg (fermat hq free))
  rw [hn] at this; omega

private theorem proth {n : Nat} (hn : n = 191) : Prime P := by
  refine ⟨by decide, fun d dP => ?_⟩
  obtain ⟨e, he⟩ := dP
  by_cases d1 : d = 1
  · exact .inl d1
  by_cases e1 : e = 1
  · exact .inr (by rw [he, e1, Nat.mul_one])
  have pos : P ≠ 0 := by decide
  have d0 : d ≠ 0 := fun z => pos (by rw [he, z, Nat.zero_mul])
  have e0 : e ≠ 0 := fun z => pos (by rw [he, z, Nat.mul_zero])
  obtain ⟨q, hq, qd⟩ := divisor d (by omega)
  obtain ⟨r, hr, re⟩ := divisor e (by omega)
  have a := large hn (witness hn) hq (Nat.dvd_trans qd ⟨e, he⟩)
  have b := large hn (witness hn) hr (Nat.dvd_trans re ⟨d, by rw [he, Nat.mul_comm]⟩)
  have a := Nat.le_trans a (Nat.le_of_dvd (by omega) qd)
  have b := Nat.le_trans b (Nat.le_of_dvd (by omega) re)
  have := Nat.mul_le_mul a b
  rw [← he] at this
  exact absurd this (by decide +kernel)

/-- Proth's test with the witness 3. -/
theorem prime : Prime P := proth rfl

/-! ### Division -/

def pow (a : Fp) (e : Nat) : Fp := ⟨powMod P 252 a.val e % P, Nat.mod_lt _ (by decide)⟩

/-- a^(P-2), which is the inverse of any a other than zero. -/
def inverse (a : Fp) : Fp := pow a (P-2)

/-- A quotient is the number that gives a when multiplied by b. There is none
for b = 0, and a VM has to refuse it. -/
def divide (a b : Fp) : Option Fp := if b = 0 then none else some (a * inverse b)

theorem mul_inverse {a : Fp} (h : a ≠ 0) : a * inverse a = 1 := by
  have small : ¬ P ∣ a.val := fun d => by
    have pos : a.val ≠ 0 := fun z => h (Fin.ext z)
    have := Nat.le_of_dvd (by omega) d; have := a.isLt; omega
  apply Fin.ext
  have e : (inverse a).val = a.val^(P-2) % P := by
    simp only [inverse, pow]; rw [powMod_eq _ _ _ _ (by decide +kernel), Nat.mod_mod]
  rw [Fin.val_mul, e, Nat.mul_mod_mod, Nat.mul_comm, ← Nat.pow_succ]
  exact fermat prime small

theorem inverse_inverse (a : Fp) : inverse (inverse a) = a := by
  by_cases z : a = 0
  · rw [z]; decide +kernel
  · have one := mul_inverse z
    have other : inverse a ≠ 0 := fun h => by
      rw [h, Semiring.mul_zero] at one; exact absurd one (by decide)
    have two := mul_inverse other
    grind

instance : Field Fp where
  inv := inverse
  div a b := a * inverse b
  zpow := ⟨fun a n => match n with
    | .ofNat n => a^n
    | .negSucc n => inverse (a^(n+1))⟩
  div_eq_mul_inv _ _ := rfl
  zero_ne_one := by decide
  inv_zero := by decide +kernel
  mul_inv_cancel := mul_inverse
  zpow_zero _ := rfl
  zpow_succ _ _ := rfl
  zpow_neg a n := by
    match n with
    | .ofNat 0 => exact (by decide +kernel : (1 : Fp) = inverse 1)
    | .ofNat (n+1) => rfl
    | .negSucc n => exact (inverse_inverse (a^(n+1))).symm

theorem no_zero_divisors {a b : Fp} (h : a * b = 0) : a = 0 ∨ b = 0 := by
  by_cases z : a = 0
  · exact .inl z
  · right; have := mul_inverse z; grind

/-- A product shows that one of its factors was zero, so many tests for zero
can be one test at the end. Every factor has to be in it, also those of steps
that did not use theirs. -/
theorem product_zero (l : List Fp) : l.foldr (· * ·) 1 = 0 ↔ (0 : Fp) ∈ l := by
  induction l with
  | nil => exact ⟨fun h => absurd h (by decide), fun h => nomatch h⟩
  | cons a t ih =>
    rw [List.foldr_cons, List.mem_cons, ← ih]
    constructor
    · intro h; exact (no_zero_divisors h).imp Eq.symm id
    · rintro (h | h)
      · rw [← h, Semiring.zero_mul]
      · rw [h, Semiring.mul_zero]

/-- To check a quotient, however it was found, multiply it back. -/
theorem divide_iff {a b q : Fp} : divide a b = some q ↔ b ≠ 0 ∧ q * b = a := by
  unfold divide
  split
  · next z => simp [z]
  · next z =>
    have := mul_inverse z
    simp only [Option.some.injEq, ne_eq, z, not_false_eq_true, true_and]
    constructor <;> intro h <;> grind

/-! ### One inversion for many divisions -/

/-- The inverses of `before` and of each number in the list, with a single
inversion at the end of the list and three multiplications for each number. -/
def share (before : Fp) : List Fp → Fp × List Fp
  | [] => (inverse before, [])
  | b :: rest =>
    let (all, done) := share (before * b) rest
    (all * b, all * before :: done)

theorem inverse_mul (a b : Fp) : inverse (a * b) = inverse a * inverse b := by
  by_cases ha : a = 0
  · subst ha; rw [Semiring.zero_mul, show inverse 0 = 0 by decide +kernel, Semiring.zero_mul]
  by_cases hb : b = 0
  · subst hb; rw [Semiring.mul_zero, show inverse 0 = 0 by decide +kernel, Semiring.mul_zero]
  have := mul_inverse ha; have := mul_inverse hb
  have := mul_inverse (fun h => (no_zero_divisors h).elim ha hb : a * b ≠ 0)
  grind

/-- Without a zero, sharing gives exactly the separate inverses. -/
theorem share_eq (l : List Fp) : ∀ before, before ≠ 0 → (∀ b ∈ l, b ≠ 0) →
    share before l = (inverse before, l.map inverse) := by
  induction l with
  | nil => intro _ _ _; rfl
  | cons b rest ih =>
    intro before h nz
    have hb := nz b (List.mem_cons_self ..)
    simp only [share, ih (before * b) (fun z => (no_zero_divisors z).elim h hb)
      (fun x hx => nz x (List.mem_cons_of_mem _ hx)), inverse_mul, List.map_cons]
    have := mul_inverse h; have := mul_inverse hb
    rw [show inverse before * inverse b * b = inverse before by grind,
      show inverse before * inverse b * before = inverse b by grind]

/-- One zero turns every shared inverse into zero, without any other sign. The
divisions that were possible come out wrong too, not only the impossible one. -/
theorem share_zero (l : List Fp) : ∀ before, before = 0 ∨ 0 ∈ l →
    share before l = (0, l.map fun _ => 0) := by
  have zero : inverse 0 = 0 := by decide +kernel
  induction l with
  | nil => intro b h; simp only [share, List.map_nil]; rw [h.resolve_right (by simp), zero]
  | cons b rest ih =>
    intro before h
    have : before * b = 0 ∨ 0 ∈ rest := by
      rcases h with h | h
      · left; grind
      · rcases List.mem_cons.mp h with h | h
        · left; grind
        · exact .inr h
    simp only [share, ih _ this, List.map_cons, Semiring.zero_mul]

def nonzero (b : Fp) : Fp := if b = 0 then 1 else b

/-- The safe form: a zero is taken out before the product and refused alone. -/
def divideAll (l : List (Fp × Fp)) : List (Option Fp) :=
  let inverses := (share 1 (l.map fun x => nonzero x.2)).2
  l.zipWith (fun (a, b) i => if b = 0 then none else some (a * i)) inverses

theorem divideAll_eq (l : List (Fp × Fp)) : divideAll l = l.map fun (a, b) => divide a b := by
  have ne : ∀ b, nonzero b ≠ 0 := by
    intro b; unfold nonzero; split
    · decide
    · assumption
  have all : ∀ b ∈ l.map (fun x => nonzero x.2), b ≠ 0 := by
    intro b hb
    obtain ⟨x, _, e⟩ := List.mem_map.mp hb
    rw [← e]; exact ne x.2
  unfold divideAll
  rw [share_eq _ 1 (by decide) all]
  simp only [List.map_map]
  clear all
  induction l with
  | nil => rfl
  | cons x rest ih =>
    simp only [List.map_cons, List.zipWith_cons_cons, ih, Function.comp_apply, List.cons.injEq, and_true]
    unfold divide nonzero
    split <;> rfl

end Spec.Field

#print axioms Spec.Field.powMod_eq
#print axioms Spec.Field.prime
#print axioms Spec.Field.mul_inverse
#print axioms Spec.Field.product_zero
#print axioms Spec.Field.divide_iff
#print axioms Spec.Field.share_eq
#print axioms Spec.Field.share_zero
#print axioms Spec.Field.divideAll_eq
