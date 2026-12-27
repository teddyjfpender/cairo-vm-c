/-! Multiples of a point: sums over windows, and the walk of EC_OP.

Everything here holds in any commutative group. `IntModule` is core Lean's
name for one: a group with the usual meaning of n * a for a whole number n.
Curve.lean applies it to the curve. -/
namespace Spec.Group
open Lean.Grind IntModule AddCommGroup AddCommMonoid

variable {G : Type} [IntModule G]

theorem zsmul_two (n : Int) (a : G) : n * (a + a) = (2 * n) * a := by
  rw [zsmul_add, Int.two_mul, add_zsmul]

theorem zsmul_mul (n m : Int) (a : G) : (n * m) * a = n * (m * a) := mul_zsmul n m a

/-- Any commutative group has the usual multiples. -/
@[reducible] def module (G : Type) [AddCommGroup G] : IntModule G :=
  let times : Nat → G → G := fun n a => Nat.rec 0 (fun _ s => s + a) n
  have plus : ∀ n m a, times (n + m) a = times n a + times m a := by
    intro n m a
    induction m with
    | zero => exact (add_zero _).symm
    | succ m ih => exact (congrArg (· + a) ih).trans (add_assoc ..)
  { nsmul := ⟨times⟩
    zsmul := ⟨fun n a => times n.toNat a - times (-n).toNat a⟩
    zero_zsmul := fun _ => sub_self _
    one_zsmul := fun a => by
      change (0 + a) - 0 = a
      rw [zero_add, sub_eq_add_neg, neg_zero, add_zero]
    zsmul_natCast_eq_nsmul := fun n a => by
      change times _ a - times (-(n : Int)).toNat a = times n a
      rw [show (-(n : Int)).toNat = 0 by omega, Int.toNat_natCast]
      change _ - 0 = _
      rw [sub_eq_add_neg, neg_zero, add_zero]
    add_zsmul := fun n m a => by
      change times (n+m).toNat a - times (-(n+m)).toNat a =
        (times n.toNat a - times (-n).toNat a) + (times m.toNat a - times (-m).toNat a)
      have e : times ((n+m).toNat + ((-n).toNat + (-m).toNat)) a =
          times ((-(n+m)).toNat + (n.toNat + m.toNat)) a := by congr 1; omega
      simp only [plus] at e
      generalize times (n+m).toNat a = s at *
      generalize times (-(n+m)).toNat a = t at *
      generalize times n.toNat a = u at *
      generalize times (-n).toNat a = v at *
      generalize times m.toNat a = y at *
      generalize times (-m).toNat a = z at *
      rw [sub_eq_iff]
      have : s = t + (u + y) - (v + z) := by rw [← e, add_sub_cancel]
      rw [this]
      simp only [sub_eq_add_neg, neg_add]
      simp only [add_assoc, add_comm, add_left_comm] }

/-! ### Sums over windows -/

def total (l : List G) : G := l.foldr (· + ·) 0
def sum (l : List Int) : Int := l.foldr (· + ·) 0

/-- THE WINDOW THEOREM. Split the scalar in any way at all: windows of any
width, signed or not, in any order. If every table entry that is read is the
multiple of B that its part stands for, the sum of the entries is the multiple
of B by the sum of the parts. What remains is arithmetic on whole numbers. -/
theorem windows (B : G) (parts : List (Int × G)) (table : ∀ e ∈ parts, e.2 = e.1 * B) :
    total (parts.map (·.2)) = sum (parts.map (·.1)) * B := by
  induction parts with
  | nil => exact (zero_zsmul B).symm
  | cons e rest ih =>
    simp only [total, sum, List.map_cons, List.foldr_cons] at ih ⊢
    rw [ih fun x hx => table x (List.mem_cons_of_mem _ hx), table e (List.mem_cons_self ..), add_zsmul]

/-- Signed digits of width w, lowest first, and what is left after n of them.
`borrow` decides for each digit whether to take it minus 2^w and carry one. -/
def digits (w : Nat) (borrow : Nat → Bool) : Nat → Nat → List Int × Nat
  | 0, m => ([], m)
  | n+1, m =>
    let low := m % 2^w
    let (d, c) : Int × Nat := if borrow low then ((low : Int) - 2^w, 1) else (low, 0)
    let (rest, tail) := digits w borrow n (m / 2^w + c)
    (d :: rest, tail)

/-- The number that digits stand for, the first with weight 2^at. -/
def weigh (w at_ : Nat) : List Int → List Int
  | [] => []
  | d :: rest => d * 2^at_ :: weigh w (at_ + w) rest

/-- The digits and the tail give the scalar back, for every rule of borrowing.
The tail matters: it holds the last carry, which may be there even when all
bits of the scalar have been used. -/
theorem digits_exact (w : Nat) (borrow : Nat → Bool) (n : Nat) : ∀ m at_ : Nat,
    sum (weigh w at_ (digits w borrow n m).1) + ((digits w borrow n m).2 : Int) * 2^(at_ + w*n) =
      (m : Int) * 2^at_ := by
  induction n with
  | zero => intro m at_; simp [digits, weigh, sum]
  | succ n ih =>
    intro m at_
    have split : (m : Int) = (m % 2^w : Nat) + 2^w * (m / 2^w : Nat) := by
      have := Nat.mod_add_div m (2^w)
      calc (m : Int) = ((m % 2^w + 2^w * (m / 2^w) : Nat) : Int) := by rw [this]
        _ = _ := by simp
    have e : at_ + w * (n+1) = at_ + w + w * n := by rw [Nat.mul_succ]; omega
    simp only [digits]
    have h := ih (m / 2^w + if borrow (m % 2^w) then 1 else 0) (at_ + w)
    have p : (2 : Int)^(at_ + w) = 2^at_ * 2^w := Semiring.pow_add ..
    split
    · next b =>
      simp only [b, if_true] at h
      simp only [weigh, sum, List.foldr_cons] at h ⊢
      rw [e, Int.add_assoc, h, p, split]
      simp only [Int.natCast_add, Int.natCast_one]
      grind
    · next b =>
      simp only [b] at h
      simp only [weigh, sum, List.foldr_cons] at h ⊢
      rw [e, Int.add_assoc]
      simp only [Bool.false_eq_true, if_false, Nat.add_zero] at h ⊢
      rw [h, p, split]
      grind

/-- With the usual rule, digits above half are taken minus 2^w, and a table
needs only the multiples up to half and their negatives. -/
theorem digits_small (w : Nat) (hw : 0 < w) (n : Nat) : ∀ m : Nat, ∀ d ∈ (digits w (2^(w-1) < ·) n m).1,
    -2^(w-1) < d ∧ d ≤ 2^(w-1) := by
  have half : 2^w = 2 * 2^(w-1) := by rw [← Nat.pow_succ']; congr 1; omega
  have halfI : (2:Int)^w = 2 * 2^(w-1) := by exact_mod_cast half
  have pos : 0 < 2^(w-1) := Nat.two_pow_pos _
  have cast : ((2^(w-1) : Nat) : Int) = 2^(w-1) := by simp
  induction n with
  | zero => intro m d h; simp [digits] at h
  | succ n ih =>
    intro m d h
    have lt : m % 2^w < 2^w := Nat.mod_lt _ (Nat.two_pow_pos _)
    simp only [digits, List.mem_cons] at h
    rcases h with rfl | h
    · rw [half] at lt ⊢
      rw [halfI, ← cast]
      generalize 2^(w-1) = H at *
      generalize m % (2 * H) = r at *
      split
      · next b => simp only [decide_eq_true_eq] at b; dsimp only; omega
      · next b => simp only [decide_eq_true_eq] at b; dsimp only; omega
    · exact ih _ d h

/-- The digits of a scalar, each read from a table, give its multiple. -/
theorem digits_sum (B : G) (w n m : Nat) (borrow : Nat → Bool) (parts : List (Int × G))
    (table : ∀ e ∈ parts, e.2 = e.1 * B)
    (all : parts.map (·.1) = weigh w 0 (digits w borrow n m).1 ++ [((digits w borrow n m).2 : Int) * 2^(w*n)]) :
    total (parts.map (·.2)) = (m : Int) * B := by
  have append : ∀ (l : List Int) (x : Int), sum (l ++ [x]) = sum l + x := by
    intro l x
    induction l with
    | nil => simp [sum]
    | cons a t ih => simp only [sum, List.cons_append, List.foldr_cons] at ih ⊢; rw [ih, Int.add_assoc]
  have e := digits_exact w borrow n m 0
  rw [Nat.zero_add] at e
  rw [windows B parts table, all, append, e]; simp

/-! ### The walk of EC_OP -/

variable {X : Type} [DecidableEq X]

/-- P + m*Q as the builtin computes it, for n bits of m from the lowest up. It
compares the two points before every bit, also before a bit that adds nothing,
and refuses when their x agree. -/
def walk {G : Type} [Add G] (x : G → X) : Nat → G → G → Nat → Option G
  | 0, S, _, _ => some S
  | n+1, S, D, m =>
    if x S = x D then none
    else walk x n (if m % 2 = 1 then S + D else S) (D + D) (m / 2)

/-- The walk is the same on two descriptions of the same points. -/
theorem walk_map {H : Type} [Add H] (f : G → H) (add : ∀ a b, f (a + b) = f a + f b) (x : H → X) (n : Nat) :
    ∀ S D m, walk x n (f S) (f D) m = (walk (fun a => x (f a)) n S D m).map f := by
  induction n with
  | zero => intro S D m; rfl
  | succ n ih =>
    intro S D m
    simp only [walk]
    split
    · rfl
    · rw [← ih, add D D]
      split
      · rw [add]
      · rfl

/-- The walk from S with D refuses at bit i exactly here: S is one of two
multiples of D. With low = m mod 2^i these are 2^i - low and -(2^i + low). -/
def Hit (S D : G) (m i : Nat) : Prop :=
  S = (2^i - (m % 2^i : Nat) : Int) * D ∨ S = -(2^i + (m % 2^i : Nat) : Int) * D

private theorem up (a b c d : Int) : (c - d) * a - b = a * c - (b + a * d) := by grind
private theorem down (a b c d : Int) : -(c + d) * a - b = -(a * c + (b + a * d)) := by grind

/-- After the lowest w bits the rest of the walk is a walk of its own, so the
refusals inside a window can be read off at its start. -/
theorem hit_shift (S D : G) (m w i : Nat) :
    Hit (S + (m % 2^w : Nat) * D) ((2^w : Nat) * D) (m / 2^w) i ↔ Hit S D m (w + i) := by
  have low : ((m % 2^(w+i) : Nat) : Int) = (m % 2^w : Nat) + 2^w * (m / 2^w % 2^i : Nat) := by
    rw [Nat.pow_add, Nat.mod_mul]; simp
  have p : (2:Int)^(w+i) = 2^w * 2^i := Semiring.pow_add ..
  have cast : (((2^w : Nat)) : Int) = 2^w := by simp
  have shift : ∀ k j : Int, k * 2^w - (m % 2^w : Nat) = j →
      (S + (m % 2^w : Nat) * D = k * ((2^w : Nat) * D) ↔ S = j * D) := by
    intro k j e
    rw [← zsmul_natCast_eq_nsmul, ← zsmul_natCast_eq_nsmul, cast, ← zsmul_mul, ← e, sub_zsmul,
      eq_comm (a := S), sub_eq_iff, eq_comm]
  unfold Hit
  rw [shift _ _ (show _ = (2:Int)^(w+i) - (m % 2^(w+i) : Nat) by rw [low, p, up]),
    shift _ _ (show _ = -((2:Int)^(w+i) + (m % 2^(w+i) : Nat)) by rw [low, p, down])]

/-- THE WALK THEOREM. When x tells points apart up to their sign, the walk
gives P + m*Q unless one of its n comparisons hits. The right side does not
mention any point on the way, so any other walk may be checked against it. -/
theorem walk_some (x : G → X) (sign : ∀ a b : G, x a = x b ↔ a = b ∨ a = -b) (n : Nat) :
    ∀ (S D : G) (m : Nat) (r : G), walk x n S D m = some r ↔
      (∀ i, i < n → ¬ Hit S D m i) ∧ r = S + (m % 2^n : Nat) * D := by
  induction n with
  | zero =>
    intro S D m r
    simp only [walk, Nat.pow_zero, Nat.mod_one, NatModule.zero_nsmul, add_zero, Option.some.injEq,
      Nat.not_lt_zero, false_implies, implies_true, true_and, eq_comm]
  | succ n ih =>
    intro S D m r
    have first : x S = x D ↔ Hit S D m 0 := by
      rw [sign]; unfold Hit
      simp only [Nat.pow_zero, Nat.mod_one, Int.pow_zero, Int.natCast_zero, Int.sub_zero, Int.add_zero,
        neg_zsmul, one_zsmul]
    have next : (if m % 2 = 1 then S + D else S) = S + (m % 2^1 : Nat) * D := by
      rcases Nat.mod_two_eq_zero_or_one m with e | e <;>
        simp [e, NatModule.one_nsmul, NatModule.zero_nsmul, add_zero]
    have twice : D + D = ((2^1 : Nat) : Nat) * D := by
      rw [show 2^1 = 1 + 1 from rfl, NatModule.add_nsmul, NatModule.one_nsmul]
    simp only [walk]
    split
    · next h =>
      simp only [reduceCtorEq, false_iff, _root_.not_and]
      intro clear; exact absurd (first.mp h) (clear 0 (Nat.succ_pos n))
    · next h =>
      rw [next, twice, show m / 2 = m / 2^1 from rfl, ih]
      have value : S + (m % 2^1 : Nat) * D + (m / 2^1 % 2^n : Nat) * ((2^1 : Nat) * D) =
          S + (m % 2^(n+1) : Nat) * D := by
        rw [add_assoc, ← NatModule.mul_nsmul, ← NatModule.add_nsmul, Nat.mul_comm (_ % _), ← Nat.mod_mul,
          ← Nat.pow_add, Nat.add_comm 1 n]
      rw [value]
      refine and_congr_left fun _ => ⟨fun clear i hi => ?_, fun clear i hi => ?_⟩
      · cases i with
        | zero => exact fun hit => h (first.mpr hit)
        | succ i => exact fun hit => clear i (by omega) ((hit_shift ..).mpr (Nat.add_comm i 1 ▸ hit))
      · exact fun hit => clear (1+i) (by omega) ((hit_shift ..).mp hit)

/-- WHEN ANOTHER WALK MAY BE USED. It may decline at any time and leave the
case to the walk above. If it answers, the answer has to be P + m*Q, and it
has to have made sure that none of the n comparisons hits, by whatever means. -/
theorem other_walk (x : G → X) (sign : ∀ a b : G, x a = x b ↔ a = b ∨ a = -b)
    (n : Nat) (S D : G) (m : Nat) (fast : Option G)
    (value : ∀ r, fast = some r → r = S + (m % 2^n : Nat) * D)
    (refuse : ∀ r, fast = some r → ∀ i, i < n → ¬ Hit S D m i) :
    fast.or (walk x n S D m) = walk x n S D m := by
  cases h : fast with
  | none => rfl
  | some r => exact ((walk_some x sign n S D m r).mpr ⟨refuse r h, value r h⟩).symm

/-- The usual way to make sure, window by window: with the sum T and the base B
at the start of a window of w bits, compare T with (2^j - low) B and with
-(2^j + low) B for each j < w, where low is the part of the digit below bit j.
Checking all windows is checking all comparisons of the walk. -/
theorem window_check (S D : G) (m w count : Nat) (hw : 0 < w)
    (clear : ∀ k, k < count → ∀ j, j < w →
      ¬ Hit (S + (m % 2^(w*k) : Nat) * D) ((2^(w*k) : Nat) * D) (m / 2^(w*k)) j) :
    ∀ i, i < w * count → ¬ Hit S D m i := by
  intro i hi hit
  refine clear (i / w) (Nat.div_lt_of_lt_mul hi) (i % w) (Nat.mod_lt i hw) ((hit_shift ..).mpr ?_)
  rwa [Nat.div_add_mod]

end Spec.Group

#print axioms Spec.Group.windows
#print axioms Spec.Group.digits_exact
#print axioms Spec.Group.digits_small
#print axioms Spec.Group.digits_sum
#print axioms Spec.Group.hit_shift
#print axioms Spec.Group.walk_some
#print axioms Spec.Group.other_walk
#print axioms Spec.Group.window_check
