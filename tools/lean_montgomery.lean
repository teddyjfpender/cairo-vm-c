import CairoVM.Field
import Mathlib.Tactic.Ring

/-!
Word model for multiplication and squaring in src/residue.h, and
the canonical addition and subtraction in src/felt.c. The machine
primitives have their unsigned mathematical semantics. The compiler,
alias safety, register allocation and instruction encoding remain
outside the model.
-/
namespace CMontgomery
open CairoVM

abbrev R : Nat := 2^64
abbrev W : Nat := 2^256
abbrev Word := Fin R
abbrev Flag := Fin 2
abbrev H : Word := ⟨2^59 + 17, by decide⟩

def low (x : Nat) : Word := ⟨x%R, Nat.mod_lt _ (by decide)⟩
def bit (p : Prop) [Decidable p] : Flag := if p then 1 else 0

/-- ADC, ADCX and ADOX all take a single carry bit. -/
def adc (x y : Word) (c : Flag) : Word × Flag :=
  let s := x.val+y.val+c.val
  (low s, bit (R ≤ s))

theorem adc_eq (x y : Word) (c : Flag) :
    (adc x y c).1.val + R*(adc x y c).2.val = x.val+y.val+c.val := by
  have hx := x.isLt
  have hy := y.isLt
  have hc := c.isLt
  simp only [adc, low, bit]
  split <;> norm_num [R] at * <;> omega

/-- SBB with a zero minuend, including the initial NEG with no borrow. -/
def negB (x : Word) (b : Flag) : Word × Flag :=
  (low (R - (x.val+b.val)), bit (0 < x.val+b.val))

theorem negB_eq (x : Word) (b : Flag) :
    x.val + b.val + (negB x b).1.val = R*(negB x b).2.val := by
  have hx := x.isLt
  have hb := b.isLt
  simp only [negB, low, bit]
  split
  · rename_i pos
    rw [Nat.mod_eq_of_lt (show R - (x.val+b.val) < R by unfold R at *; omega)]
    change x.val + b.val + (R - (x.val + b.val)) = R*1
    rw [Nat.mul_one]
    omega
  · rename_i nz
    have h : x.val + b.val = 0 := by omega
    rw [h, Nat.sub_zero, Nat.mod_self]
    simp

/-- A double-width multiply-accumulate, with MULX as the zero-addend case. -/
def mac (x y old c : Word) : Word × Word :=
  let s := x.val*y.val + old.val + c.val
  (low s, low (s/R))

theorem mac_eq (x y old c : Word) :
    (mac x y old c).1.val + R*(mac x y old c).2.val =
      x.val*y.val + old.val + c.val := by
  have bound := Nat.mul_le_mul (show x.val ≤ R-1 by have := x.isLt; omega)
    (show y.val ≤ R-1 by have := y.isLt; omega)
  have hi : (x.val*y.val + old.val + c.val) / R < R := by
    have h₁ := old.isLt
    have h₂ := c.isLt
    unfold R at *
    omega
  simp only [mac, low, Nat.mod_eq_of_lt hi, Nat.mod_add_div]

def mulx (x y : Word) := mac x y 0 0

theorem mulx_eq (x y : Word) :
    (mulx x y).1.val + R*(mulx x y).2.val = x.val*y.val := by
  simpa [mulx] using mac_eq x y 0 0

structure Chains where
  hi : Word
  cf : Flag
  ofl : Flag

def Chains.total (s : Chains) := s.hi.val + s.cf.val + s.ofl.val

/-- The first ADX row needs no high carry chain, and the second
    reduction chain may start in column four instead of three. -/
theorem adc_idle (x : Word) : adc x 0 0 = (x,0) ∧ adc 0 x 0 = (x,0) := by
  have h := x.isLt
  have no := Nat.not_le.mpr h
  simp [adc, bit, low, no, Nat.mod_eq_of_lt h]

/-- The C sequence uses a test of the OR of preceding words for this
    bit, whereas the native NEG/SBB sequence propagates the flag. -/
theorem borrow_bit (x : Word) (b : Flag) :
    (negB x b).2.val = 0 ↔ x.val = 0 ∧ b.val = 0 := by
  simp only [negB, bit]
  split
  · change (1 : Nat) = 0 ↔ x.val = 0 ∧ b.val = 0
    omega
  · change (0 : Nat) = 0 ↔ x.val = 0 ∧ b.val = 0
    omega

/-- The last word in ADDROW is initially zero. If the combined carry
    fits (proved for complete rows below), ADOX and ADC leave no
    discarded bit. -/
theorem terminal (s : Chains) (fits : s.total < R) :
    let a := adc 0 s.hi s.ofl
    let b := adc a.1 0 s.cf
    b.1.val = s.total ∧ a.2.val + b.2.val = 0 := by
  have h := adc_eq 0 s.hi s.ofl
  have k := adc_eq (adc 0 s.hi s.ofl).1 0 s.cf
  simp only [Fin.val_zero, Chains.total] at h k fits ⊢
  unfold R at *
  omega

/-- ADDROW. ADOX of the preceding product's high half precedes ADCX
    of this product's low half in the same column. The missing first
    ADOX has both inputs zero. The first product row has all old words
    zero, so its OF chain stays zero. -/
def adx (a b old : Word) (s : Chains) : Word × Chains :=
  let p := mulx a b
  let u := adc old s.hi s.ofl
  let v := adc u.1 p.1 s.cf
  (v.1, ⟨p.2, v.2, u.2⟩)

theorem adx_eq (x y old : Word) (c : Chains) :
    (adx x y old c).1.val + R*(adx x y old c).2.total =
      x.val*y.val + old.val + c.total := by
  have p := mulx_eq x y
  have u := adc_eq old c.hi c.ofl
  have v := adc_eq (adc old c.hi c.ofl).1 (mulx x y).1 c.cf
  simp only [adx, Chains.total, Nat.mul_add]
  unfold R at *
  omega

def val : List Word → Nat
  | [] => 0
  | x :: xs => x.val + R * val xs

theorem val_lt (xs : List Word) : val xs < R^xs.length := by
  induction xs with
  | nil => simp [val]
  | cons x xs ih =>
    have h := x.isLt
    have hb := Nat.mul_le_mul_left R ih
    rw [Nat.mul_succ] at hb
    rw [val, List.length_cons, pow_succ' R]
    omega

private theorem head_tail (xs : List Word) :
    (xs.headD 0).val + R*val xs.tail = val xs := by
  cases xs <;> simp [val]

def row {S : Type} (step : Word → Word → Word → S → Word × S)
    (a : Word) : List Word → List Word → S → List Word × S
  | [], _, s => ([], s)
  | b :: bs, old, s =>
    let t := step a b (old.headD 0) s
    let rest := row step a bs old.tail t.2
    (t.1 :: rest.1, rest.2)

variable {S : Type} (step : Word → Word → Word → S → Word × S) (carry : S → Nat)

theorem row_length (a : Word) (bs old : List Word) (s : S) :
    (row step a bs old s).1.length = bs.length := by
  induction bs generalizing s old with
  | nil => rfl
  | cons b bs ih => simp [row, ih]

def StepOK : Prop := ∀ (x y old : Word) (s : S),
  (step x y old s).1.val + R*carry (step x y old s).2 =
    x.val*y.val + old.val + carry s

theorem row_value (ok : StepOK step carry) (a : Word) (bs old : List Word)
    (s : S) (width : old.length ≤ bs.length) :
    val (row step a bs old s).1 + R^bs.length * carry (row step a bs old s).2 =
      a.val * val bs + val old + carry s := by
  induction bs generalizing s old with
  | nil =>
    have : old = [] := by simpa using width
    simp [row, this, val]
  | cons b bs ih =>
    have h : old.tail.length ≤ bs.length := by simp at width; simp; omega
    have t := ok a b (old.headD 0) s
    have q := ih old.tail (step a b (old.headD 0) s).2 h
    have ht := head_tail old
    simp only [row, val, List.length_cons, pow_succ' R, Nat.mul_assoc,
      Nat.mul_add]
    rw [Nat.mul_left_comm a.val R]
    unfold R at *
    omega

private theorem append_value (xs : List Word) (x : Word) :
    val (xs ++ [x]) = val xs + R^xs.length * x.val := by
  induction xs with
  | nil => simp [val]
  | cons a xs ih =>
    simp only [List.cons_append, val, ih, List.length_cons, pow_succ' R]
    ring

def complete (a : Word) (bs old : List Word) (s : S) :=
  let r := row step a bs old s
  r.1 ++ [low (carry r.2)]

/-- The top output word includes both final carries for ADX. No bit
    can leave the row, since the old accumulator has just n digits. -/
theorem complete_value (ok : StepOK step carry) (a : Word) (bs old : List Word)
    (s : S) (init : carry s = 0) (width : old.length = bs.length) :
    val (complete step carry a bs old s) = a.val*val bs + val old := by
  have eq := row_value step carry ok a bs old s width.le
  rw [init, Nat.add_zero] at eq
  have bound : a.val*val bs + val old < R^bs.length * R := by
    have ho := val_lt old
    rw [width] at ho
    have h₁ := Nat.mul_le_mul_left a.val (val_lt bs).le
    have h₂ := Nat.mul_le_mul_right (R^bs.length) a.isLt
    rw [Nat.succ_mul, Nat.mul_comm R] at h₂
    omega
  have fit : carry (row step a bs old s).2 < R := by
    by_contra h
    have := Nat.mul_le_mul_left (R^bs.length) (le_of_not_gt h)
    omega
  unfold complete
  rw [append_value, row_length]
  simpa only [low, Nat.mod_eq_of_lt fit] using eq

def rows (s : S) (bs : List Word) : List Word → List Word → List Word
  | [], old => old
  | a :: as, old =>
    let next := complete step carry a bs old s
    next.headD 0 :: rows s bs as next.tail

theorem rows_spec (ok : StepOK step carry) (s : S) (init : carry s = 0)
    (as bs old : List Word) (width : old.length = bs.length) :
    (rows step carry s bs as old).length = as.length + bs.length ∧
    val (rows step carry s bs as old) = val as * val bs + val old := by
  induction as generalizing old with
  | nil => simp [rows, val, width]
  | cons a as ih =>
    have w : (complete step carry a bs old s).tail.length = bs.length := by
      simp [complete, row_length]
    obtain ⟨n, v⟩ := ih _ w
    have eq := complete_value step carry ok a bs old s init width
    have link := head_tail (complete step carry a bs old s)
    simp only [rows, List.length_cons, val, n, v]
    constructor
    · omega
    · rw [Nat.add_mul, Nat.mul_assoc, Nat.mul_add]
      omega

def cProduct (a b : List Word) :=
  rows mac Fin.val 0 b a (List.replicate b.length 0)
def adxProduct (a b : List Word) :=
  rows adx Chains.total ⟨0,0,0⟩ b a (List.replicate b.length 0)

private theorem zeros (n : Nat) : val (List.replicate n 0) = 0 := by
  induction n with
  | zero => rfl
  | succ n ih => simp [List.replicate_succ, val, ih]

theorem c_product (a b : List Word) :
    (cProduct a b).length = a.length + b.length ∧
    val (cProduct a b) = val a * val b := by
  simpa [cProduct, zeros] using rows_spec mac Fin.val mac_eq 0 rfl a b
    (List.replicate b.length 0) (by simp)

theorem adx_product (a b : List Word) :
    (adxProduct a b).length = a.length + b.length ∧
    val (adxProduct a b) = val a * val b := by
  simpa [adxProduct, zeros] using rows_spec adx Chains.total adx_eq ⟨0,0,0⟩ rfl a b
    (List.replicate b.length 0) (by simp)

/-- Fixed-width carry propagation, retaining the otherwise discarded
    bit so the theorem covers overflow at the top of the eight words. -/
def add : List Word → List Word → Flag → List Word × Flag
  | [], _, c => ([], c)
  | x :: xs, ys, c =>
    let t := adc x (ys.headD 0) c
    let rest := add xs ys.tail t.2
    (t.1 :: rest.1, rest.2)

theorem add_spec (xs ys : List Word) (c : Flag) (len : ys.length ≤ xs.length) :
    (add xs ys c).1.length = xs.length ∧
    val (add xs ys c).1 + R^xs.length * (add xs ys c).2.val =
      val xs + val ys + c.val := by
  induction xs generalizing ys c with
  | nil =>
    have : ys = [] := by simpa using len
    simp [add, val, this]
  | cons x xs ih =>
    have h : ys.tail.length ≤ xs.length := by simp at len; simp; omega
    obtain ⟨n, eq⟩ := ih _ (adc x (ys.headD 0) c).2 h
    have s := adc_eq x (ys.headD 0) c
    have hv := head_tail ys
    refine ⟨congrArg Nat.succ n, ?_⟩
    simp only [add, val, List.length_cons, pow_succ' R, Nat.mul_assoc]
    unfold R at *
    omega

abbrev Triple := Word × Word × Word
def digits (m : Triple) : List Word := [m.1, m.2.1, m.2.2]

def neg3 (x : List Word) : Triple × Flag :=
  let a := negB (x.headD 0) 0
  let b := negB (x.tail.headD 0) a.2
  let c := negB (x.tail.tail.headD 0) b.2
  ((a.1, b.1, c.1), c.2)

/-- NEG followed by two SBB instructions computes the cancellation
    digits. The last borrow enters column three. -/
theorem neg3_eq (x : List Word) :
    val x + val (digits (neg3 x).1) =
      R^3 * (val x.tail.tail.tail + (neg3 x).2.val) := by
  have a := negB_eq (x.headD 0) 0
  have b := negB_eq (x.tail.headD 0) (negB (x.headD 0) 0).2
  have c := negB_eq (x.tail.tail.headD 0)
    (negB (x.tail.headD 0) (negB (x.headD 0) 0).2).2
  have h₀ := head_tail x
  have h₁ := head_tail x.tail
  have h₂ := head_tail x.tail.tail
  simp only [digits, neg3, val]
  unfold R at *
  omega

def wideFlag (c : Flag) : Word := ⟨c.val, by have := c.isLt; unfold R; omega⟩

def cStage (xs : List Word) (m : Triple) (c : Flag) :=
  row mac H (digits m ++ [0,0]) xs (wideFlag c)
def cFinish (xs : List Word) (m : Word) (c : Flag) :=
  row mac H [0,0,m,0] xs (wideFlag c)

/-- The first ADX chain adds low0, high0, high1 and the borrow.
    The second starts one column later and adds low1, low2, high2.
    Its leading zero just leaves the first column untouched. -/
def adxStage (xs : List Word) (m : Triple) (c : Flag) : List Word × Nat :=
  let p := mulx m.1 H
  let q := mulx m.2.1 H
  let r := mulx m.2.2 H
  let a := add xs [p.1,p.2,q.2] c
  let b := add a.1 [0,q.1,r.1,r.2] 0
  (b.1, a.2.val + b.2.val)

def adxFinish (xs : List Word) (m : Word) (c : Flag) :=
  let p := mulx m H
  add xs [0,0,p.1,p.2] c

theorem c_stage (x : List Word) (m : Triple) (c : Flag) (len : x.length = 5) :
    (cStage x m c).1.length = 5 ∧
    val (cStage x m c).1 + R^5 * (cStage x m c).2.val =
      val x + H.val * val (digits m) + c.val := by
  have h := row_value mac Fin.val mac_eq H (digits m ++ [0,0]) x
    (wideFlag c) (by simp [digits, len])
  constructor
  · simp [cStage, row_length, digits]
  · simpa [cStage, digits, val, wideFlag, Nat.add_comm, Nat.add_left_comm,
      Nat.add_assoc] using h

theorem c_finish (x : List Word) (m : Word) (c : Flag) (len : x.length = 4) :
    val (cFinish x m c).1 + R^4 * (cFinish x m c).2.val =
      val x + H.val * R^2 * m.val + c.val := by
  have h := row_value mac Fin.val mac_eq H [0,0,m,0] x (wideFlag c) (by simp [len])
  simpa [cFinish, val, wideFlag, pow_two, Nat.mul_assoc, Nat.add_comm,
    Nat.add_left_comm, Nat.add_assoc] using h

theorem adx_stage (x : List Word) (m : Triple) (c : Flag) (len : x.length = 5) :
    (adxStage x m c).1.length = 5 ∧
    val (adxStage x m c).1 + R^5 * (adxStage x m c).2 =
      val x + H.val * val (digits m) + c.val := by
  obtain ⟨n, a⟩ := add_spec x
    [(mulx m.1 H).1, (mulx m.1 H).2, (mulx m.2.1 H).2] c (by simp [len])
  rw [len] at n a
  obtain ⟨k, b⟩ := add_spec (add x
    [(mulx m.1 H).1, (mulx m.1 H).2, (mulx m.2.1 H).2] c).1
    [0,(mulx m.2.1 H).1,(mulx m.2.2 H).1,(mulx m.2.2 H).2] 0 (by simp [n])
  rw [n] at k b
  have u := mulx_eq m.1 H
  have v := mulx_eq m.2.1 H
  have w := mulx_eq m.2.2 H
  refine ⟨k, ?_⟩
  simp only [adxStage, digits, val, Fin.val_zero] at a b ⊢
  unfold R H at *
  norm_num at *
  omega

theorem adx_finish (x : List Word) (m : Word) (c : Flag) (len : x.length = 4) :
    val (adxFinish x m c).1 + R^4 * (adxFinish x m c).2.val =
      val x + H.val * R^2 * m.val + c.val := by
  have h := (add_spec x [0,0,(mulx m H).1,(mulx m H).2] c (by simp [len])).2
  rw [len] at h
  have p := mulx_eq m H
  simp only [adxFinish, val, Fin.val_zero] at h ⊢
  unfold R H at *
  norm_num at *
  omega

structure Schedule where
  first : List Word → Triple → Flag → List Word × Nat
  last : List Word → Word → Flag → List Word × Nat
  first_ok : ∀ (x : List Word) (m : Triple) (c : Flag), x.length = 5 →
    (first x m c).1.length = 5 ∧
    val (first x m c).1 + R^5 * (first x m c).2 =
      val x + H.val * val (digits m) + c.val
  last_ok : ∀ (x : List Word) (m : Word) (c : Flag), x.length = 4 →
    (last x m c).1.length = 4 ∧
    val (last x m c).1 + R^4 * (last x m c).2 =
      val x + H.val * R^2 * m.val + c.val

def cSchedule : Schedule where
  first x m c := ((cStage x m c).1, (cStage x m c).2.val)
  last x m c := ((cFinish x m c).1, (cFinish x m c).2.val)
  first_ok := c_stage
  last_ok x m c hx := ⟨by simp [cFinish, row_length], c_finish x m c hx⟩

def adxSchedule : Schedule where
  first := adxStage
  last x m c := ((adxFinish x m c).1, (adxFinish x m c).2.val)
  first_ok := adx_stage
  last_ok x m c hx := by
    have h := (add_spec x [0,0,(mulx m H).1,(mulx m H).2] c (by simp [hx])).1
    exact ⟨h.trans hx, adx_finish x m c hx⟩

def reduce (ops : Schedule) (x : List Word) : List Word :=
  let n := neg3 x
  let a := ops.first x.tail.tail.tail n.1 n.2
  let t := negB (a.1.headD 0) 0
  (ops.last a.1.tail t.1 t.2).1

/-- Exact raw specification, including the four-word truncation even for
    inputs that exceed the field formulas' usual range. -/
def spec (x : Nat) :=
  ((x + feltModulus * ((x * (feltModulus-2)) % W)) / W) % W

/-- The two discarded top carries are explicit in this integer equation. -/
theorem trace_eq (ops : Schedule) (x : List Word) (len : x.length = 8) :
    (reduce ops x).length = 4 ∧
    ∃ m < W, ∃ lost : Nat, W*(val (reduce ops x) + W*lost) =
      val x + feltModulus*m := by
  let n := neg3 x
  let a := ops.first x.tail.tail.tail n.1 n.2
  let t := negB (a.1.headD 0) 0
  let f := ops.last a.1.tail t.1 t.2
  have en : val x + val (digits n.1) = R^3 * (val x.tail.tail.tail + n.2.val) :=
    neg3_eq x
  have ha : a.1.length = 5 ∧ val a.1 + R^5*a.2 =
      val x.tail.tail.tail + H.val*val (digits n.1) + n.2.val :=
    ops.first_ok _ _ _ (by simp [len])
  have hb : a.1.tail.length = 4 := by simp [ha.1]
  have ht : (a.1.headD 0).val + t.1.val = R*t.2.val := by
    simpa only [Fin.val_zero, Nat.add_zero] using negB_eq (a.1.headD 0) 0
  have hf : f.1.length = 4 ∧ val f.1 + R^4*f.2 =
      val a.1.tail + H.val*R^2*t.1.val + t.2.val := ops.last_ok _ _ _ hb
  refine ⟨hf.1, val (digits n.1) + R^3*t.1.val, ?_, a.2+f.2, ?_⟩
  · have low3 : val (digits n.1) < R^3 := val_lt (digits n.1)
    have high := t.1.isLt
    unfold R W at *
    omega
  · change W*(val f.1 + W*(a.2+f.2)) = _
    have link := head_tail a.1
    have ea := ha.2
    have ef := hf.2
    norm_num [R, W, H, feltModulus] at en ht link ea ef ⊢
    omega

/-- p*(p-2) = -1 mod 2^256. Thus the cancellation coefficient and
    the four stored words are uniquely determined by the input. -/
theorem reduce_spec (ops : Schedule) (x : List Word) (len : x.length = 8) :
    val (reduce ops x) = spec (val x) := by
  obtain ⟨n, m, hm, lost, eq⟩ := trace_eq ops x len
  let k := feltModulus-2
  let d := (feltModulus*k+1)/W
  have key : feltModulus*k + 1 = W*d := by unfold d k; decide
  have sum : val x*k + W*(m*d) =
      m + W*((val (reduce ops x)+W*lost)*k) := by
    calc
      _ = val x*k + m*(W*d) := by ring
      _ = m + (val x + feltModulus*m)*k := by rw [← key]; ring
      _ = _ := by rw [← eq]; ring
  have unique : val x*k % W = m := by
    have h := congrArg (fun z => z%W) sum
    simpa only [Nat.add_mul_mod_self_left, Nat.mod_eq_of_lt hm] using h
  have fit : val (reduce ops x) < W := by
    have h := val_lt (reduce ops x)
    rw [n] at h
    exact h
  unfold spec
  rw [unique, ← eq, Nat.mul_div_cancel_left _ (show 0 < W by decide),
      Nat.add_mul_mod_self_left, Nat.mod_eq_of_lt fit]

/-- End-to-end equality for all pairs of four-word inputs. -/
theorem both_products (a b : List Word) (ha : a.length = 4) (hb : b.length = 4) :
    val (reduce cSchedule (cProduct a b)) = spec (val a * val b) ∧
    val (reduce adxSchedule (adxProduct a b)) = spec (val a * val b) := by
  obtain ⟨nc, ec⟩ := c_product a b
  obtain ⟨na, ea⟩ := adx_product a b
  rw [ha, hb] at nc na
  rw [reduce_spec cSchedule _ nc, reduce_spec adxSchedule _ na, ec, ea]
  exact ⟨rfl,rfl⟩

/-- For the bounded products used by the field formulas neither top
    carry is lost. Multiplying the result by the Montgomery radix
    recovers the product in CairoVM's canonical field. -/
theorem field (ops : Schedule) (x : List Word) (len : x.length = 8)
    (safe : val x ≤ W*(W-feltModulus)) :
    Felt.ofNat (W * val (reduce ops x)) = Felt.ofNat (val x) := by
  obtain ⟨_, m, hm, lost, eq⟩ := trace_eq ops x len
  have none : lost = 0 := by
    unfold W feltModulus at *
    omega
  rw [none, Nat.mul_zero, Nat.add_zero] at eq
  rw [eq]
  apply Fin.ext
  simp [Felt.ofNat, Nat.add_mul_mod_self_left]

theorem felt_product (a b : List Word) (ha : a.length = 4) (hb : b.length = 4)
    (safe : val a * val b ≤ W*(W-feltModulus)) :
    Felt.ofNat (W * val (reduce cSchedule (cProduct a b))) =
      Felt.mul (Felt.ofNat (val a)) (Felt.ofNat (val b)) ∧
    Felt.ofNat (W * val (reduce adxSchedule (adxProduct a b))) =
      Felt.mul (Felt.ofNat (val a)) (Felt.ofNat (val b)) := by
  have mul : Felt.ofNat (val a * val b) =
      Felt.mul (Felt.ofNat (val a)) (Felt.ofNat (val b)) := by
    have h : Felt.toZMod (Felt.ofNat (val a * val b)) =
        Felt.toZMod (Felt.mul (Felt.ofNat (val a)) (Felt.ofNat (val b))) := by simp
    simpa only [Felt.fromZMod_toZMod] using congrArg Felt.fromZMod h
  obtain ⟨n, eq⟩ := c_product a b
  rw [ha, hb] at n
  have f := field cSchedule _ n (by rw [eq]; exact safe)
  rw [eq, mul] at f
  obtain ⟨c, d⟩ := both_products a b ha hb
  exact ⟨f, by rw [d, ← c]; exact f⟩


/-!
The dedicated square uses fewer products. First form the six cross
terms in three rows of widths 3, 2 and 1. Each new row begins two
columns to the left. Then double the cross terms and add the diagonals.
-/

private def prepend2 (xs tail : List Word) :=
  xs.headD 0 :: xs.tail.headD 0 :: tail

private theorem prepend2_eq (x y : List Word) :
    val (prepend2 x y) + R^2 * val x.tail.tail = val x + R^2 * val y := by
  have a := head_tail x
  have b := head_tail x.tail
  simp only [prepend2, val]
  unfold R at *
  omega

def cross (s : S) (a b c d : Word) :=
  let x := complete step carry a [b,c,d] [0,0,0] s
  let y := complete step carry b [c,d] x.tail.tail s
  let z := complete step carry c [d] y.tail.tail s
  prepend2 x (prepend2 y z)

theorem cross_value (ok : StepOK step carry) (s : S) (init : carry s = 0)
    (a b c d : Word) :
    (cross step carry s a b c d).length = 6 ∧
    val (cross step carry s a b c d) =
      a.val * val [b,c,d] + R^2 * (b.val * val [c,d]) + R^4 * (c.val * val [d]) := by
  let x := complete step carry a [b,c,d] [0,0,0] s
  let y := complete step carry b [c,d] x.tail.tail s
  let z := complete step carry c [d] y.tail.tail s
  have nx : x.length = 4 := by simp [x, complete, row_length]
  have ny : y.length = 3 := by simp [y, complete, row_length]
  have nz : z.length = 2 := by simp [z, complete, row_length]
  have u : val x = a.val * val [b,c,d] + val [0,0,0] :=
    complete_value step carry ok a _ _ s init rfl
  have v : val y = b.val * val [c,d] + val x.tail.tail :=
    complete_value step carry ok b _ _ s init (by simp [nx])
  have w : val z = c.val * val [d] + val y.tail.tail :=
    complete_value step carry ok c _ _ s init (by simp [ny])
  have p := prepend2_eq x (prepend2 y z)
  have q := prepend2_eq y z
  rw [show val [0,0,0] = 0 by rfl, Nat.add_zero] at u
  change (prepend2 x (prepend2 y z)).length = 6 ∧ val (prepend2 x (prepend2 y z)) = _
  refine ⟨by simp [prepend2, nz], ?_⟩
  unfold R at *
  omega

def diag (a b c d : Word) : List Word :=
  [(mulx a a).1,(mulx a a).2,(mulx b b).1,(mulx b b).2,
   (mulx c c).1,(mulx c c).2,(mulx d d).1,(mulx d d).2]

theorem diag_value (a b c d : Word) :
    val (diag a b c d) = a.val*a.val + R^2*(b.val*b.val) +
      R^4*(c.val*c.val) + R^6*(d.val*d.val) := by
  have u := mulx_eq a a
  have v := mulx_eq b b
  have w := mulx_eq c c
  have t := mulx_eq d d
  simp only [diag, val]
  unfold R at *
  omega

/-- ADCX doubles, ADOX adds the square words. Since neither chain
    consumes the other's carry the two operations are modeled in order.
    The zero at column 0 corresponds to starting the double in column 1. -/
def square (s : S) (a b c d : Word) :=
  let xs := 0 :: (cross step carry s a b c d ++ [0])
  let double := add xs xs 0
  (add double.1 (diag a b c d) 0).1

theorem square_value (ok : StepOK step carry) (s : S) (init : carry s = 0)
    (a b c d : Word) :
    (square step carry s a b c d).length = 8 ∧
    val (square step carry s a b c d) = val [a,b,c,d] * val [a,b,c,d] := by
  let xs := 0 :: (cross step carry s a b c d ++ [0])
  let t := add xs xs 0
  let u := add t.1 (diag a b c d) 0
  obtain ⟨n, eq⟩ := cross_value step carry ok s init a b c d
  have len : xs.length = 8 := by simp [xs, n]
  have hi : val xs = R * val (cross step carry s a b c d) := by
    simp [xs, val, append_value]
  have identity : val xs + val xs + val (diag a b c d) = val [a,b,c,d] * val [a,b,c,d] := by
    rw [hi, eq, diag_value]
    simp only [val]
    ring
  have first : t.1.length = 8 ∧ val t.1 + R^8*t.2.val = val xs + val xs := by
    simpa only [len, Fin.val_zero, Nat.add_zero] using add_spec xs xs 0 (by rfl)
  have last : u.1.length = 8 ∧ val u.1 + R^8*u.2.val = val t.1 + val (diag a b c d) := by
    simpa only [first.1, Fin.val_zero, Nat.add_zero] using
      add_spec t.1 (diag a b c d) 0 (by simp [first.1, diag])
  have bound : val [a,b,c,d] < R^4 := val_lt _
  have lt : val [a,b,c,d] * val [a,b,c,d] < R^8 :=
    Nat.mul_self_lt_mul_self bound
  have h := first.2
  have k := last.2
  change u.1.length = 8 ∧ val u.1 = _
  refine ⟨last.1, ?_⟩
  unfold R at *
  omega

theorem both_squares (a b c d : Word) :
    val (reduce cSchedule (square mac Fin.val 0 a b c d)) =
      spec (val [a,b,c,d] * val [a,b,c,d]) ∧
    val (reduce adxSchedule (square adx Chains.total ⟨0,0,0⟩ a b c d)) =
      spec (val [a,b,c,d] * val [a,b,c,d]) := by
  obtain ⟨nc, ec⟩ := square_value mac Fin.val mac_eq 0 rfl a b c d
  obtain ⟨na, ea⟩ := square_value adx Chains.total adx_eq ⟨0,0,0⟩ rfl a b c d
  rw [reduce_spec cSchedule _ nc, reduce_spec adxSchedule _ na, ec, ea]
  exact ⟨rfl, rfl⟩

/-- The C square doubles using a left shift ORed with the preceding
    high bit. The shifted low word is even, so this OR is addition.
    ADCX produces the same word and passes on exactly the high bit. -/
theorem double_digit (x : Word) (c : Flag) :
    (adc x x c).1.val = (2*x.val)%R + c.val ∧
    (adc x x c).2.val = x.val / 2^63 := by
  have h := adc_eq x x c
  have a := (adc x x c).1.isLt
  have b := x.isLt
  have k := c.isLt
  unfold R at *
  omega

/-- A pair of C MAC/ADC columns, including the implicit final t7
    truncation, equals adding the two separate MULX halves with carry.
    This connects the fused C diagonal to the second chain of square. -/
theorem diagonal_pair (x lo hi : Word) (c : Flag) :
    let p := mulx x x
    let a := adc lo p.1 c
    let b := adc hi p.2 a.2
    let u := mac x x lo (wideFlag c)
    let v := mac x 0 hi u.2
    u.1 = a.1 ∧ v.1 = b.1 ∧ v.2.val = b.2.val := by
  let p := mulx x x
  let a := adc lo p.1 c
  let b := adc hi p.2 a.2
  let u := mac x x lo (wideFlag c)
  let v := mac x 0 hi u.2
  have eq : p.1.val + R*p.2.val = x.val*x.val := mulx_eq x x
  have ea : a.1.val + R*a.2.val = lo.val + p.1.val + c.val := adc_eq lo p.1 c
  have eb : b.1.val + R*b.2.val = hi.val + p.2.val + a.2.val := adc_eq hi p.2 a.2
  have eu : u.1.val + R*u.2.val = x.val*x.val + lo.val + c.val :=
    mac_eq x x lo (wideFlag c)
  have ev : v.1.val + R*v.2.val = hi.val + u.2.val := by
    simpa only [Fin.val_zero, Nat.mul_zero, Nat.zero_add] using mac_eq x 0 hi u.2
  have ha := a.1.isLt
  have hb := b.1.isLt
  have hu := u.1.isLt
  have hv := v.1.isLt
  change u.1 = a.1 ∧ v.1 = b.1 ∧ v.2.val = b.2.val
  unfold R at *
  refine ⟨Fin.ext ?_, Fin.ext ?_, ?_⟩ <;> omega

/-!
The canonical felt_add and felt_sub paths in src/felt.c use one chain
to compute the intermediate sum or difference and another for correction.
The raw high-word arithmetic takes the low word of ADC/SBB.
-/

/-- Portable comparisons in cvm_add_word agree with ADC. -/
theorem portable_adc (x y : Word) (c : Flag) :
    let s := low (x.val + y.val)
    let d := low (s.val + c.val)
    (d, bit (s.val < x.val ∨ d.val < s.val)) = adc x y c := by
  have a := x.isLt
  have b := y.isLt
  have k := c.isLt
  apply Prod.ext <;> apply Fin.ext
  · simp only [low, adc]
    unfold R at *
    omega
  · simp only [low, adc, bit]
    split <;> split <;> norm_num [R] at * <;> omega

/-- Portable borrow predicate in cvm_sub_word. -/
def sbb (x y : Word) (c : Flag) : Word × Flag :=
  let d := low (x.val + R - y.val)
  (low (d.val + R - c.val), bit (x.val < y.val ∨ d.val < c.val))

theorem sbb_eq (x y : Word) (c : Flag) :
    x.val + R*(sbb x y c).2.val = (sbb x y c).1.val + y.val + c.val := by
  have a := x.isLt
  have b := y.isLt
  have k := c.isLt
  simp only [low, sbb, bit]
  split <;> norm_num [R] at * <;> omega

def sub : List Word → List Word → Flag → List Word × Flag
  | [], _, c => ([], c)
  | x :: xs, ys, c =>
    let t := sbb x (ys.headD 0) c
    let rest := sub xs ys.tail t.2
    (t.1 :: rest.1, rest.2)

theorem sub_spec (xs ys : List Word) (c : Flag) (len : ys.length ≤ xs.length) :
    (sub xs ys c).1.length = xs.length ∧
    val xs + R^xs.length * (sub xs ys c).2.val =
      val (sub xs ys c).1 + val ys + c.val := by
  induction xs generalizing ys c with
  | nil =>
    have : ys = [] := by simpa using len
    simp [sub, val, this]
  | cons x xs ih =>
    have h : ys.tail.length ≤ xs.length := by simp at len; simp; omega
    obtain ⟨n, eq⟩ := ih _ (sbb x (ys.headD 0) c).2 h
    have s := sbb_eq x (ys.headD 0) c
    have hv := head_tail ys
    refine ⟨congrArg Nat.succ n, ?_⟩
    simp only [sub, val, List.length_cons, pow_succ' R, Nat.mul_assoc]
    unfold R at *
    omega

def correction (xs : List Word) (f : Word → Word → Word → Word → Prop)
    [∀ a b c d, Decidable (f a b c d)] : List Word :=
  match xs with
  | [a,b,c,d] => if f a b c d then [1,0,0,H] else [0,0,0,0]
  | _ => []

def plusP (xs : List Word) :=
  correction xs fun _ _ _ h => h.val / 2^63 = 1

def minusP (xs : List Word) :=
  correction xs fun x y z h =>
    H.val + (if x.val = 0 ∧ y.val = 0 ∧ z.val = 0 then 1 else 0) ≤ h.val

private theorem four (xs : List Word) (n : xs.length = 4) :
    ∃ a b c d, xs = [a,b,c,d] := by
  cases xs with | nil => simp at n | cons a xs =>
    cases xs with | nil => simp at n | cons b xs =>
      cases xs with | nil => simp at n | cons c xs =>
        cases xs with | nil => simp at n | cons d xs =>
          cases xs with
          | nil => exact ⟨a,b,c,d,rfl⟩
          | cons => simp at n

theorem plusP_eq (xs : List Word) (n : xs.length = 4) :
    (plusP xs).length = 4 ∧
    val (plusP xs) = if 2^255 ≤ val xs then feltModulus else 0 := by
  obtain ⟨x,y,z,h,rfl⟩ := four xs n
  have a := x.isLt
  have b := y.isLt
  have c := z.isLt
  have d := h.isLt
  have test : h.val / 2^63 = 1 ↔ 2^255 ≤ val [x,y,z,h] := by
    simp only [val]
    unfold R at *
    omega
  simp only [plusP, correction, test]
  split <;> exact ⟨rfl,rfl⟩

theorem minusP_eq (xs : List Word) (n : xs.length = 4) :
    (minusP xs).length = 4 ∧
    val (minusP xs) = if feltModulus ≤ val xs then feltModulus else 0 := by
  obtain ⟨x,y,z,h,rfl⟩ := four xs n
  have a := x.isLt
  have b := y.isLt
  have c := z.isLt
  have test :
      H.val + (if x.val = 0 ∧ y.val = 0 ∧ z.val = 0 then 1 else 0) ≤ h.val ↔
      feltModulus ≤ val [x,y,z,h] := by
    rw [show H.val = 2^59+17 by rfl]
    simp only [val]
    unfold R feltModulus at *
    split <;> omega
  simp only [minusP, correction, test]
  split <;> exact ⟨rfl,rfl⟩

def feltAdd (xs ys : List Word) :=
  let s := (add xs ys 0).1
  (sub s (minusP s) 0).1

def feltSub (xs ys : List Word) :=
  let d := (sub xs ys 0).1
  (add d (plusP d) 0).1

theorem felt_add (xs ys : List Word) (a b : Felt)
    (nx : xs.length = 4) (ny : ys.length = 4)
    (ax : val xs = a.val) (by' : val ys = b.val) :
    val (feltAdd xs ys) = (Felt.add a b).val := by
  let s := add xs ys 0
  have a₁ := a.isLt
  have b₁ := b.isLt
  obtain ⟨n, eq⟩ := add_spec xs ys 0 (by simp [nx, ny])
  rw [nx] at n eq
  rw [ax, by', Fin.val_zero, Nat.add_zero] at eq
  have sum : val s.1 = a.val + b.val := by
    change val s.1 + R^4 * s.2.val = _ at eq
    unfold R feltModulus at *
    omega
  obtain ⟨m, hm⟩ := minusP_eq s.1 n
  obtain ⟨r, hr⟩ := sub_spec s.1 (minusP s.1) 0 (le_of_eq (m.trans n.symm))
  have fit := val_lt (sub s.1 (minusP s.1) 0).1
  change s.1.length = 4 at n
  rw [r, n] at fit
  rw [n, hm, sum, Fin.val_zero, Nat.add_zero] at hr
  change val (sub s.1 (minusP s.1) 0).1 = _
  by_cases h : a.val+b.val < feltModulus
  · rw [if_neg (Nat.not_le.mpr h)] at hr
    simp only [Felt.add, dif_pos h]
    unfold R feltModulus at *
    omega
  · rw [if_pos (le_of_not_gt h)] at hr
    simp only [Felt.add, dif_neg h]
    unfold R feltModulus at *
    omega

theorem felt_sub (xs ys : List Word) (a b : Felt)
    (nx : xs.length = 4) (ny : ys.length = 4)
    (ax : val xs = a.val) (by' : val ys = b.val) :
    val (feltSub xs ys) = (Felt.sub a b).val := by
  let d := sub xs ys 0
  have a₁ := a.isLt
  have b₁ := b.isLt
  obtain ⟨n, eq⟩ := sub_spec xs ys 0 (by simp [nx, ny])
  rw [nx] at n eq
  rw [ax, by', Fin.val_zero, Nat.add_zero] at eq
  change d.1.length = 4 at n
  change a.val + R^4*d.2.val = val d.1 + b.val at eq
  have small := val_lt d.1
  rw [n] at small
  obtain ⟨m, hm⟩ := plusP_eq d.1 n
  obtain ⟨r, hr⟩ := add_spec d.1 (plusP d.1) 0 (le_of_eq (m.trans n.symm))
  have fit := val_lt (add d.1 (plusP d.1) 0).1
  rw [r, n] at fit
  rw [n, hm, Fin.val_zero, Nat.add_zero] at hr
  change val (add d.1 (plusP d.1) 0).1 = (feltModulus - b.val + a.val)%feltModulus
  by_cases h : b.val ≤ a.val
  · rw [Nat.mod_eq_sub_mod (show feltModulus ≤ feltModulus-b.val+a.val by omega),
        Nat.mod_eq_of_lt (show feltModulus-b.val+a.val-feltModulus < feltModulus by omega)]
    unfold R feltModulus at *
    rw [if_neg (show ¬2^255 ≤ val d.1 by omega)] at hr
    omega
  · rw [Nat.mod_eq_of_lt (show feltModulus-b.val+a.val < feltModulus by omega)]
    unfold R feltModulus at *
    rw [if_pos (show 2^255 ≤ val d.1 by omega)] at hr
    omega

/-!
The field boundary uses the literal little-endian radix square from
src/residue.h. All intermediate residues are below 2p. Thus neither
the initial conversions, the product, nor the final conversion loses
a high carry.
-/

def squareRadix : List Word :=
  [0xfffffd737e000401,0x00000001330fffff,0xffffffffff6f8000,0x07ffd4ab5e008810]

def one : List Word := [1,0,0,0]

def Bounded (x : List Word) := x.length = 4 ∧ val x < 2*feltModulus

theorem radix_literal :
    Bounded squareRadix ∧ val squareRadix = W*W % feltModulus := by
  unfold Bounded
  decide

abbrev F := ZMod feltModulus

private theorem nonzero : (W : F) ≠ 0 := by
  intro h
  have nz : W % feltModulus ≠ 0 := by decide
  apply nz
  exact congrArg Fin.val (show Felt.ofNat W = 0 from h)

private theorem mul_bound {a b : Nat} (ha : a < 2*feltModulus) (hb : b < 2*feltModulus) :
    a*b ≤ W*(W-feltModulus) ∧ a*b < W*feltModulus := by
  have := Nat.mul_le_mul ha.le hb.le
  unfold W feltModulus at *
  omega

def KernelOK (g : List Word → List Word → List Word) : Prop :=
  ∀ x y, Bounded x → Bounded y → Bounded (g x y) ∧
    (W : F) * val (g x y) = (val x : F) * val y

def kernel (ops : Schedule) (prod : List Word → List Word → List Word)
    (x y : List Word) := reduce ops (prod x y)

/-- Multiplying two values below 2p stays in the same range, and
    consumes one factor of the Montgomery scale. -/
theorem kernel_ok (ops : Schedule) (prod : List Word → List Word → List Word)
    (ok : ∀ x y, (prod x y).length = x.length + y.length ∧
      val (prod x y) = val x * val y) :
    KernelOK (kernel ops prod) := by
  intro x y hx hy
  obtain ⟨len, e⟩ := ok x y
  rw [hx.1, hy.1] at len
  obtain ⟨a,b⟩ := mul_bound hx.2 hy.2
  rw [← e] at a b
  obtain ⟨n,m,hm,lost,eq⟩ := trace_eq ops _ len
  refine ⟨⟨n, ?_⟩, ?_⟩
  · unfold kernel
    unfold W feltModulus at *
    omega
  · have h := field ops _ len a
    rw [e] at h
    simpa only [kernel, Felt.toZMod_ofNat, Nat.cast_mul] using congrArg Felt.toZMod h

def feIn (g : List Word → List Word → List Word) (x : List Word) :=
  g x squareRadix

def feOut (g : List Word → List Word → List Word) (x : List Word) :=
  let z := g x one
  (sub z (minusP z) 0).1

/-- This is precisely the correction used by fe_unique: if the raw
    value fails felt_valid, subtract the four-word constant p. -/
theorem unique (x : List Word) (hx : Bounded x) :
    val (sub x (minusP x) 0).1 = (Felt.ofNat (val x)).val := by
  obtain ⟨n, bound⟩ := hx
  obtain ⟨m, hm⟩ := minusP_eq x n
  obtain ⟨r, hr⟩ := sub_spec x (minusP x) 0 (le_of_eq (m.trans n.symm))
  have fit := val_lt (sub x (minusP x) 0).1
  rw [r, n] at fit
  rw [n, hm, Fin.val_zero, Nat.add_zero] at hr
  change val (sub x (minusP x) 0).1 = val x % feltModulus
  by_cases h : val x < feltModulus
  · rw [Nat.mod_eq_of_lt h]
    rw [if_neg (Nat.not_le.mpr h)] at hr
    unfold R feltModulus at *
    omega
  · rw [Nat.mod_eq_sub_mod (le_of_not_gt h),
        Nat.mod_eq_of_lt (show val x - feltModulus < feltModulus by omega)]
    rw [if_pos (le_of_not_gt h)] at hr
    unfold R feltModulus at *
    omega

theorem fe_in (g : List Word → List Word → List Word) (ok : KernelOK g)
    (x : List Word) (hx : Bounded x) :
    Bounded (feIn g x) ∧ (val (feIn g x) : F) = W * (val x : F) := by
  obtain ⟨n,e⟩ := ok _ _ hx radix_literal.1
  have h : (val squareRadix : F) = (W : F)*W := by
    have k : Felt.ofNat (val squareRadix) = Felt.ofNat (W*W) := by
      apply Fin.ext
      change val squareRadix % feltModulus = W*W % feltModulus
      rw [radix_literal.2, Nat.mod_mod]
    simpa only [Felt.toZMod_ofNat, Nat.cast_mul] using congrArg Felt.toZMod k
  refine ⟨n, mul_left_cancel₀ nonzero ?_⟩
  unfold feIn
  rw [e, h]
  ring

theorem fe_out (g : List Word → List Word → List Word) (ok : KernelOK g)
    (x : List Word) (hx : Bounded x) (a : Felt)
    (scaled : (val x : F) = W * Felt.toZMod a) :
    val (feOut g x) = a.val := by
  have h : Bounded one := by unfold Bounded; decide
  obtain ⟨n,e⟩ := ok _ _ hx h
  rw [scaled, show val one = 1 by rfl, Nat.cast_one, mul_one] at e
  have z : (val (g x one) : F) = Felt.toZMod a := mul_left_cancel₀ nonzero e
  have eq : Felt.ofNat (val (g x one)) = a := z
  change val (sub (g x one) (minusP (g x one)) 0).1 = a.val
  rw [unique _ n, eq]

def roundtrip (g : List Word → List Word → List Word) (x y : List Word) :=
  feOut g (g (feIn g x) (feIn g y))

theorem canonical_product (g : List Word → List Word → List Word) (ok : KernelOK g)
    (x y : List Word) (hx : Bounded x) (hy : Bounded y) :
    val (roundtrip g x y) = (Felt.mul (Felt.ofNat (val x)) (Felt.ofNat (val y))).val := by
  obtain ⟨a,u⟩ := fe_in g ok x hx
  obtain ⟨b,v⟩ := fe_in g ok y hy
  obtain ⟨c,w⟩ := ok _ _ a b
  apply fe_out g ok _ c
  apply mul_left_cancel₀ nonzero
  rw [w,u,v,Felt.toZMod_mul,Felt.toZMod_ofNat,Felt.toZMod_ofNat]
  ring

/-- For either word schedule, converting two canonical inputs, multiplying
    in the private representation and converting back returns exactly
    CairoVM.Felt.mul, including the final canonical representative. -/
theorem both_canonical (x y : List Word) (a b : Felt)
    (nx : x.length = 4) (ny : y.length = 4)
    (ax : val x = a.val) (by' : val y = b.val) :
    val (roundtrip (kernel cSchedule cProduct) x y) = (Felt.mul a b).val ∧
    val (roundtrip (kernel adxSchedule adxProduct) x y) = (Felt.mul a b).val := by
  have hx : Bounded x := ⟨nx, by rw [ax]; have := a.isLt; omega⟩
  have hy : Bounded y := ⟨ny, by rw [by']; have := b.isLt; omega⟩
  have ha : Felt.ofNat (val x) = a := by rw [ax]; exact Fin.ext (Nat.mod_eq_of_lt a.isLt)
  have hb : Felt.ofNat (val y) = b := by rw [by']; exact Fin.ext (Nat.mod_eq_of_lt b.isLt)
  rw [canonical_product _ (kernel_ok _ _ c_product) x y hx hy,
      canonical_product _ (kernel_ok _ _ adx_product) x y hx hy, ha, hb]
  exact ⟨rfl,rfl⟩

private theorem val_injective (xs ys : List Word)
    (len : xs.length = ys.length) (eq : val xs = val ys) : xs = ys := by
  induction xs generalizing ys with
  | nil => cases ys with | nil => rfl | cons => simp at len
  | cons x xs ih =>
    cases ys with
    | nil => simp at len
    | cons y ys =>
      simp only [List.length_cons, Nat.succ.injEq] at len
      simp only [val] at eq
      have hx := x.isLt
      have hy := y.isLt
      unfold R at *
      exact congrArg₂ List.cons (Fin.ext (by omega)) (ih ys len (by omega))

def dedicated (ops : Schedule) (s : S) (xs : List Word) :=
  match xs with
  | [a,b,c,d] => reduce ops (square step carry s a b c d)
  | _ => []

/-- The dedicated square and equal-operand multiplication even produce
    identical raw words, before the final canonical reduction. -/
theorem square_eq (x : List Word) (n : x.length = 4) :
    dedicated mac Fin.val cSchedule 0 x = kernel cSchedule cProduct x x ∧
    dedicated adx Chains.total adxSchedule ⟨0,0,0⟩ x = kernel adxSchedule adxProduct x x := by
  obtain ⟨a,b,c,d,rfl⟩ := four x n
  obtain ⟨c₁,a₁⟩ := both_squares a b c d
  obtain ⟨c₂,a₂⟩ := both_products _ _ n n
  have nc := (square_value mac Fin.val mac_eq 0 rfl a b c d).1
  have na := (square_value adx Chains.total adx_eq ⟨0,0,0⟩ rfl a b c d).1
  have mc := (c_product [a,b,c,d] [a,b,c,d]).1
  have ma := (adx_product [a,b,c,d] [a,b,c,d]).1
  constructor
  · exact val_injective _ _ ((trace_eq cSchedule _ nc).1.trans
      (trace_eq cSchedule _ mc).1.symm) (c₁.trans c₂.symm)
  · exact val_injective _ _ ((trace_eq adxSchedule _ na).1.trans
      (trace_eq adxSchedule _ ma).1.symm) (a₁.trans a₂.symm)

theorem both_canonical_squares (x : List Word) (a : Felt)
    (n : x.length = 4) (ax : val x = a.val) :
    let c := kernel cSchedule cProduct
    let ad := kernel adxSchedule adxProduct
    val (feOut c (dedicated mac Fin.val cSchedule 0 (feIn c x))) = (Felt.mul a a).val ∧
    val (feOut ad (dedicated adx Chains.total adxSchedule ⟨0,0,0⟩ (feIn ad x))) =
      (Felt.mul a a).val := by
  have hx : Bounded x := ⟨n, by rw [ax]; have := a.isLt; omega⟩
  have c := (fe_in _ (kernel_ok cSchedule _ c_product) x hx).1.1
  have ad := (fe_in _ (kernel_ok adxSchedule _ adx_product) x hx).1.1
  dsimp only
  rw [(square_eq _ c).1, (square_eq _ ad).2]
  exact both_canonical x x a a n n ax ax

end CMontgomery
