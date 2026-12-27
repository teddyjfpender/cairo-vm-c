import formal.spec.Field
import formal.spec.Group

/-! The Stark curve, the Pedersen hash and EC_OP, by definition.

Sources: SEC 1, section 2.2.1, for the addition of points. The Starknet
documentation (Cryptography) for the curve y^2 = x^3 + x + beta and for the hash
  [ shift + low(a) P1 + high(a) P2 + low(b) P3 + high(b) P4 ]_x
with low the lowest 248 bits and high the 4 bits above. The points are entries
0, 2, 250, 254 and 502 of pedersen_params.json in starkware-libs/cairo-lang.
EC_OP: the documentation says that the builtin gives P + mQ and no more. Which inputs it
refuses is taken from the source of cairo-vm 4.0.0, vm/src/vm/runners/builtin_runner/ec_op.rs.
It adds the doublings of Q from the lowest bit up and fails when the two points at hand share
their x, whether or not the bit is set, and it stops behind the highest bit that is set.

ONE THING IS ASSUMED, and every theorem that needs it says so: `Associative`,
that the addition below is associative on the curve. The rest of the group law
is proven here, and so is that a shared x means equal or opposite points. -/
namespace Spec.Curve
open Lean.Grind Spec.Field Spec.Group

/-- The digits of pi. -/
def beta : Fp := 3141592653589793238462643383279502884197169399375105820974944592307816406665

inductive Point where
  | infinity
  | affine (x y : Fp)
deriving DecidableEq

def Point.x? : Point → Option Fp
  | .infinity => none
  | .affine x _ => some x

def OnCurve : Point → Prop
  | .infinity => True
  | .affine x y => y*y = x*x*x + x + beta

instance : DecidablePred OnCurve := fun p => by cases p <;> unfold OnCurve <;> infer_instance

/-- The third point of the line with slope l through (x1, y1) and x2, mirrored. -/
def chord (x1 y1 x2 l : Fp) : Point :=
  let x3 := l*l - x1 - x2
  .affine x3 (l*(x1 - x3) - y1)

def add : Point → Point → Point
  | .infinity, q => q
  | p, .infinity => p
  | .affine x1 y1, .affine x2 y2 =>
    if x1 = x2 then
      if y1 + y2 = 0 then .infinity
      else chord x1 y1 x1 ((3*x1*x1 + 1) * inverse (2*y1))
    else chord x1 y1 x2 ((y2 - y1) * inverse (x2 - x1))

instance : Add Point := ⟨add⟩

def neg : Point → Point
  | .infinity => .infinity
  | .affine x y => .affine x (-y)

/-- Twice-and-add, for n below 2^fuel. -/
def times : Nat → Nat → Point → Point
  | 0, _, _ => .infinity
  | fuel+1, n, p =>
    if n = 0 then .infinity
    else if n % 2 = 1 then p + times fuel (n/2) (p + p)
    else times fuel (n/2) (p + p)

/-! ### Pedersen -/

def shift : Point := .affine
  0x49ee3eba8c1600700ee1b87eb599f16716b0b1022947733551fde4050ca6804
  0x3ca0cfe4b3bc6ddf346d49d06ea0ed34e621062c0e056c1d0405d266e10268a

def base : Fin 4 → Point
  | 0 => .affine
    0x234287dcbaffe7f969c748655fca9e58fa8120b6d56eb0c1080d17957ebe47b
    0x3b056f100f96fb21e889527d41f4e39940135dd7a6c94cc6ed0268ee89e5615
  | 1 => .affine
    0x4fa56f376c83db33f9dab2656558f3399099ec1de5e3018b7a6932dba8aa378
    0x3fa0984c931c9e38113e0c0e47e4401562761f92a7a23b45168f4e80ff5b54d
  | 2 => .affine
    0x4ba4cc166be8dec764910f75b45f74b40c690c74709e90f3aa372f0bd2d6997
    0x40301cf5c1751f4b971e46c4ede85fcac5c59a5ce5ae7c48151f27b24b219c
  | 3 => .affine
    0x54302dcb0e6cc1c6e44cca8f61a63bb2ca65048d53fb325d36ff12c49a58202
    0x1b77b3e37d13504b348046268d8ae25ce98ad783c25561a879dcc77e99c2426

def part (a b : Fp) : Fin 4 → Nat
  | 0 => a.val % 2^248
  | 1 => a.val / 2^248
  | 2 => b.val % 2^248
  | 3 => b.val / 2^248

def pedersenPoint (a b : Fp) : Point :=
  shift + times 252 (part a b 0) (base 0) + times 252 (part a b 1) (base 1)
    + times 252 (part a b 2) (base 2) + times 252 (part a b 3) (base 3)

/-- There is no hash if the sum is the point at infinity. No such input is known. -/
def pedersen (a b : Fp) : Option Fp := (pedersenPoint a b).x?

/-! ### EC_OP -/

inductive Refusal where
  | curve    -- P or Q is not on the curve
  | sameX    -- two points with the same x met
deriving DecidableEq, Repr

/-- How many bits m has. 0 has none. -/
def bits (m : Nat) : Nat := if m = 0 then 0 else m.log2 + 1

def answer : Option Point → Except Refusal (Fp × Fp)
  | some (.affine x y) => .ok (x, y)
  | _ => .error .sameX

def ecOp (p q : Fp × Fp) (m : Fp) : Except Refusal (Fp × Fp) :=
  let P := Point.affine p.1 p.2
  let Q := Point.affine q.1 q.2
  if ¬ OnCurve P ∨ ¬ OnCurve Q then .error .curve
  else answer (walk Point.x? (bits m.val) P Q m.val)

/-! ### What is proven of the group law -/

theorem constants : OnCurve shift ∧ ∀ i, OnCurve (base i) := by decide +kernel

theorem secant_on {F : Type} [Field F] {b x1 y1 x2 y2 l : F} (h1 : y1*y1 = x1*x1*x1 + x1 + b)
    (h2 : y2*y2 = x2*x2*x2 + x2 + b) (ne : x1 ≠ x2) (hl : l*(x2 - x1) = y2 - y1) :
    (l*(x1 - (l*l - x1 - x2)) - y1)*(l*(x1 - (l*l - x1 - x2)) - y1) =
      (l*l - x1 - x2)*(l*l - x1 - x2)*(l*l - x1 - x2) + (l*l - x1 - x2) + b := by grind

theorem tangent_on {F : Type} [CommRing F] {b x1 y1 l : F} (h1 : y1*y1 = x1*x1*x1 + x1 + b)
    (hl : l*(2*y1) = 3*x1*x1 + 1) :
    (l*(x1 - (l*l - x1 - x1)) - y1)*(l*(x1 - (l*l - x1 - x1)) - y1) =
      (l*l - x1 - x1)*(l*l - x1 - x1)*(l*l - x1 - x1) + (l*l - x1 - x1) + b := by
  have e : (l*(x1 - (l*l - x1 - x1)) - y1)*(l*(x1 - (l*l - x1 - x1)) - y1) -
      ((l*l - x1 - x1)*(l*l - x1 - x1)*(l*l - x1 - x1) + (l*l - x1 - x1) + b) =
      (y1*y1 - (x1*x1*x1 + x1 + b)) + ((l*l - x1 - x1) - x1)*(l*(2*y1) - (3*x1*x1 + 1)) := by grind
  rw [h1, hl, AddCommGroup.sub_self, AddCommGroup.sub_self, Semiring.mul_zero, Semiring.add_zero] at e
  exact AddCommGroup.sub_eq_zero_iff.mp e

theorem opposite {x y1 y2 : Fp} (h1 : y1*y1 = x*x*x + x + beta) (h2 : y2*y2 = x*x*x + x + beta) :
    y1 = y2 ∨ y1 + y2 = 0 := by
  have : (y1 - y2) * (y1 + y2) = 0 := by grind
  exact (no_zero_divisors this).imp (fun h => AddCommGroup.sub_eq_zero_iff.mp h) id

private theorem two_ne : (2 : Fp) ≠ 0 := by decide

private theorem add_affine (x1 y1 x2 y2 : Fp) : add (.affine x1 y1) (.affine x2 y2) =
    if x1 = x2 then
      if y1 + y2 = 0 then .infinity
      else chord x1 y1 x1 ((3*x1*x1 + 1) * inverse (2*y1))
    else chord x1 y1 x2 ((y2 - y1) * inverse (x2 - x1)) := rfl

/-- The sum of points of the curve is a point of the curve. -/
theorem add_on {p q : Point} (hp : OnCurve p) (hq : OnCurve q) : OnCurve (p + q) := by
  change OnCurve (add p q)
  match p, q with
  | .infinity, .infinity => trivial
  | .infinity, .affine _ _ => exact hq
  | .affine _ _, .infinity => exact hp
  | .affine x1 y1, .affine x2 y2 =>
    rw [add_affine]
    split
    · next e =>
      subst e
      split
      · trivial
      · next ne =>
        have same := (opposite hp hq).resolve_right ne
        have : 2 * y1 ≠ 0 := fun h => by
          rcases no_zero_divisors h with h | h
          · exact two_ne h
          · rw [← same, h] at ne; exact ne (Semiring.add_zero 0)
        exact tangent_on hp (by have := mul_inverse this; grind)
    · next ne =>
      have : x2 - x1 ≠ 0 := fun h => ne (AddCommGroup.sub_eq_zero_iff.mp h).symm
      exact secant_on hp hq ne (by have := mul_inverse this; grind)

theorem add_comm {p q : Point} (hp : OnCurve p) (hq : OnCurve q) : p + q = q + p := by
  change add p q = add q p
  match p, q with
  | .infinity, .infinity => rfl
  | .infinity, .affine _ _ => rfl
  | .affine _ _, .infinity => rfl
  | .affine x1 y1, .affine x2 y2 =>
    rw [add_affine, add_affine]
    by_cases e : x1 = x2
    · subst e
      simp only [if_true]
      rcases opposite hp hq with s | s
      · rw [s]
      · rw [if_pos s, if_pos (by rw [Semiring.add_comm]; exact s)]
    · rw [if_neg e, if_neg (Ne.symm e)]
      have a := mul_inverse (fun h => e (AddCommGroup.sub_eq_zero_iff.mp h).symm : x2 - x1 ≠ 0)
      have b := mul_inverse (fun h => e (AddCommGroup.sub_eq_zero_iff.mp h) : x1 - x2 ≠ 0)
      have slope : (y2 - y1) * inverse (x2 - x1) = (y1 - y2) * inverse (x1 - x2) := by grind
      rw [slope]
      have hl : (y1 - y2) * inverse (x1 - x2) * (x1 - x2) = y1 - y2 := by grind
      generalize (y1 - y2) * inverse (x1 - x2) = l at hl
      simp only [chord, Point.affine.injEq]
      constructor <;> grind

theorem neg_on {p : Point} (hp : OnCurve p) : OnCurve (neg p) := by
  cases p with
  | infinity => trivial
  | affine x y => unfold neg OnCurve at *; grind

theorem neg_add (p : Point) : neg p + p = .infinity := by
  change add (neg p) p = _
  cases p with
  | infinity => rfl
  | affine x y => simp only [neg, add, if_true]; rw [if_pos (AddCommGroup.neg_add_cancel y)]

/-- Points of the curve with the same x are equal or opposite. -/
theorem sign {p q : Point} (hp : OnCurve p) (hq : OnCurve q) : p.x? = q.x? ↔ p = q ∨ p = neg q := by
  match p, q with
  | .infinity, .infinity => simp
  | .infinity, .affine _ _ => simp [Point.x?, neg]
  | .affine _ _, .infinity => simp [Point.x?, neg]
  | .affine x1 y1, .affine x2 y2 =>
    simp only [Point.x?, neg, Option.some.injEq, Point.affine.injEq]
    constructor
    · intro e; subst e
      refine (opposite hp hq).imp (fun h => ⟨rfl, h⟩) (fun h => ⟨rfl, by grind⟩)
    · rintro (h | h) <;> exact h.1

/-- THE ASSUMPTION. -/
def Associative : Prop := ∀ a b c : Point, OnCurve a → OnCurve b → OnCurve c → a + b + c = a + (b + c)

/-- The points of the curve. -/
def Curve := {p : Point // OnCurve p}

/-- With `Associative` they are a commutative group. -/
@[reducible] def group (assoc : Associative) : AddCommGroup Curve where
  zero := ⟨.infinity, trivial⟩
  add p q := ⟨p.1 + q.1, add_on p.2 q.2⟩
  neg p := ⟨neg p.1, neg_on p.2⟩
  sub p q := ⟨p.1 + neg q.1, add_on p.2 (neg_on q.2)⟩
  add_zero p := Subtype.ext (by
    change p.1 + Point.infinity = p.1
    cases p.1 <;> rfl)
  add_comm p q := Subtype.ext (add_comm p.2 q.2)
  add_assoc p q r := Subtype.ext (assoc _ _ _ p.2 q.2 r.2)
  neg_add_cancel p := Subtype.ext (neg_add p.1)
  sub_eq_add_neg _ _ := rfl

@[reducible] def curve (assoc : Associative) : IntModule Curve := @Group.module Curve (group assoc)

/-! ### What a faster hash or a faster walk has to match -/

def point (xy : Fp × Fp) (h : OnCurve (.affine xy.1 xy.2)) : Curve := ⟨_, h⟩
def Curve.x (p : Curve) : Option Fp := p.1.x?

theorem curve_sign (assoc : Associative) : letI := curve assoc
    ∀ p q : Curve, p.x = q.x ↔ p = q ∨ p = -q := by
  letI := curve assoc
  intro p q
  exact (sign p.2 q.2).trans (or_congr ⟨Subtype.ext, congrArg _⟩ ⟨fun h => Subtype.ext h, congrArg _⟩)

theorem times_eq (assoc : Associative) : letI := curve assoc
    ∀ fuel n (p : Curve), n < 2^fuel → times fuel n p.1 = (n * p : Curve).1 := by
  letI := curve assoc
  intro fuel
  induction fuel with
  | zero =>
    intro n p h
    have : n = 0 := by simpa using h
    subst this; rw [NatModule.zero_nsmul]; rfl
  | succ fuel ih =>
    intro n p h
    have hn : n / 2 < 2^fuel := by rw [Nat.pow_succ] at h; omega
    have two : (n/2 : Nat) * (p + p) = (2 * (n/2) : Nat) * p := by
      rw [Nat.two_mul, NatModule.add_nsmul, NatModule.nsmul_add]
    have rec_ : times fuel (n/2) (p.1 + p.1) = ((n/2 : Nat) * (p + p) : Curve).1 := ih (n/2) (p + p) hn
    unfold times
    split
    · next z => subst z; rw [NatModule.zero_nsmul]; rfl
    · split
      · next odd =>
        rw [rec_, two]
        have : n = 1 + 2*(n/2) := by omega
        conv => rhs; rw [this, NatModule.add_nsmul, NatModule.one_nsmul]
        rfl
      · next even => rw [rec_, two, show 2*(n/2) = n by omega]

theorem part_small (a b : Fp) (i : Fin 4) : part a b i < 2^252 := by
  have := a.isLt; have := b.isLt
  match i with
  | 0 | 1 | 2 | 3 => simp only [part, P] at *; omega

def basePoint (i : Fin 4) : Curve := ⟨base i, constants.2 i⟩

/-- ANOTHER WAY TO HASH. Split each of the four parts of the input in any way
and add the table entries in any grouping: if each entry is the multiple of
its base point that it stands for, the sum is the point of the definition. -/
theorem pedersen_windows (assoc : Associative) (a b : Fp) (entries : Fin 4 → List (Int × Curve)) :
    letI := curve assoc
    (table : ∀ i, ∀ e ∈ entries i, e.2 = e.1 * basePoint i) →
    (parts : ∀ i, sum ((entries i).map (·.1)) = part a b i) →
    pedersen a b = Curve.x (⟨shift, constants.1⟩ + total ((entries 0).map Prod.snd) +
      total ((entries 1).map Prod.snd) + total ((entries 2).map Prod.snd) + total ((entries 3).map Prod.snd)) := by
  letI := curve assoc
  intro table parts
  have one : ∀ i, times 252 (part a b i) (base i) = (total ((entries i).map Prod.snd)).1 := by
    intro i
    rw [windows (basePoint i) (entries i) (table i), parts i, IntModule.zsmul_natCast_eq_nsmul]
    exact times_eq assoc 252 _ (basePoint i) (part_small a b i)
  unfold pedersen pedersenPoint; rw [one 0, one 1, one 2, one 3]; rfl

theorem lt_bits (m : Nat) : m < 2^bits m := by
  unfold bits; split
  · next h => subst h; decide
  · exact Nat.lt_log2_self

/-- WHAT EC_OP IS, without a walk: P + m*Q, refused exactly when P is one of the
multiples of Q that `Hit` names for a bit up to the highest one set in m. With
`Spec.Group.other_walk` this is all that another way to compute it has to match. -/
theorem ecOp_iff (assoc : Associative) (p q : Fp × Fp) (m : Fp) (r : Fp × Fp)
    (hp : OnCurve (.affine p.1 p.2)) (hq : OnCurve (.affine q.1 q.2)) :
    letI := curve assoc
    ecOp p q m = .ok r ↔
      (∀ i, i < bits m.val → ¬ Hit (point p hp) (point q hq) m.val i) ∧
      Point.affine r.1 r.2 = (point p hp + m.val * point q hq).1 := by
  letI := curve assoc
  have same := walk_map (fun a : Curve => a.1) (fun _ _ => rfl) Point.x? (bits m.val)
    (point p hp) (point q hq) m.val
  have key := walk_some Curve.x (curve_sign assoc) (bits m.val) (point p hp) (point q hq) m.val
  rw [Nat.mod_eq_of_lt (lt_bits m.val)] at key
  have : ecOp p q m = answer (walk Point.x? (bits m.val) (point p hp).1 (point q hq).1 m.val) := by
    unfold ecOp; rw [if_neg (by simp [hp, hq])]; rfl
  rw [this, same]
  change answer ((walk Curve.x _ _ _ _).map _) = _ ↔ _
  cases hw : walk Curve.x (bits m.val) (point p hp) (point q hq) m.val with
  | none =>
    simp only [Option.map_none, answer, reduceCtorEq, false_iff]
    intro h
    exact absurd ((key _).mpr ⟨h.1, rfl⟩) (by rw [hw]; simp)
  | some s =>
    have ⟨clear, value⟩ := (key s).mp hw
    rw [← value]
    simp only [Option.map_some]
    cases hs : s.1 with
    | infinity => simp [answer]
    | affine x y =>
      simp only [answer, Except.ok.injEq, Point.affine.injEq]
      exact ⟨fun h => ⟨clear, by simp [← h]⟩, fun h => Prod.ext h.2.1.symm h.2.2.symm⟩

end Spec.Curve

#print axioms Spec.Curve.constants
#print axioms Spec.Curve.add_on
#print axioms Spec.Curve.add_comm
#print axioms Spec.Curve.neg_add
#print axioms Spec.Curve.sign
#print axioms Spec.Curve.times_eq
#print axioms Spec.Curve.pedersen_windows
#print axioms Spec.Curve.ecOp_iff
