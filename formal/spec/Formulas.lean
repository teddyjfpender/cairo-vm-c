import formal.spec.Reduce
import formal.spec.Curve

/-! The point formulas of the EC and Pedersen helpers, as worked examples.

A point is kept as X, Y, Z and ZZ = Z^2 and stands for (X/Z^2, Y/Z^3), so that
adding needs no inversion. Each formula gets two facts of its own:
- `..._bounds`: from the bounds that hold between steps no step wraps, and the
  same bounds hold again. Found by evaluation.
- `..._point`: the field elements it computes stand for the sum of the points.
Together with `Spec.Reduce.formula` they say that any number of steps on words
gives the point of the definition. A new formula needs the same two facts. -/
namespace Spec.Formulas
open Lean.Grind Spec.Field Spec.Curve Spec.Reduce

/-! ### Registers 0 to 3 hold X, Y, Z, ZZ, and 4 and 5 the affine point to add -/

def gap : List Op := [.mul 6 4 3, .sub 6 6 0 2]        -- h = xq ZZ - X

/-- `gap` and `join` of src/jacobian.h, line by line. -/
def join : List Op := gap ++ [
  .mul 7 5 2, .mul 7 7 3, .sub 7 7 1 4,                -- r = yq Z ZZ - Y
  .mul 8 6 6, .mul 9 8 6, .mul 10 0 8, .mul 2 2 6,     -- h^2, h^3, v = X h^2, Z
  .mul 11 7 7, .add 0 10 10, .add 0 0 9, .sub 0 11 0 5, .tidy 0 0,
  .sub 11 10 0 2, .mul 11 11 7, .mul 9 1 9, .sub 1 11 9 2,
  .mul 3 2 2]

/-- `jacobian_twice` of src/jacobian.h for one point, line by line. -/
def twice : List Op := [
  .mul 4 1 1, .add 9 1 1, .add 5 4 4, .add 5 5 5, .mul 5 0 5,   -- s = X (4 Y^2)
  .mul 7 0 0, .add 6 7 7, .add 6 6 7, .mul 7 3 3, .add 6 6 7,   -- m = 3 X^2 + ZZ^2
  .mul 2 9 2, .mul 3 2 2,
  .mul 7 6 6, .add 8 5 5, .sub 0 7 8 3, .tidy 0 0,
  .sub 8 5 0 2, .mul 7 6 8,
  .mul 8 4 4, .add 8 8 8, .add 8 8 8, .add 8 8 8, .sub 1 7 8 9, .tidy 1 1]

/-- X below 2P, Y below 4P, Z below 2P, ZZ below 1.2P, the added point below 2P. -/
def between : Registers Nat
  | 0 => 2 * P
  | 1 => 4 * P
  | 2 => 2 * P
  | 3 => 12 * P / 10
  | 4 => 2 * P
  | 5 => 2 * P
  | _ => 1

/-- The formula passes the check, and the bounds hold again after it. -/
def keeps (f : List Op) : Bool := match check f between with
  | some c => (List.range 4).all fun i => c i ≤ between i
  | none => false

theorem join_bounds : keeps join = true := by decide +kernel
theorem twice_bounds : keeps twice = true := by decide +kernel

/-! ### What they compute -/

/-- The registers stand for the finite point p. -/
def Stands (f : Registers Fp) (p : Point) : Prop :=
  f 2 ≠ 0 ∧ f 3 = f 2 * f 2 ∧ ∃ x y, p = .affine x y ∧ f 0 = x * f 3 ∧ f 1 = y * (f 2 * f 3)

private theorem cancel {a d i : Fp} (h : d * i = 1) : a = a * i * d := by
  rw [Semiring.mul_assoc, CommSemiring.mul_comm i, h, Semiring.mul_one]

private theorem joined_x {F : Type} [CommRing F] {x y z u w l : F} (h : w - y = l * (u - x)) :
    (w * z * (z * z) - y * (z * (z * z))) * (w * z * (z * z) - y * (z * (z * z))) -
        (x * (z * z) * ((u * (z * z) - x * (z * z)) * (u * (z * z) - x * (z * z))) +
            x * (z * z) * ((u * (z * z) - x * (z * z)) * (u * (z * z) - x * (z * z))) +
          (u * (z * z) - x * (z * z)) * (u * (z * z) - x * (z * z)) * (u * (z * z) - x * (z * z))) =
      (l * l - x - u) * (z * (u * (z * z) - x * (z * z)) * (z * (u * (z * z) - x * (z * z)))) := by
  have : w = l * (u - x) + y := by rw [← h]; grind
  subst this; clear h; grind

private theorem joined_y {F : Type} [CommRing F] {x y z u w l X : F} (h : w - y = l * (u - x))
    (hX : X = (l * l - x - u) * (z * (u * (z * z) - x * (z * z)) * (z * (u * (z * z) - x * (z * z))))) :
    (x * (z * z) * ((u * (z * z) - x * (z * z)) * (u * (z * z) - x * (z * z))) - X) *
        (w * z * (z * z) - y * (z * (z * z))) -
      y * (z * (z * z)) * ((u * (z * z) - x * (z * z)) * (u * (z * z) - x * (z * z)) * (u * (z * z) - x * (z * z))) =
      (l * (x - (l * l - x - u)) - y) * (z * (u * (z * z) - x * (z * z)) *
        (z * (u * (z * z) - x * (z * z)) * (z * (u * (z * z) - x * (z * z))))) := by
  have : w = l * (u - x) + y := by rw [← h]; grind
  subst this hX; clear h; grind

private theorem doubled_x {F : Type} [CommRing F] {x y z l m : F} (h : m = l * (2 * y))
    (hm : m = 3 * x * x + 1) (s M : F) (hs : s = x * (z * z) * (y * (z * (z * z)) * (y * (z * (z * z)))))
    (hM : M = x * (z * z) * (x * (z * z)) + x * (z * z) * (x * (z * z)) + x * (z * z) * (x * (z * z)) + z * z * (z * z)) :
    M * M - (s + s + (s + s) + (s + s + (s + s))) =
      (l * l - x - x) * ((y * (z * (z * z)) * z + y * (z * (z * z)) * z) * (y * (z * (z * z)) * z + y * (z * (z * z)) * z)) := by
  have : M = l * (2 * y) * (z * z * (z * z)) := by rw [← h, hm, hM]; clear h hm hs hM; grind
  subst hs; rw [this]; clear h hm hM this; grind

private theorem doubled_y {F : Type} [CommRing F] {x y z l m X : F} (h : m = l * (2 * y))
    (hm : m = 3 * x * x + 1) (s M Y : F) (hs : s = x * (z * z) * (Y * Y)) (hY : Y = y * (z * (z * z)))
    (hM : M = x * (z * z) * (x * (z * z)) + x * (z * z) * (x * (z * z)) + x * (z * z) * (x * (z * z)) + z * z * (z * z))
    (hX : X = (l * l - x - x) * ((Y * z + Y * z) * (Y * z + Y * z))) (q : F) (hq : q = Y * Y * (Y * Y)) :
    M * (s + s + (s + s) - X) - (q + q + (q + q) + (q + q + (q + q))) =
      (l * (x - (l * l - x - x)) - y) * ((Y * z + Y * z) * ((Y * z + Y * z) * (Y * z + Y * z))) := by
  have : M = l * (2 * y) * (z * z * (z * z)) := by rw [← h, hm, hM]; clear h hm hs hM hX hY hq; grind
  subst hs hX hq hY; rw [this]; clear h hm hM this; grind

theorem join_point (f : Registers Fp) (x y : Fp) (h : Stands f (.affine x y)) (ne : x ≠ f 4) :
    Stands (join.foldl field f) (.affine x y + .affine (f 4) (f 5)) := by
  obtain ⟨hz, hzz, x', y', e, hx, hy⟩ := h
  obtain ⟨rfl, rfl⟩ := Point.affine.inj e
  have d : f 4 - x ≠ 0 := fun h => ne (AddCommGroup.sub_eq_zero_iff.mp h).symm
  have slope := mul_inverse d
  have r0 : join.foldl field f 0 = (let h := f 4 * f 3 - f 0; let r := f 5 * f 2 * f 3 - f 1
      r * r - (f 0 * (h * h) + f 0 * (h * h) + h * h * h)) := rfl
  have r1 : join.foldl field f 1 = (let h := f 4 * f 3 - f 0; let r := f 5 * f 2 * f 3 - f 1
      (f 0 * (h * h) - join.foldl field f 0) * r - f 1 * (h * h * h)) := rfl
  have r2 : join.foldl field f 2 = f 2 * (f 4 * f 3 - f 0) := rfl
  have r3 : join.foldl field f 3 = join.foldl field f 2 * join.foldl field f 2 := rfl
  refine ⟨?_, r3, ?_⟩
  · rw [r2]; intro z
    rcases no_zero_divisors z with z | z
    · exact hz z
    · rw [hx, ← sub_mul, hzz] at z
      rcases no_zero_divisors z with z | z
      · exact d z
      · exact (no_zero_divisors z).elim hz hz
  · have line : f 5 - y = (f 5 - y) * inverse (f 4 - x) * (f 4 - x) := cancel slope
    have hX := joined_x (z := f 2) line
    refine ⟨_, _, if_neg ne, ?_, ?_⟩
    · rw [r3, r2, r0]; simp only [hx, hy, hzz]; exact hX
    · rw [r3, r1, r2, r0]; simp only [hx, hy, hzz]; exact joined_y line hX
where
  sub_mul {a b c : Fp} : (a - b) * c = a * c - b * c := by grind

theorem twice_point (f : Registers Fp) (x y : Fp) (h : Stands f (.affine x y)) (ne : y ≠ 0) :
    Stands (twice.foldl field f) (.affine x y + .affine x y) := by
  obtain ⟨hz, hzz, x', y', e, hx, hy⟩ := h
  obtain ⟨rfl, rfl⟩ := Point.affine.inj e
  have two : (2 : Fp) ≠ 0 := by decide
  have d : 2 * y ≠ 0 := fun h => (no_zero_divisors h).elim two ne
  have slope := mul_inverse d
  have sum : ¬ y + y = 0 := fun h => d (by rw [← h]; grind)
  have r0 : twice.foldl field f 0 = (let s := f 0 * (f 1 * f 1); let m := f 0 * f 0 + f 0 * f 0 + f 0 * f 0 + f 3 * f 3
      m * m - (s + s + (s + s) + (s + s + (s + s)))) := by
    have : twice.foldl field f 0 = (let y := f 1 * f 1; let s := f 0 * (y + y + (y + y))
        let m := f 0 * f 0 + f 0 * f 0 + f 0 * f 0 + f 3 * f 3; m * m - (s + s)) := rfl
    rw [this]; grind
  have r1 : twice.foldl field f 1 = (let s := f 0 * (f 1 * f 1); let m := f 0 * f 0 + f 0 * f 0 + f 0 * f 0 + f 3 * f 3
      let q := f 1 * f 1 * (f 1 * f 1)
      m * (s + s + (s + s) - twice.foldl field f 0) - (q + q + (q + q) + (q + q + (q + q)))) := by
    have : twice.foldl field f 1 = (let y := f 1 * f 1; let s := f 0 * (y + y + (y + y))
        let m := f 0 * f 0 + f 0 * f 0 + f 0 * f 0 + f 3 * f 3; let q := y * y
        m * (s - twice.foldl field f 0) - (q + q + (q + q) + (q + q + (q + q)))) := rfl
    rw [this]; generalize twice.foldl field f 0 = X; grind
  have r2 : twice.foldl field f 2 = f 1 * f 2 + f 1 * f 2 := by
    have : twice.foldl field f 2 = (f 1 + f 1) * f 2 := rfl
    rw [this]; grind
  have r3 : twice.foldl field f 3 = twice.foldl field f 2 * twice.foldl field f 2 := rfl
  refine ⟨?_, r3, ?_⟩
  · rw [r2, hy, hzz]; intro z
    have : 2 * y * (f 2 * f 2 * (f 2 * f 2)) = 0 := by rw [← z]; grind
    rcases no_zero_divisors this with z | z
    · exact d z
    · exact (no_zero_divisors z).elim (fun z => (no_zero_divisors z).elim hz hz) (fun z => (no_zero_divisors z).elim hz hz)
  · have line : 3 * x * x + 1 = (3 * x * x + 1) * inverse (2 * y) * (2 * y) := cancel slope
    have hX := doubled_x (z := f 2) line rfl _ _ rfl rfl
    refine ⟨_, _, (if_pos rfl).trans (if_neg sum), ?_, ?_⟩
    · rw [r3, r2, r0]; simp only [hx, hy, hzz]; exact hX
    · rw [r3, r1, r2, r0]; simp only [hx, hy, hzz]; exact doubled_y line rfl _ _ _ rfl rfl rfl hX _ rfl

/-- On words: from any values within the bounds, doubling gives words within
the bounds that stand for p + p. The same argument serves for `join`. -/
theorem twice_words (r : Registers Nat) (f : Registers Fp) (x y : Fp) (h : Holds r f between)
    (at_ : Stands f (.affine x y)) (ne : y ≠ 0) :
    ∃ c, Holds (twice.foldl words r) (twice.foldl field f) c ∧ (∀ i, i < 4 → c i ≤ between i) ∧
      Stands (twice.foldl field f) (.affine x y + .affine x y) := by
  have k := twice_bounds
  unfold keeps at k
  split at k
  · next c ok => exact ⟨c, formula twice h ok, by simpa using k, twice_point f x y at_ ne⟩
  · cases k

theorem join_words (r : Registers Nat) (f : Registers Fp) (x y : Fp) (h : Holds r f between)
    (at_ : Stands f (.affine x y)) (ne : x ≠ f 4) :
    ∃ c, Holds (join.foldl words r) (join.foldl field f) c ∧ (∀ i, i < 4 → c i ≤ between i) ∧
      Stands (join.foldl field f) (.affine x y + .affine (f 4) (f 5)) := by
  have k := join_bounds
  unfold keeps at k
  split at k
  · next c ok => exact ⟨c, formula join h ok, by simpa using k, join_point f x y at_ ne⟩
  · cases k

/-! ### Mixed addition with both powers of the denominator

Register 2 now holds Z³. Register 3 still holds Z². The addition in
`src/xyzz.h` forms h once and updates both powers separately. The
exceptional case h = 0 belongs to the caller's fallback. -/

def xyzz : List Op := gap ++ [
  .mul 7 5 2, .mul 8 6 6, .sub 7 7 1 4,
  .mul 9 8 6, .mul 10 0 8, .mul 11 7 7,
  .mul 3 3 8, .mul 2 2 9,
  .add 0 10 10, .add 0 0 9, .sub 0 11 0 4, .tidy 0 0,
  .sub 11 10 0 2, .mul 9 1 9, .mul 11 11 7, .sub 1 11 9 2]

def limits (i : Nat) := if i = 2 then 12 * P / 10 else between i

def preserved : Bool := match check xyzz limits with
  | some c => (List.range 4).all fun i => c i ≤ limits i
  | none => false

theorem xyzz_bounds : preserved = true := by decide +kernel

/-- Recover a Jacobian witness without requiring a word holding Z. -/
def Represents (f : Registers Fp) (p : Point) : Prop :=
  ∃ z, Stands (set f 2 z) p ∧ f 2 = z * f 3

theorem xyzz_point (f : Registers Fp) (x y : Fp) (h : Represents f (.affine x y))
    (ne : x ≠ f 4) : Represents (xyzz.foldl field f) (.affine x y + .affine (f 4) (f 5)) := by
  obtain ⟨z, stands, cube⟩ := h
  let g := set f 2 z
  let H := f 4 * f 3 - f 0
  let X := xyzz.foldl field f
  let J := join.foldl field g
  have zz : f 3 = z * z := stands.2.1
  have result : Stands J (.affine x y + .affine (f 4) (f 5)) := join_point g x y stands ne
  have ex : X 0 = J 0 := by
    change (f 5 * f 2 - f 1) * (f 5 * f 2 - f 1) - (f 0 * (H * H) + f 0 * (H * H) + H * H * H) =
      (f 5 * z * f 3 - f 1) * (f 5 * z * f 3 - f 1) - (f 0 * (H * H) + f 0 * (H * H) + H * H * H)
    rw [cube, Semiring.mul_assoc (f 5)]
  have ey : X 1 = J 1 := by
    change (f 0 * (H * H) - X 0) * (f 5 * f 2 - f 1) - f 1 * (H * H * H) =
      (f 0 * (H * H) - J 0) * (f 5 * z * f 3 - f 1) - f 1 * (H * H * H)
    rw [ex, cube, Semiring.mul_assoc (f 5)]
  have es : X 3 = J 3 := by
    change f 3 * (H * H) = z * H * (z * H)
    rw [zz]
    grind
  refine ⟨J 2, ?_, ?_⟩
  · obtain ⟨nz, sq, u, v, eq, hx, hy⟩ := result
    exact ⟨nz, es.trans sq, u, v, eq, (ex.trans hx).trans (by rw [← es]; rfl),
      (ey.trans hy).trans (by rw [← es]; rfl)⟩
  · change f 2 * (H * H * H) = z * H * (f 3 * (H * H))
    rw [cube]
    grind

theorem xyzz_words (r : Registers Nat) (f : Registers Fp) (x y : Fp) (h : Holds r f limits)
    (at_ : Represents f (.affine x y)) (ne : x ≠ f 4) :
    ∃ c, Holds (xyzz.foldl words r) (xyzz.foldl field f) c ∧ (∀ i, i < 4 → c i ≤ limits i) ∧
      Represents (xyzz.foldl field f) (.affine x y + .affine (f 4) (f 5)) := by
  have k := xyzz_bounds
  unfold preserved at k
  split at k
  · next c ok => exact ⟨c, formula xyzz h ok, by simpa using k, xyzz_point f x y at_ ne⟩
  · cases k

/-- Dividing the stored powers cancels their common residue scale K.
This is the normalization used by xyzz_inverse in src/ec.c. -/
theorem xyzz_inverse {z K : Fp} (nz : z ≠ 0) (nk : K ≠ 0) :
    divide (z * z * K) (z * (z * z) * K) = some (inverse z) := by
  apply divide_iff.mpr
  constructor
  · intro zero
    rcases no_zero_divisors zero with h | h
    · rcases no_zero_divisors h with h | h
      · exact nz h
      · exact (no_zero_divisors h).elim nz nz
    · exact nk h
  · rw [← Semiring.mul_assoc, ← Semiring.mul_assoc, CommSemiring.mul_comm (inverse z) z,
        mul_inverse nz, Semiring.one_mul]

/-! ### Public EC_OP with a shared denominator

The two live points on a dense walk use registers 0,1 for Q, 4,5 for
the accumulator, and 2,3 for Z and Z⁴. The shared clear-bit update in
`jacobian_scale` obtains Z⁴ from the fourth power already needed for Y.
The set-bit update in `add_double` squares its new Z twice. -/

def sharedLimit : Registers Nat
  | 3 => 23 * P / 10
  | 5 => 4 * P
  | i => between i

def clearBit : List Op := [
  .mul 6 1 1, .mul 7 0 0, .add 8 1 1, .add 9 6 6, .add 9 9 9,
  .mul 4 4 9, .mul 10 9 8, .mul 5 5 10, .mul 9 0 9,
  .add 11 7 7, .add 11 11 7, .add 11 11 3, .mul 2 8 2,
  .mul 10 11 11, .mul 7 6 6, .add 7 7 7, .add 7 7 7, .add 7 7 7,
  .add 12 7 7, .mul 3 12 3,
  .add 12 9 9, .sub 0 10 12 3, .tidy 0 0,
  .sub 12 9 0 2, .mul 10 11 12, .sub 1 10 7 9, .tidy 1 1]

def setBit : List Op := [
  .sub 6 0 4 2, .sub 7 1 5 4, .add 8 1 1, .mul 9 0 0,
  .mul 10 6 8, .mul 11 7 8, .add 12 3 9, .add 9 9 9, .add 9 9 12,
  .mul 13 9 6, .mul 14 10 10, .mul 2 2 10, .mul 15 1 10,
  .add 12 0 4, .mul 16 0 14, .mul 12 12 14, .mul 15 15 14,
  .mul 8 2 2, .mul 4 11 11, .mul 0 13 13, .mul 3 8 8,
  .sub 4 4 12 2, .add 12 16 16, .sub 0 0 12 3, .tidy 4 4, .tidy 0 0,
  .sub 12 16 4 2, .sub 8 16 0 2, .mul 5 11 12, .mul 1 13 8,
  .sub 5 5 15 2, .sub 1 1 15 2]

def sharedKeeps (ops : List Op) : Bool := match check ops sharedLimit with
  | some c => (List.range 6).all fun i => c i ≤ sharedLimit i
  | none => false

theorem clear_bounds : sharedKeeps clearBit = true := by decide +kernel
theorem set_bounds : sharedKeeps setBit = true := by decide +kernel

theorem shared_words (r : Registers Nat) (f : Registers Fp) (h : Holds r f sharedLimit)
    (ops : List Op) (bit : ops = clearBit ∨ ops = setBit) :
    ∃ c, Holds (ops.foldl words r) (ops.foldl field f) c ∧ (∀ i, i < 6 → c i ≤ sharedLimit i) := by
  have k : sharedKeeps ops = true := by
    rcases bit with rfl | rfl
    · exact clear_bounds
    · exact set_bounds
  unfold sharedKeeps at k
  split at k
  · next c ok => exact ⟨c, formula ops h ok, by simpa using k⟩
  · cases k

/-- Preserve the cached fourth power on both branches, including
    arbitrary consecutive clear bits. -/
theorem shared_fourth (f : Registers Fp) (h : f 3 = f 2 * f 2 * (f 2 * f 2))
    (ops : List Op) (bit : ops = clearBit ∨ ops = setBit) :
    let g := ops.foldl field f
    g 3 = g 2 * g 2 * (g 2 * g 2) := by
  rcases bit with rfl | rfl
  · change (let y := f 1 * f 1; let a := y * y; let b := a + a; let c := b + b
            let d := c + c; let z := (f 1 + f 1) * f 2
            (d + d) * f 3 = z * z * (z * z))
    rw [h]
    grind
  · rfl

/-- Coordinates scaled by Z² and Z³ for each finite point. -/
def Scaled (X Y Z : Fp) : Point → Prop
  | .affine x y => X = x * (Z * Z) ∧ Y = y * (Z * (Z * Z))
  | .infinity => False

def Shared (f : Registers Fp) (q p : Point) : Prop :=
  f 2 ≠ 0 ∧ f 3 = f 2 * f 2 * (f 2 * f 2) ∧
  Scaled (f 0) (f 1) (f 2) q ∧ Scaled (f 4) (f 5) (f 2) p

/-- The clear branch doubles Q and leaves the affine accumulator fixed. -/
theorem clear_point (f : Registers Fp) (x y u v : Fp)
    (h : Shared f (.affine x y) (.affine u v)) (ne : y ≠ 0) :
    Shared (clearBit.foldl field f) (.affine x y + .affine x y) (.affine u v) := by
  obtain ⟨nz, fourth, ⟨hx, hy⟩, ⟨hu, hv⟩⟩ := h
  let t := set f 3 (f 2 * f 2)
  let g := clearBit.foldl field f
  let j := twice.foldl field t
  have hj : Stands j (.affine x y + .affine x y) :=
    twice_point t x y ⟨nz, rfl, x, y, rfl, hx, hy⟩ ne
  obtain ⟨nj, sq, a, b, eq, ex, ey⟩ := hj
  have gx : g 0 = j 0 := by
    let s := f 0 * (f 1 * f 1 + f 1 * f 1 + (f 1 * f 1 + f 1 * f 1))
    let m := f 0 * f 0 + f 0 * f 0 + f 0 * f 0
    change (m + f 3) * (m + f 3) - (s + s) =
      (m + f 2 * f 2 * (f 2 * f 2)) * (m + f 2 * f 2 * (f 2 * f 2)) - (s + s)
    rw [fourth]
  have gy : g 1 = j 1 := by
    let s := f 0 * (f 1 * f 1 + f 1 * f 1 + (f 1 * f 1 + f 1 * f 1))
    let m := f 0 * f 0 + f 0 * f 0 + f 0 * f 0
    let t := f 1 * f 1 * (f 1 * f 1)
    let w := t + t + (t + t) + (t + t + (t + t))
    change (m + f 3) * (s - g 0) - w = (m + f 2 * f 2 * (f 2 * f 2)) * (s - j 0) - w
    rw [fourth, gx]
  rw [eq]
  refine ⟨nj, shared_fourth f fourth _ (.inl rfl), ⟨?_, ?_⟩, ⟨?_, ?_⟩⟩
  · rw [sq] at ex
    exact gx.trans ex
  · rw [sq] at ey
    exact gy.trans ey
  · change (let y := f 1 * f 1; let z := (f 1 + f 1) * f 2
            f 4 * (y + y + (y + y)) = u * (z * z))
    rw [hu]
    grind
  · change (let y := f 1 * f 1; let z := (f 1 + f 1) * f 2
            f 5 * ((y + y + (y + y)) * (f 1 + f 1)) = v * (z * (z * z)))
    rw [hv]
    grind

private theorem scaled_chord (x y u v m z b w t s : Fp)
    (sl : v - y = m * (u - x)) (hb : b = m * z)
    (hw : w = u * (z * z)) (ht : t = (x + u) * (z * z))
    (hs : s = v * (z * (z * z))) :
    Scaled (b * b - t) (b * (w - (b * b - t)) - s) z (chord x y u m) := by
  unfold chord Scaled
  rw [hb, hw, ht, hs]
  have hv : v = m * (u - x) + y := by grind
  rw [hv]
  constructor <;> grind

/-- The set branch computes Q+Q and P+Q in one common scale. As
    in the VM, the x collision must have been excluded first. -/
theorem set_point (f : Registers Fp) (x y u v : Fp)
    (h : Shared f (.affine x y) (.affine u v)) (ne : y ≠ 0) (diff : u ≠ x) :
    Shared (setBit.foldl field f) (.affine x y + .affine x y) (.affine u v + .affine x y) := by
  obtain ⟨nz, fourth, ⟨hx, hy⟩, ⟨hu, hv⟩⟩ := h
  let d := f 0 - f 4
  let a := d * (f 1 + f 1)
  let b := (f 1 - f 5) * (f 1 + f 1)
  let c := (f 0 * f 0 + f 0 * f 0 + (f 3 + f 0 * f 0)) * d
  let w := f 0 * (a * a)
  let s := f 1 * a * (a * a)
  let t := (f 0 + f 4) * (a * a)
  let z := f 2 * a
  let l := (y - v) * inverse (x - u)
  let m := (3*x*x + 1) * inverse (2*y)
  have two : (2 : Fp) ≠ 0 := by decide
  have dy : 2 * y ≠ 0 := fun e => (no_zero_divisors e).elim two ne
  have dx : x - u ≠ 0 := fun e => diff (AddCommGroup.sub_eq_zero_iff.mp e).symm
  have sl : y - v = l * (x - u) := cancel (mul_inverse dx)
  have sm : 3 * x * x + 1 = m * (2 * y) := cancel (mul_inverse dy)
  have hd : d = (x - u) * (f 2 * f 2) := by unfold d; rw [hx, hu]; grind
  have h2 : f 1 + f 1 = 2 * y * (f 2 * (f 2 * f 2)) := by rw [hy]; grind
  have nonzero : z ≠ 0 := by
    unfold z a
    rw [hd, h2]
    intro e
    rcases no_zero_divisors e with e | e
    · exact nz e
    have n2 : f 2 * f 2 ≠ 0 := fun k => (no_zero_divisors k).elim nz nz
    have n3 : f 2 * (f 2 * f 2) ≠ 0 := fun k => (no_zero_divisors k).elim nz n2
    exact (no_zero_divisors e).elim (fun k => (no_zero_divisors k).elim dx n2)
      (fun k => (no_zero_divisors k).elim dy n3)
  have hb : b = l * z := by
    have r : f 1 - f 5 = (y - v) * (f 2 * (f 2 * f 2)) := by rw [hy, hv]; grind
    unfold b z a
    rw [r, sl, hd]
    grind
  have hc : c = m * z := by
    have slope : f 0 * f 0 + f 0 * f 0 + (f 3 + f 0 * f 0) =
        (3*x*x+1) * (f 2 * f 2 * (f 2 * f 2)) := by rw [hx, fourth]; grind
    unfold c z a
    rw [slope, sm, h2]
    grind
  have hw : w = x * (z * z) := by unfold w z; rw [hx]; grind
  have hs : s = y * (z * (z * z)) := by unfold s z; rw [hy]; grind
  have ht : t = (u + x) * (z * z) := by unfold t z; rw [hx, hu]; grind
  have twiceW : w + w = (x + x) * (z * z) := by rw [hw]; grind
  have sum : y + y ≠ 0 := fun e => dy (by rw [← e]; grind)
  refine ⟨nonzero, shared_fourth f fourth _ (.inr rfl), ?_, ?_⟩
  · have eq : Point.affine x y + .affine x y = chord x y x m :=
      (if_pos rfl).trans (if_neg sum)
    rw [eq]
    exact scaled_chord x y x y m z c w (w + w) s (by grind) hc hw twiceW hs
  · have eq : Point.affine u v + .affine x y = chord u v x l := if_neg diff
    rw [eq]
    exact scaled_chord u v x y l z b w t s sl hb hw ht hs

/-- The precondition on set bits is exactly the affine same-x check,
    including the clear-bit case in which no sum is requested. -/
theorem shared_collision (f : Registers Fp) (x y u v : Fp)
    (h : Shared f (.affine x y) (.affine u v)) :
    f 0 - f 4 = 0 ↔ u = x := by
  obtain ⟨nz, _, ⟨hx, _⟩, ⟨hu, _⟩⟩ := h
  rw [hx, hu]
  constructor
  · intro e
    have prod : (x - u) * (f 2 * f 2) = 0 := by grind
    rcases no_zero_divisors prod with a | b
    · exact (AddCommGroup.sub_eq_zero_iff.mp a).symm
    · exact False.elim ((no_zero_divisors b).elim nz nz)
  · rintro rfl
    grind

/-! ### Signed Pedersen table selections and FieldSqrt scheduling -/

/-- A full window uses a negative digit exactly above the positive tie.
    The final carry may make the input equal to the radix. -/
theorem signed_digit (d radix : Int) (hd : 0 ≤ d) (hr : d ≤ radix) (size : radix ≤ 16384) :
    let c : Int := if d > radix / 2 then 1 else 0
    let n := d + c * (radix - 2*d)
    2*d ≤ 32768 ∧ -16384 ≤ radix - 2*d ∧ radix - 2*d ≤ 16384 ∧ 0 ≤ n ∧ n ≤ radix / 2 ∧
      (if c = 1 then -n else n) + c*radix = d := by
  dsimp only
  split <;> simp <;> omega

/-- The mask in windows() selects the corresponding limb of y or 2p-y. -/
theorem signed_limb (y neg c : BitVec 64) (bit : c = 0 ∨ c = 1) :
    y ^^^ ((0 - c) &&& (y ^^^ neg)) = if c = 1 then neg else y := by
  rcases bit with rfl | rfl
  · change y ^^^ (0#64 &&& (y ^^^ neg)) = y
    rw [BitVec.zero_and, BitVec.xor_zero]
  · change y ^^^ ((0#64 - 1#64) &&& (y ^^^ neg)) = neg
    rw [BitVec.zero_sub, BitVec.neg_one_eq_allOnes, BitVec.allOnes_and,
        ← BitVec.xor_assoc, BitVec.xor_self, BitVec.zero_xor]

/-- The two loops following a digit lookup in fast_root. Each tuple
    names a destination power, a byte of the recovered exponent and
    an inverse-table row. A zero byte omits its product in both orders. -/
def corrections : List (Nat × Nat × Nat) :=
  (List.range 12).flatMap fun j =>
    let targets := (List.range 12).drop (j+1)
    targets.map (fun i => (i, 2*j, 22 - 2*i + 2*j)) ++
    targets.map (fun i => (i, 2*j+1, 23 - 2*i + 2*j))

/-- For each power the exact sequence of factors equals the old one
    applied immediately before its lookup. All indices stay in range. -/
theorem correction_schedule :
    (corrections.all fun (i, k, row) => i < 12 && k < 2*i && row < 22) = true ∧
    ((List.range 12).all fun i =>
      (corrections.filter fun op => op.1 == i) ==
      (List.range (2*i)).map fun k => (i, k, 22 - 2*i + k)) = true := by
  decide +kernel

/-! ### One inversion for the x coordinates of independent Pedersen points

A row is (X, ZZ). The first ZZ initializes the product. Each later row
keeps the product *before* its own ZZ, so the last product to unwind
belongs to the last row. The first row consumes the remaining inverse.
The schedules model `cvm_pedersen_group` in src/curve.c. The field proof
assumes a successful inversion and finite XYZZ inputs. -/

/-- Multiplication sites use registers X, ZZ, prefix, acc, t. The first
    prefix is a ZZ and the initial inverse is canonical. On the following
    rows both fit the bounds checked here, independently of group size. -/
def groupLimit : Registers Nat
  | 0 => 2 * P
  | 1 | 2 => 12 * P / 10
  | 3 => 105 * P / 100
  | _ => 1

def fitsGroup (ops : List Op) (dst limit : Nat) : Bool :=
  match check ops groupLimit with
  | some c => c 3 ≤ groupLimit 3 && c dst ≤ limit
  | none => false

theorem group_bounds :
    fitsGroup [.mul 2 2 1] 2 (105 * P / 100) = true ∧
    fitsGroup [.mul 4 2 3, .mul 3 3 1, .mul 4 4 0] 4 (113 * P / 100) = true ∧
    fitsGroup [.mul 4 3 0] 4 (113 * P / 100) = true := by decide +kernel

theorem group_words (r : Registers Nat) (f : Registers Fp)
    (h : Holds r f groupLimit) (ops : List Op) (dst limit : Nat)
    (fits : fitsGroup ops dst limit = true) :
    ∃ c, Holds (ops.foldl words r) (ops.foldl field f) c ∧ c 3 ≤ groupLimit 3 ∧ c dst ≤ limit := by
  unfold fitsGroup at fits
  split at fits
  · next c ok => exact ⟨c, formula ops h ok, by simpa using fits⟩
  · cases fits

def prefixes (before : Fp) : List (Fp × Fp) → Fp × List (Fp × Fp × Fp)
  | [] => (before, [])
  | q :: rest =>
    let p := prefixes (before * q.2) rest
    (p.1, (before, q) :: p.2)

/-- The total is invertible exactly when every denominator is nonzero. -/
theorem prefixes_nonzero (rest : List (Fp × Fp)) (before : Fp) :
    (prefixes before rest).1 ≠ 0 ↔ before ≠ 0 ∧ ∀ q ∈ rest, q.2 ≠ 0 := by
  induction rest generalizing before with
  | nil => simp [prefixes]
  | cons q rest ih =>
    change (prefixes (before * q.2) rest).1 ≠ 0 ↔ _
    rw [ih, List.forall_mem_cons]
    constructor
    · rintro ⟨hp, hr⟩
      refine ⟨?_, ?_, hr⟩
      · intro e; exact hp (by rw [e, Semiring.zero_mul])
      · intro e; exact hp (by rw [e, Semiring.mul_zero])
    · rintro ⟨hb, hq, hr⟩
      exact ⟨fun e => (no_zero_divisors e).elim hb hq, hr⟩

def normalizeRow (row : Fp × Fp × Fp) (state : Fp × List Fp) : Fp × List Fp :=
  let (before, x, zz) := row
  let (acc, done) := state
  let izz := before * acc
  (acc * zz, izz * x :: done)

/-- The right fold visits the saved rows in reverse order. Its initial
    accumulator is the only inversion in the algorithm. -/
def reversePass (p : Fp × List (Fp × Fp × Fp)) : Fp × List Fp :=
  p.2.foldr normalizeRow (inverse p.1, [])

theorem inverse_step (before zz : Fp) (hb : before ≠ 0) (hz : zz ≠ 0) :
    let acc := inverse (before * zz)
    before * acc = inverse zz ∧ acc * zz = inverse before := by
  have b := mul_inverse hb
  have z := mul_inverse hz
  rw [inverse_mul]
  constructor <;> grind

theorem reverse_inverses (rest : List (Fp × Fp)) (before : Fp)
    (ok : (prefixes before rest).1 ≠ 0) :
    reversePass (prefixes before rest) =
      (inverse before, rest.map fun q => inverse q.2 * q.1) := by
  induction rest generalizing before with
  | nil => rfl
  | cons q rest ih =>
    obtain ⟨hb, all⟩ := (prefixes_nonzero _ _).mp ok
    obtain ⟨iz, prev⟩ := inverse_step before q.2 hb (all q (List.mem_cons_self ..))
    change normalizeRow (before, q) (reversePass (prefixes (before * q.2) rest)) = _
    rw [ih (before * q.2) ok]
    simp only [normalizeRow, prev, iz, List.map_cons]

def normalizeX (first : Fp × Fp) (rest : List (Fp × Fp)) : List Fp :=
  let (acc, done) := reversePass (prefixes first.2 rest)
  acc * first.1 :: done

theorem normalize_eq (first : Fp × Fp) (rest : List (Fp × Fp))
    (ok : (prefixes first.2 rest).1 ≠ 0) :
    normalizeX first rest = (first :: rest).map fun q => inverse q.2 * q.1 := by
  unfold normalizeX
  rw [reverse_inverses _ _ ok]
  rfl

/-- A nonempty group with an invertible product gives exactly the
    independent quotients, including the one-row case. -/
theorem normalize_divide (first : Fp × Fp) (rest : List (Fp × Fp))
    (ok : (prefixes first.2 rest).1 ≠ 0) :
    (normalizeX first rest).map some = (first :: rest).map (fun q => divide q.1 q.2) := by
  rw [normalize_eq _ _ ok, List.map_map]
  have nz : ∀ q ∈ first :: rest, q.2 ≠ 0 := by
    rw [List.forall_mem_cons]
    exact (prefixes_nonzero _ _).mp ok
  apply List.map_congr_left
  intro q hq
  change some (inverse q.2 * q.1) = divide q.1 q.2
  rw [divide, if_neg (nz q hq), CommSemiring.mul_comm]

/-- A finite XYZZ point has nonzero ZZ and its quotient is the affine x. -/
theorem xyzz_quotient (f : Registers Fp) (x y : Fp) (h : Represents f (.affine x y)) :
    f 3 ≠ 0 ∧ inverse (f 3) * f 0 = x := by
  obtain ⟨z, ⟨nz, sq, u, v, eq, hx, _⟩, _⟩ := h
  obtain ⟨rfl, rfl⟩ := Point.affine.inj eq
  have den : f 3 ≠ 0 := by
    change f 3 = z * z at sq
    rw [sq]
    exact fun e => (no_zero_divisors e).elim nz nz
  refine ⟨den, ?_⟩
  change f 0 = x * f 3 at hx
  rw [CommSemiring.mul_comm, hx, Semiring.mul_assoc, mul_inverse den, Semiring.mul_one]

/-- Tag the model inputs with their affine points. Only X and ZZ are
    read by normalization. No relationship between the rows is needed. -/
def xRow (q : Registers Fp × Fp × Fp) := (q.1 0, q.1 3)

theorem xyzz_many (first : Registers Fp × Fp × Fp) (rest : List (Registers Fp × Fp × Fp))
    (finite : ∀ q ∈ first :: rest, Represents q.1 (.affine q.2.1 q.2.2)) :
    (prefixes (xRow first).2 (rest.map xRow)).1 ≠ 0 ∧
    normalizeX (xRow first) (rest.map xRow) = (first :: rest).map (fun q => q.2.1) := by
  have ok : (prefixes (xRow first).2 (rest.map xRow)).1 ≠ 0 := by
    apply (prefixes_nonzero _ _).mpr
    refine ⟨(xyzz_quotient _ _ _ (finite first (List.mem_cons_self ..))).1, ?_⟩
    intro r hr
    obtain ⟨q, hq, rfl⟩ := List.mem_map.mp hr
    exact (xyzz_quotient _ _ _ (finite q (List.mem_cons_of_mem _ hq))).1
  refine ⟨ok, ?_⟩
  rw [normalize_eq _ _ ok, ← List.map_cons, List.map_map]
  apply List.map_congr_left
  intro q hq
  exact (xyzz_quotient _ _ _ (finite q hq)).2

end Spec.Formulas

#print axioms Spec.Formulas.join_bounds
#print axioms Spec.Formulas.twice_bounds
#print axioms Spec.Formulas.join_point
#print axioms Spec.Formulas.twice_point
#print axioms Spec.Formulas.join_words
#print axioms Spec.Formulas.twice_words
#print axioms Spec.Formulas.xyzz_bounds
#print axioms Spec.Formulas.xyzz_point
#print axioms Spec.Formulas.xyzz_words
#print axioms Spec.Formulas.xyzz_inverse
#print axioms Spec.Formulas.clear_bounds
#print axioms Spec.Formulas.set_bounds
#print axioms Spec.Formulas.shared_words
#print axioms Spec.Formulas.shared_fourth
#print axioms Spec.Formulas.clear_point
#print axioms Spec.Formulas.set_point
#print axioms Spec.Formulas.shared_collision
#print axioms Spec.Formulas.signed_digit
#print axioms Spec.Formulas.signed_limb
#print axioms Spec.Formulas.correction_schedule
#print axioms Spec.Formulas.group_bounds
#print axioms Spec.Formulas.group_words
#print axioms Spec.Formulas.prefixes_nonzero
#print axioms Spec.Formulas.inverse_step
#print axioms Spec.Formulas.reverse_inverses
#print axioms Spec.Formulas.normalize_eq
#print axioms Spec.Formulas.normalize_divide
#print axioms Spec.Formulas.xyzz_quotient
#print axioms Spec.Formulas.xyzz_many
