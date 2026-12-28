import CairoVM.Field
import Mathlib.Tactic.Ring

/-!
Arithmetic for the native residue helpers and Poseidon. The proofs use
CairoVM's field modulus. The machine instruction semantics, register
allocation, compiler and pointer bounds remain outside this model.
-/
namespace CResidue
open CairoVM

abbrev R : Nat := 2^64
abbrev H : Nat := 2^59 + 17
abbrev W : Nat := 2^256

/-- Each added multiplication row fits the old four words plus one. -/
theorem row_bound {a b old : Nat} (ha : a < R) (hb : b < W) (ho : old < W) :
    old + a*b < R*W := by
  have bound := Nat.mul_le_mul (show a ≤ R-1 by omega) (show b ≤ W by omega)
  unfold R W at *
  omega

/-- The two independent carry chains can be added in either order.
    m0 and m1 are the low and high halves contributing to one column,
    f and g their respective carry bits. -/
theorem dual_carry (v m0 m1 f g : Nat) :
    let a := v + m1 + g
    let b := a%R + m0 + f
    b%R + R*(a/R + b/R) = v + m0 + m1 + f + g := by
  have s := Nat.mod_add_div (v+m1+g) R
  have t := Nat.mod_add_div ((v+m1+g)%R+m0+f) R
  dsimp only
  rw [Nat.mul_add]
  omega

def correction (x n : Nat) := (n - x%n)%n
def cancel (x n k : Nat) :=
  x/n + (if x%n = 0 then 0 else 1) + correction x n * k

/-- Negating the low digits leaves only the zero/nonzero carry. -/
theorem cancel_eq (x n k : Nat) (hn : 0 < n) :
    n * cancel x n k = x + correction x n * (1 + n*k) := by
  have carry : x%n + correction x n = n * (if x%n = 0 then 0 else 1) := by
    unfold correction
    have h := Nat.mod_lt x hn
    split
    · rename_i z
      simp [z]
    · rw [Nat.mod_eq_of_lt (show n - x%n < n by omega), Nat.mul_one]
      omega
  unfold cancel
  rw [Nat.mul_add, Nat.mul_add, Nat.mul_left_comm n (correction x n),
      Nat.mul_add (correction x n) 1, Nat.mul_one]
  have div := Nat.mod_add_div x n
  omega

/-- Both implementations clear three words, then a fourth. This is the
    exact Montgomery identity before storing the four output words. -/
theorem reduce (x : Nat) :
    let mid := cancel x (2^192) H
    let out := cancel mid R (2^128 * H)
    ∃ m < W, W*out = x + feltModulus*m := by
  let mid := cancel x (2^192) H
  have lo := cancel_eq x (2^192) H (by decide)
  have hi := cancel_eq mid R (2^128 * H) (by decide)
  have a := Nat.mod_lt (2^192 - x%(2^192)) (show 0 < 2^192 by decide)
  have b := Nat.mod_lt (R - mid%R) (show 0 < R by decide)
  change 2^192*mid = x + correction x (2^192) * feltModulus at lo
  change R*cancel mid R (2^128*H) = mid + correction mid R * feltModulus at hi
  refine ⟨correction x (2^192) + 2^192 * correction mid R, ?_, ?_⟩
  · unfold correction
    unfold R W at *
    omega
  · rw [Nat.mul_comm _ feltModulus] at lo hi
    change W*cancel mid R (2^128*H) = _
    rw [Nat.mul_add feltModulus]
    unfold R W feltModulus at *
    omega

/-- The stored product, multiplied by the Montgomery radix, represents
    the original product in CairoVM's canonical field. -/
theorem product (a b : Nat) :
    let mid := cancel (a*b) (2^192) H
    let out := cancel mid R (2^128 * H)
    Felt.ofNat (W*out) = Felt.ofNat (a*b) := by
  obtain ⟨m, _, h⟩ := reduce (a*b)
  dsimp only
  rw [h]
  apply Fin.ext
  simp [Felt.ofNat, Nat.add_mul_mod_self_left]

/-- One unsigned subtraction, including the incoming borrow. -/
theorem sub_word {a b c : Nat} (ha : a < R) (hb : b < R) (hc : c ≤ 1) :
    let d := (a+R-b)%R
    let carry := if a < b ∨ d < c then 1 else 0
    a + R*carry = (d+R-c)%R + b + c := by
  dsimp only
  unfold R at *
  split <;> omega

/-- A wrapped subtraction followed by addition of k*p is exact when
    the required integer answer fits. -/
theorem subtract {a b k : Nat} (ha : a < W) (hb : b < W)
    (lo : b ≤ a + k*feltModulus) (hi : a + k*feltModulus < b + W) :
    ((a + W - b)%W + k*feltModulus)%W = a + k*feltModulus - b := by
  unfold W at *
  omega

/-- An already short input requires no correction, including zero. -/
theorem tidy {a : Nat} (ha : a < W) :
    let k := a / 2^251 - 1
    k * feltModulus ≤ a ∧ a - k*feltModulus < 2*feltModulus := by
  unfold W feltModulus at *
  omega

/-- z can enter the keyed cube below 8p, becoming x below 9p. Even
    without a prior reduction, the cube is below 2p. Thus the next
    z = s0 + s1 + 4p - 2*cube fits the same 8p bound. -/
theorem cube {x sq out m n : Nat} (hx : x < 9*feltModulus)
    (hs : W*sq = x*x + feltModulus*m) (hm : m < W)
    (ho : W*out = sq*x + feltModulus*n) (hn : n < W) :
    sq < W ∧ out < 2*feltModulus := by
  have bound := Nat.mul_le_mul hx.le hx.le
  have second := Nat.mul_le_mul_left sq hx.le
  rw [Nat.mul_comm sq (9*feltModulus)] at second
  unfold W feltModulus at *
  omega

/-- Each mixed row stays within its word budget. The third row
    can be fed to the next keyed cube directly. -/
theorem mix_bound {x y z k : Nat}
    (hx : x < 2*feltModulus) (hy : y < 2*feltModulus)
    (hz : z < 2*feltModulus) (hk : k < feltModulus) :
    3*x + y + z < W ∧ y ≤ x + z + 2*feltModulus ∧
    x + z + 2*feltModulus - y < W ∧
    2*z ≤ x + y + 4*feltModulus ∧
    x + y + 4*feltModulus - 2*z + k < 9*feltModulus := by
  unfold W feltModulus at *
  omega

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
    (hx : x < 2*feltModulus) (hy : y < 2*feltModulus)
    (hu : u < 4*feltModulus) (hv : v < 8*feltModulus)
    (hw : w < 2*feltModulus) (hk : k < feltModulus) :
    x+y < 4*feltModulus ∧ y ≤ x + 2*feltModulus ∧
    x + 2*feltModulus - y < 8*feltModulus ∧
    2*(u+v+w) < W ∧ 2*u < 8*feltModulus ∧
    2*w ≤ u + 4*feltModulus ∧ u + 4*feltModulus - 2*w < 8*feltModulus ∧
    u + 4*feltModulus - 2*w + k < 9*feltModulus ∧
    2*u+(v+w) < W ∧ v+w < W := by
  unfold W feltModulus at *
  omega

/-- The last multiply of the scalar inner loop consumes twice the
    keyed input. The resulting doubled cube remains below 3p. -/
theorem double_cube {x sq out m n : Nat} (hx : x < 9*feltModulus)
    (hs : W*sq = x*x + feltModulus*m) (hm : m < W)
    (ho : W*out = sq*(2*x) + feltModulus*n) (hn : n < W) :
    2*x < W ∧ sq < W ∧ out < 3*feltModulus := by
  have bound := Nat.mul_le_mul hx.le hx.le
  have second := Nat.mul_le_mul_left sq (show 2*x ≤ 18*feltModulus by omega)
  rw [Nat.mul_comm sq (18*feltModulus)] at second
  unfold W feltModulus at *
  omega

theorem double_mix {u v w2 k : Nat} (hu : u < 4*feltModulus)
    (hv : v < 8*feltModulus) (hw : w2 < 3*feltModulus)
    (hk : k < feltModulus) :
    2*(u+v)+w2 < W ∧ 2*u < 8*feltModulus ∧
    w2 ≤ u+k+4*feltModulus ∧ u+k+4*feltModulus-w2 < 9*feltModulus := by
  unfold W feltModulus at *
  omega

/-- The portable addition computes the same bit as the native carry. -/
theorem add_word {a b c : Nat} (ha : a < R) (hb : b < R) (hc : c ≤ 1) :
    let x := (a+b)%R
    let carry := if x < a ∨ (x+c)%R < x then 1 else 0
    (x+c)%R + R*carry = a+b+c := by
  dsimp only
  unfold R at *
  split <;> omega

/-- A high-word tie needs correction precisely when the low 192 bits
    are nonzero. The resulting addition agrees with CairoVM.Felt.add. -/
theorem add_felt (a b : Felt) :
    let s := a.val + b.val
    let c := if H + (if s%(2^192) = 0 then 1 else 0) ≤ s/(2^192) then 1 else 0
    s - c*feltModulus = (Felt.add a b).val := by
  have test : H + (if (a.val+b.val)%(2^192) = 0 then 1 else 0) ≤
      (a.val+b.val)/(2^192) ↔ feltModulus ≤ a.val+b.val := by
    unfold H feltModulus
    split <;> omega
  dsimp only
  by_cases h : a.val+b.val < feltModulus
  · have no := mt test.mp (not_le.mpr h)
    rw [if_neg no]
    simp [Felt.add, h]
  · have yes := test.mpr (Nat.le_of_not_lt h)
    rw [if_pos yes]
    simp [Felt.add, h]

/-- A borrow in the four-word subtraction is exactly bit 255 of the
    wrapped value. Adding p on borrow gives CairoVM.Felt.sub. -/
theorem sub_felt (a b : Felt) :
    let d := (a.val + W - b.val)%W
    (d + (d / 2^255)*feltModulus)%W = (Felt.sub a b).val := by
  have ha := a.isLt
  have hb := b.isLt
  change (((a.val + W - b.val)%W) + (((a.val + W - b.val)%W) / 2^255)*feltModulus)%W =
    (feltModulus - b.val + a.val)%feltModulus
  unfold W feltModulus at *
  by_cases le : b.val ≤ a.val
  · have small : a.val-b.val < 2^255 := by omega
    have hw : (a.val + 2^256 - b.val)%2^256 = a.val-b.val := by
      rw [Nat.mod_eq_sub_mod (show 2^256 ≤ a.val+2^256-b.val by omega),
          show a.val+2^256-b.val-2^256 = a.val-b.val by omega,
          Nat.mod_eq_of_lt (show a.val-b.val < 2^256 by omega)]
    have hp : (feltModulus - b.val + a.val)%feltModulus = a.val-b.val := by
      have p : b.val < feltModulus := b.isLt
      have q : a.val < feltModulus := a.isLt
      rw [Nat.mod_eq_sub_mod (show feltModulus ≤ feltModulus-b.val+a.val by omega),
          show feltModulus-b.val+a.val-feltModulus = a.val-b.val by omega,
          Nat.mod_eq_of_lt (show a.val-b.val < feltModulus by omega)]
    unfold feltModulus at hp
    rw [hw, hp, Nat.div_eq_of_lt small, Nat.zero_mul, Nat.add_zero,
        Nat.mod_eq_of_lt (show a.val-b.val < 2^256 by omega)]
  · have hb₁ : (a.val + 2^256 - b.val) / 2^255 = 1 := by omega
    have hw : 2^256 ≤ a.val+2^256-b.val+feltModulus := by
      unfold feltModulus
      omega
    have hp : feltModulus-b.val+a.val < feltModulus := by
      unfold feltModulus
      omega
    have eq : a.val+2^256-b.val+feltModulus-2^256 = feltModulus-b.val+a.val := by
      unfold feltModulus
      omega
    unfold feltModulus at hw hp eq
    rw [Nat.mod_eq_of_lt (show a.val + 2^256 - b.val < 2^256 by omega),
        hb₁, Nat.one_mul, Nat.mod_eq_sub_mod hw, eq,
        Nat.mod_eq_of_lt hp]
    exact Nat.mod_eq_of_lt (lt_of_lt_of_le hp (by decide))

/-- One exact chunk of power-of-two division. The correction fits in
    the low word. The quotient is canonical and multiplying back by
    the chunk recovers the input in CairoVM's field. -/
theorem divide_pow2 (a : Felt) {s : Nat} (hs : s ≤ 64) :
    let q := cancel a.val (2^s) (2^(192-s)*H)
    q < feltModulus ∧ Felt.ofNat (2^s * q) = a := by
  have pos : 0 < (2:Nat)^s := Nat.two_pow_pos _
  have hp : feltModulus = 1 + 2^s * (2^(192-s)*H) := by
    rw [← Nat.mul_assoc, ← Nat.pow_add, show s+(192-s) = 192 by omega]
    rfl
  have eq := cancel_eq a.val _ (2^(192-s)*H) pos
  rw [← hp] at eq
  have bound : correction a.val (2^s) < 2^s := Nat.mod_lt _ pos
  have upper := Nat.mul_le_mul_right feltModulus bound
  rw [Nat.succ_mul] at upper
  dsimp only
  constructor
  · apply Nat.lt_of_mul_lt_mul_left (a := 2^s)
    have := a.isLt
    omega
  · rw [eq]
    apply Fin.ext
    simp [Felt.ofNat, Nat.add_mul_mod_self_right, Nat.mod_eq_of_lt a.isLt]

/-- Replacing two separately corrected subtractions in the Jacobian
    join by one uses the same integer result, even before reduction. -/
theorem join_x {t h v : Nat} (hh : h ≤ 2*feltModulus)
    (hv : 2*v ≤ 3*feltModulus) :
    2*v + h ≤ 5*feltModulus ∧
    t + 2*feltModulus - h + 3*feltModulus - 2*v =
      t + 5*feltModulus - (2*v + h) := by omega

/-- The native square doubles exactly the six cross products before
    adding the four squares. -/
theorem square_terms (a b c d B : Nat) :
    let x := a + b*B + c*B*B + d*B*B*B
    let cross := a*b*B + a*c*B*B + a*d*B*B*B + b*c*B*B*B +
      b*d*B*B*B*B + c*d*B*B*B*B*B
    x*x = a*a + b*b*B*B + c*c*B*B*B*B + d*d*B*B*B*B*B*B +
      cross + cross := by
  dsimp only
  ring

end CResidue
