import Std

/-! The native and portable PC 6 multiplication for the Cairo u64 division witness.
    CBMC checks both operand orders and aliases at the felt_mul interface
    against the two double-word columns in formal/source/product.c. -/
namespace CProduct

abbrev W : Nat := 2^64
abbrev Wide : Nat := W*W

/-- Decode the three 64-bit result limbs. Explicit truncation after each
    unsigned 128-bit operation gives the same behavior as the native C. -/
def columns (factor lo hi : Nat) : Nat :=
  let p := factor * lo % Wide
  let q := (factor * hi + p / W) % Wide
  p % W + W * (q % W + W * (q / W))

theorem column_bound {b x carry : Nat} (hb : b < W) (hx : x < W)
    (hc : carry < W) : b * x + carry < Wide := by
  have h := Nat.mul_le_mul (show b ≤ W-1 by omega) (show x ≤ W-1 by omega)
  unfold Wide
  unfold W at *
  omega

theorem exact_columns {b lo hi : Nat} (hb : b < W) (hl : lo < W) (hh : hi < W) :
    columns b lo hi = b * (lo + W * hi) := by
  have h := column_bound hb hl (show 0 < W by decide)
  have first : b*lo < Wide := by simpa using h
  have carry : b*lo / W < W := by
    exact (Nat.div_lt_iff_lt_mul (by decide : 0 < W)).mpr first
  have second := column_bound hb hh carry
  unfold columns
  simp only [Nat.mod_eq_of_lt first, Nat.mod_eq_of_lt second]
  rw [Nat.add_comm (_ % W) (W * (_ / W)), Nat.div_add_mod]
  rw [Nat.mul_add W, Nat.add_comm (W * (b*hi)), ← Nat.add_assoc,
    Nat.add_comm (_ % W), Nat.div_add_mod, Nat.mul_add b, Nat.mul_left_comm W]

/-- Every quotient reaching PC 6 has already passed the 128-bit check.
    A Cairo field reduction at this instruction leaves the product intact. -/
theorem reconstruction {b q : Nat} (hb : b < W) (hq : q < Wide) :
    columns b (q%W) (q/W) = (b*q) % (2^251 + 17*2^192 + 1) := by
  have h : q/W < W := (Nat.div_lt_iff_lt_mul (by decide : 0 < W)).mpr hq
  rw [exact_columns hb (Nat.mod_lt _ (by decide)) h, Nat.add_comm, Nat.div_add_mod]
  have upper := Nat.mul_le_mul (Nat.le_of_lt hb) (Nat.le_of_lt hq)
  exact (Nat.mod_eq_of_lt (Nat.lt_of_le_of_lt upper (by decide))).symm


/- Portable backend. Each double-width multiplication is implemented
   with 32-bit digits. CBMC models wrapping unsigned operations. The
   following digit and high-word bounds justify the natural-number
   intermediate values. The middle limb wraps deliberately. -/
abbrev B : Nat := 2^32

theorem digit_bound {x y c : Nat} (hx : x < B) (hy : y < B) (hc : c < B) :
    x*y+c < W ∧ (x*y+c)/B < B := by
  have h := Nat.mul_le_mul (show x ≤ B-1 by omega) (show y ≤ B-1 by omega)
  unfold B W at *
  omega

theorem pair_exact (x y : Nat) :
    let lo := x%B * (y%B)
    let c := x/B * (y%B) + lo/B
    let d := c%B + x%B * (y/B)
    let z := x/B * (y/B) + c/B + d/B
    lo%B + B * (d%B) + W*z = x*y := by
  dsimp only
  have expand : x*y = x%B * (y%B) + B * (x/B * (y%B)) +
      B * (x%B * (y/B)) + W * (x/B * (y/B)) := by
    have hx : x = x%B + B*(x/B) := (Nat.mod_add_div x B).symm
    have hy : y = y%B + B*(y/B) := (Nat.mod_add_div y B).symm
    conv => lhs; rw [hx, hy]
    unfold B W
    grind
  rw [expand]
  unfold W B
  omega

/-- A 32-bit multiplier streams four digits and one final carry. -/
theorem small_exact (x y b : Nat) :
    let t0 := x%B * b
    let t1 := x/B * b + t0/B
    let t2 := y%B * b + t1/B
    let t3 := y/B * b + t2/B
    t0%B + B*(t1%B) + W*(t2%B + B*(t3%B) + W*(t3/B)) = (x+W*y)*b := by
  dsimp only
  have expand (a : Nat) : a*b = a%B * b + B*(a/B * b) := by
    rw [← Nat.mul_assoc, ← Nat.add_mul, Nat.mod_add_div]
  rw [Nat.add_mul, Nat.mul_assoc, expand x, expand y]
  unfold W B
  omega

/-- The middle word wraps exactly when its unsigned value is less than
    the incoming carry. Combine two word products in either order. -/
theorem combine_exact (x y b l h u v : Nat)
    (first : l + W*h = x*b) (second : u + W*v = y*b)
    (hu : u < W) (hh : h < W) :
    let m := (u+h)%W
    l + W*(m + W*(v + if m < h then 1 else 0)) = (x + W*y)*b := by
  rw [Nat.add_mul, Nat.mul_assoc W, ← first, ← second]
  dsimp only
  split <;> unfold W at * <;> omega

/-- For two 64-bit operands, the high part of a word product and all
    partial sums of that upper word fit. The same argument applies to
    the final carry into limb 2 of a word-by-two-word product. -/
theorem high_fits (x y l h : Nat) (hx : x < W) (hy : y < W)
    (exactPair : l + W*h = x*y) : h + 1 < W := by
  have bound := Nat.mul_le_mul (show x ≤ W-1 by omega) (show y ≤ W-1 by omega)
  unfold W at *
  omega

def pair32 (x y : Nat) : Nat × Nat :=
  if x < B ∧ y < B then (x*y, 0) else
  let lo := x%B * (y%B)
  let c := x/B * (y%B) + lo/B
  let d := c%B + x%B * (y/B)
  (lo%B + B*(d%B), x/B * (y/B) + c/B + d/B)

theorem pair32_spec (x y : Nat) (hx : x < W) (hy : y < W) :
    (pair32 x y).1 + W*(pair32 x y).2 = x*y ∧
    (pair32 x y).1 < W ∧ (pair32 x y).2 < W := by
  have eq : (pair32 x y).1 + W*(pair32 x y).2 = x*y := by
    unfold pair32
    split
    · simp
    · exact pair_exact x y
  refine ⟨eq, ?_, Nat.lt_of_succ_lt (high_fits _ _ _ _ hx hy eq)⟩
  unfold pair32
  split
  · next h =>
      have ub := Nat.mul_le_mul (show x ≤ B-1 by omega) (show y ≤ B-1 by omega)
      simp only
      unfold W B at *
      omega
  · simp only
    unfold W B
    omega

/-- Decode the three output words of the portable checker. As in the C
    harness, the middle word in the last case is truncated *before* the
    carry comparison. -/
def portable (reverse : Bool) (x y b : Nat) : Nat :=
  if y = 0 then
    let p := if reverse then pair32 x b else pair32 b x
    p.1 + W*p.2
  else if b < 2 then
    if b = 0 then 0 else x + W*y
  else if b < B then
    let t0 := x%B * b
    let t1 := x/B * b + t0/B
    let t2 := y%B * b + t1/B
    let t3 := y/B * b + t2/B
    t0%B + B*(t1%B) + W*(t2%B + B*(t3%B) + W*(t3/B))
  else
    let p := pair32 x b
    let q := pair32 y b
    let m := (q.1+p.2)%W
    p.1 + W*(m + W*(q.2 + if m < p.2 then 1 else 0))

theorem portable_exact (reverse : Bool) (x y b : Nat)
    (hx : x < W) (hy : y < W) (hb : b < W) :
    portable reverse x y b = columns b x y := by
  rw [exact_columns hb hx hy, Nat.mul_comm b]
  unfold portable
  split
  · next h =>
      subst y
      cases reverse
      · simpa [Nat.mul_comm] using (pair32_spec b x hb hx).1
      · simpa using (pair32_spec x b hx hb).1
  split
  · split
    · next h => simp [h]
    · have h : b = 1 := by omega
      simp [h]
  split
  · exact small_exact x y b
  · obtain ⟨h1, _,hh⟩ := pair32_spec x b hx hb
    obtain ⟨h2, hu,_⟩ := pair32_spec y b hy hb
    exact combine_exact _ _ _ _ _ _ _ h1 h2 hu hh

#print axioms digit_bound
#print axioms pair32_spec
#print axioms portable_exact
#print axioms pair_exact
#print axioms small_exact
#print axioms combine_exact
#print axioms high_fits
#print axioms column_bound
#print axioms exact_columns
#print axioms reconstruction
end CProduct
