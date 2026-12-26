import CairoVM.Builtins.Modulo.Arithmetic

/-!
The 32- and 64-bit schoolbook loops in src/natural.c compute the same
full product needed by CairoVM's modulo builtin. The statement is over
little-endian digits. Pointer bounds, input packing and the compiler are
outside this arithmetic model.
-/
namespace CNatural
open CairoVM.Builtin.Modulo

/-- The multiply, previous digit and incoming carry fit a double-width
    accumulator. Its next carry again fits one digit. -/
theorem mac_bound {B a b old carry : Nat}
    (ha : a < B) (hb : b < B) (ho : old < B) (hc : carry < B) :
    a*b + old + carry < B*B ∧ (a*b + old + carry) / B < B := by
  have pos : 0 < B := by omega
  have bound : a*b + old + carry < B*B := by
    cases B with
    | zero => omega
    | succ n =>
      have mul : a*b ≤ n*n := Nat.mul_le_mul (by omega) (by omega)
      rw [Nat.succ_mul, Nat.mul_succ]
      omega
  exact ⟨bound, (Nat.div_lt_iff_lt_mul pos).mpr bound⟩

def value (B : Nat) : List Nat → Nat
  | [] => 0
  | a :: as => a + B * value B as

theorem drop_high_zeros (B : Nat) (xs : List Nat) (n : Nat) :
    value B (xs ++ List.replicate n 0) = value B xs := by
  induction xs with
  | nil =>
    induction n with
    | zero => rfl
    | succ n ih =>
      simp only [List.nil_append, List.replicate_succ, value] at *
      simp [ih]
  | cons a as ih => simp [value, ih]

/-- The inner loop consumes the low digit of the previous row. The
    carry is stored in the first untouched cell. -/
def row (B a : Nat) : List Nat → List Nat → Nat → List Nat
  | [], _, carry => [carry]
  | b :: bs, old, carry =>
    let s := a*b + old.headD 0 + carry
    (s % B) :: row B a bs old.tail (s / B)

theorem row_length (B a : Nat) (bs old : List Nat) (carry : Nat) :
    (row B a bs old carry).length = bs.length + 1 := by
  induction bs generalizing old carry with
  | nil => rfl
  | cons b bs ih => simp [row, ih]

private theorem split (B : Nat) (xs : List Nat) :
    xs.headD 0 + B * value B xs.tail = value B xs := by
  cases xs <;> simp [value]

theorem row_value (B a : Nat) (bs old : List Nat) (carry : Nat)
    (width : old.length ≤ bs.length) :
    value B (row B a bs old carry) = a * value B bs + value B old + carry := by
  induction bs generalizing old carry with
  | nil =>
    have h : old = [] := by simpa using width
    simp [h, row, value]
  | cons b bs ih =>
    have h : old.tail.length ≤ bs.length := by simp at width; simp; omega
    simp only [row, value, ih _ _ h, Nat.mul_add]
    have h₁ := Nat.mod_add_div (a*b + old.headD 0 + carry) B
    have h₂ := split B old
    rw [Nat.mul_left_comm a B]
    omega

def rows (B : Nat) (bs : List Nat) : List Nat → List Nat → List Nat
  | [], old => old
  | a :: as, old =>
    let next := row B a bs old 0
    next.headD 0 :: rows B bs as next.tail

theorem rows_value (B : Nat) (as bs old : List Nat)
    (width : old.length ≤ bs.length) :
    value B (rows B bs as old) = value B as * value B bs + value B old := by
  induction as generalizing old with
  | nil => simp [rows, value]
  | cons a as ih =>
    have h : (row B a bs old 0).tail.length ≤ bs.length := by simp [row_length]
    simp only [rows, value, ih _ h, Nat.mul_add, Nat.add_mul, Nat.mul_assoc]
    have hv := row_value B a bs old 0 width
    have hs := split B (row B a bs old 0)
    omega

/-- Multiply after dropping any number of high zero digits on either
    operand. Both radix choices refine the same full multiplication. -/
theorem full (B : Nat) (as bs : List Nat) (m n : Nat) :
    value B (rows B bs as []) =
    Kind.full .mul (value B (as ++ List.replicate m 0))
                   (value B (bs ++ List.replicate n 0)) := by
  simp [rows_value, drop_high_zeros, Kind.full, value]

/-- A common top-word scale and a small leading estimate force a
    one-word quotient with at most one correction. -/
theorem trial_bound {u v A B Z : Nat}
    (hu : A*Z ≤ u) (hu' : u < (A+1)*Z)
    (hv : B*Z ≤ v) (hv' : v < (B+1)*Z)
    (hp : 0 < B) (hz : 0 < Z) (hs : A / B ≤ B) :
    A / B - 1 ≤ u / v ∧ u / v ≤ A / B := by
  have pos : 0 < v := lt_of_lt_of_le (Nat.mul_pos hp hz) hv
  let d := A / B
  constructor
  · refine (Nat.le_div_iff_mul_le pos).mpr ?_
    have bound : (d-1)*(B+1) ≤ d*B := by
      change d ≤ B at hs
      cases hd : d with
      | zero => simp
      | succ k =>
        rw [hd] at hs
        simp only [Nat.succ_sub_one, Nat.mul_succ, Nat.succ_mul]
        omega
    calc
      (d-1)*v ≤ (d-1)*((B+1)*Z) := Nat.mul_le_mul_left _ (le_of_lt hv')
      _ = (d-1)*(B+1)*Z := (Nat.mul_assoc ..).symm
      _ ≤ d*B*Z := Nat.mul_le_mul_right _ bound
      _ ≤ A*Z := Nat.mul_le_mul_right _ (Nat.div_mul_le_self A B)
      _ ≤ u := hu
  · refine Nat.le_of_lt_succ ((Nat.div_lt_iff_lt_mul pos).mpr ?_)
    have up : A < (d+1)*B := (Nat.div_lt_iff_lt_mul hp).mp (Nat.lt_succ_self d)
    calc
      u < (A+1)*Z := hu'
      _ ≤ (d+1)*B*Z := Nat.mul_le_mul_right _ up
      _ = (d+1)*(B*Z) := Nat.mul_assoc ..
      _ ≤ (d+1)*v := Nat.mul_le_mul_left _ hv

/-- Underflow of u - d*v distinguishes exactly the two possibilities.
    Adding v back after a borrow gives the true remainder. -/
theorem correct_trial {u v d : Nat} (hv : 0 < v)
    (h : d-1 ≤ u/v ∧ u/v ≤ d) :
    (if u < d*v then (d-1, u+v-d*v) else (d, u-d*v)) = (u/v, u%v) := by
  have rem : u/v*v + u%v = u := by
    rw [Nat.mul_comm, Nat.add_comm]
    exact Nat.mod_add_div ..
  split
  · rename_i lt
    have : u/v < d := (Nat.div_lt_iff_lt_mul hv).mpr lt
    have eq : d = u/v + 1 := by omega
    rw [eq, Nat.succ_mul]
    congr 1
    omega
  · rename_i ge
    have : d ≤ u/v := (Nat.le_div_iff_mul_le hv).mpr (le_of_not_gt ge)
    have eq : d = u/v := by omega
    rw [eq]
    congr 1
    omega

/-- One Euclidean step preserves the coefficient invariant and the
    one-row update x + q*y fits six 64-bit words, including when q=0. -/
theorem coefficient {u v n x y : Nat}
    (hv : 0 < v) (hn : n < limit) (hi : u*y + v*x = n) :
    v * (x + (u/v)*y) + (u%v)*y = n ∧ x + (u/v)*y < limit := by
  have eq : v * (x + (u/v)*y) + (u%v)*y = n := by
    rw [Nat.mul_add, ← Nat.mul_assoc, Nat.add_assoc, ← Nat.add_mul,
        Nat.add_comm (v*(u/v)), Nat.mod_add_div, Nat.add_comm]
    exact hi
  refine ⟨eq, ?_⟩
  have bound := Nat.mul_le_mul_right (x+(u/v)*y) (show 1 ≤ v from hv)
  rw [Nat.one_mul] at bound
  omega

/-- Each subtraction digit plus borrow. The outgoing carry stays ≤ d
    when the initial carry is zero, so even a final borrow fits a word.
    Chaining the identity over base-R digits gives the wrapped product
    difference plus its carry. -/
theorem sub_digit {R u v d c : Nat} (hu : u < R) (hv : v < R)
    (hd : d < R) (hc : c ≤ d) :
    let s := d*v + c
    let out := (u + R - s%R)%R
    let next := s/R + if u < s%R then 1 else 0
    next ≤ d ∧ u + R*next = out + d*v + c := by
  dsimp only
  let s := d*v + c
  have hR : 0 < R := by omega
  have bound : s ≤ d*R := by
    calc
      s ≤ d*v + d := Nat.add_le_add_left hc _
      _ = d*(v+1) := (Nat.mul_succ ..).symm
      _ ≤ d*R := Nat.mul_le_mul_left _ hv
  have split := Nat.mod_add_div s R
  have digit := Nat.mod_lt s hR
  by_cases h : u < s%R
  · rw [if_pos h, Nat.mul_succ, Nat.mod_eq_of_lt (show u + R - s%R < R by omega)]
    have less : s/R < d := (Nat.div_lt_iff_lt_mul hR).mpr (by
      by_contra ge
      have eq : s = d*R := by omega
      rw [eq, Nat.mul_mod_left] at h
      omega)
    unfold s at *
    omega
  · rw [if_neg h, Nat.add_zero, Nat.mod_eq_sub_mod (show R ≤ u + R - s%R by omega),
        Nat.mod_eq_of_lt (show u + R - s%R - R < R by omega)]
    have le : s/R ≤ d := Nat.le_of_lt_succ ((Nat.div_lt_iff_lt_mul hR).mpr (by
      rw [Nat.succ_mul]
      omega))
    unfold s at *
    omega

/-- A carry out of the last digit is exactly a borrow. The machine
    wraps at W = 2^384. On a borrow, adding v once yields the true
    remainder even through that wrap. -/
theorem borrow_test {u v d W out carry : Nat} (hv : 0 < v) (hv' : v < W)
    (ho : out < W)
    (h : d-1 ≤ u/v ∧ u/v ≤ d) (he : u + W*carry = out + d*v) :
    (if carry = 0 then (d, out) else (d-1, (out+v)%W)) = (u/v, u%v) := by
  have exactness := correct_trial hv h
  by_cases z : carry = 0
  · rw [z, Nat.mul_zero] at he
    rw [if_pos z]
    rw [if_neg (show ¬u < d*v by omega), show u - d*v = out by omega] at exactness
    exact exactness
  · have extra := Nat.mul_le_mul_left W (show 1 ≤ carry by omega)
    rw [Nat.mul_one] at extra
    rw [if_neg z]
    rw [if_pos (show u < d*v by omega)] at exactness
    have rem : u+v-d*v = u%v := congrArg Prod.snd exactness
    have pos := Nat.mod_lt u hv
    have lower : d*v ≤ u+v := by
      cases d with
      | zero => simp
      | succ k =>
        have hk : k*v ≤ u := (Nat.le_div_iff_mul_le hv).mp h.1
        rw [Nat.succ_mul]
        omega
    have one : carry = 1 := by
      by_contra many
      have twice := Nat.mul_le_mul_left W (show 2 ≤ carry by omega)
      rw [Nat.mul_two] at twice
      omega
    rw [one, Nat.mul_one] at he
    rw [show out+v = u%v + W by omega, Nat.add_mod_right,
        Nat.mod_eq_of_lt (show u%v < W by omega)]
    rw [rem] at exactness
    exact exactness

end CNatural
