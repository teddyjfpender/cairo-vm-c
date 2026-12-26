import CairoVM.Field

/-!
Mathematical guards used by src/specialize.h and src/felt.c. These lemmas model LP64
unsigned arithmetic after C's unsigned conversion, with the decoded
signed offset. They concern the arithmetic of the optimization, independent
of the C compiler, pointer representation and allocation primitives.
-/
namespace CFast

open CairoVM

abbrev width : Nat := 18446744073709551616

/-- When AP and FP are in the low half, the single array-bound check
    implies both bounds on the mathematical signed address. -/
theorem index_ok {base cap : Nat} {delta : Int}
    (lo : base < width / 2) (small : cap ≤ width / 2)
    (neg : -32768 ≤ delta) (pos : delta < 32768) :
    ((base : Int) + delta) % (width : Int) < (cap : Int) ↔
    0 ≤ (base : Int) + delta ∧ (base : Int) + delta < (cap : Int) := by
  unfold width at *
  omega

/-- This is the unsigned carry guard in cvm_progression. -/
theorem no_carry {x step : Nat} (xok : x < width) (sok : step < width) :
    x ≤ (x + step) % width ↔ x + step < width := by
  unfold width at *
  omega

theorem one_add {x step : Nat} (ok : x + step < width) :
    Felt.add (Felt.ofNat x) (Felt.ofNat step) = Felt.ofNat ((x + step) % width) := by
  have h : width < feltModulus := by decide
  have a : x < feltModulus := by omega
  have b : step < feltModulus := by omega
  have c : x + step < feltModulus := by omega
  apply Fin.ext
  simp [Felt.add, Felt.ofNat, Nat.mod_eq_of_lt a, Nat.mod_eq_of_lt b,
    Nat.mod_eq_of_lt c, Nat.mod_eq_of_lt ok, c]

/-- The loop returns before the first carry, even if budget remains. -/
def words (step : Nat) : Nat → Nat → List Nat
  | 0, _ => []
  | n+1, x =>
    let y := (x + step) % width
    if y < x then [] else y :: words step n y

def sums (step : Felt) : Nat → Felt → List Felt
  | 0, _ => []
  | n+1, x =>
    let y := Felt.add x step
    y :: sums step n y

/-- Every prefix produced by the bounded word loop equals repeated Cairo
    field addition. The actual list length accounts for early fallback. -/
theorem prefix_eq {x step : Nat} (xok : x < width) (sok : step < width) (n : Nat) :
    (words step n x).map Felt.ofNat =
      sums (Felt.ofNat step) (words step n x).length (Felt.ofNat x) := by
  induction n generalizing x with
  | zero => rfl
  | succ n ih =>
    rw [words]
    split
    · rfl
    · rename_i safe
      have ok := (no_carry xok sok).mp (Nat.le_of_not_lt safe)
      simp only [List.map_cons, List.length_cons, sums, one_add ok]
      exact congrArg (List.cons _) (ih (Nat.mod_lt _ (by decide)))

/-- Splitting t[i] before it receives a carry from t[i-1] leaves the
    value in adjacent base-2^30 columns unchanged. -/
theorem split_column (t high incoming : Int) :
    t % 2^30 + incoming + 2^30 * (high + t / 2^30) =
      t + incoming + 2^30 * high := by
  omega

/-- The signed correction on columns 0 and 1 of the last fold.
    This also holds for negative t[9] with floor division. -/
theorem split_correction (t : Int) :
    (t % 2^11) * 2^19 + (t / 2^11) * 2^30 = t * 2^19 := by
  omega

/-- A high column of weight B^9 for B=2^30 can be replaced by
    -2^19 - 34*B^7, as the difference is a multiple of p. -/
theorem fold_column (x t : Int) :
    (x + t * 2^270) % (feltModulus : Int) =
      (x - t * 2^19 - 34 * t * 2^210) % (feltModulus : Int) := by
  have h : x + t * 2^270 =
      x - t * 2^19 - 34 * t * 2^210 + t * 2^19 * (feltModulus : Int) := by
    unfold feltModulus
    omega
  rw [h, Int.add_mul_emod_self_right]

/-- The last signed correction in felt_mul. The top bit of the
    four-word subtraction signals when the modulus must be added. -/
def finish (low q : Int) : Int :=
  let w := (low - q * (17 * 2^192 + 1)) % 2^256
  if w ≥ 2^255 then (w + feltModulus) % 2^256
  else if w ≥ feltModulus then w - feltModulus
  else w

theorem finish_eq {low q : Int}
    (h₁ : 0 ≤ low) (h₂ : low < 2^251)
    (q₁ : -(2^47) < q) (q₂ : q < 2^47) :
    finish low q = (low + q * 2^251) % (feltModulus : Int) := by
  have e : low + q * 2^251 =
      low - q * (17 * 2^192 + 1) + q * (feltModulus : Int) := by
    unfold feltModulus
    omega
  rw [e, Int.add_mul_emod_self_right]
  unfold finish
  dsimp only
  generalize hx : low - q * (17 * 2^192 + 1) = x
  unfold feltModulus at *
  by_cases neg : x < 0
  · have hw : x % 2^256 = x + 2^256 := by
      rw [← Int.add_emod_right]
      exact Int.emod_eq_of_lt (by omega) (by omega)
    have hp : x % ((feltModulus : Nat) : Int) = x + feltModulus := by
      rw [← Int.add_emod_right]
      exact Int.emod_eq_of_lt (by unfold feltModulus; omega) (by omega)
    rw [hw, hp, if_pos (by omega), Int.add_right_comm x, Int.add_emod_right]
    apply Int.emod_eq_of_lt <;> omega
  · rw [Int.emod_eq_of_lt (by omega : 0 ≤ x) (by omega : x < 2^256),
        if_neg (by omega)]
    split
    · have aux (a b : Int) : (a-b)%b = a%b := by
        rw [← Int.add_emod_right (a-b) b, Int.sub_add_cancel]
      rw [← aux x]
      exact (Int.emod_eq_of_lt (by omega) (by omega)).symm
    · exact (Int.emod_eq_of_lt (by omega) (by omega)).symm

theorem carry_ok {a b c : Nat} (ha : a < width) (hb : b < width)
    (hc : c < width) : a*b+c < width*width ∧ (a*b+c)/width < width := by
  have h := Nat.mul_le_mul (Nat.le_of_lt_succ ha) (Nat.le_of_lt_succ hb)
  unfold width at *
  omega

/-- Three little-endian words packed as an integer. -/
def pack (a b c : Nat) := a + b*width + c*width^2

/-- Model the three carry steps of mul_short. Each step uses the exact
    product and carry, bounded by carry_ok, before the final fold. -/
def short (a b c d : Nat) : Int :=
  let t₀ := a*d
  let t₁ := b*d + t₀/width
  let t₂ := c*d + t₁/width
  let high := t₂ / width
  let low : Nat := pack (t₀%width) (t₁%width) (t₂%width) + (high%2^59)*width^3
  finish low (high/2^59 : Nat)

theorem short_eq {a b c d : Nat} (ha : a < width) (hb : b < width)
    (hc : c < width) (hd : d < width) :
    short a b c d = ((Felt.mul (Felt.ofNat (pack a b c)) (Felt.ofNat d)).val : Int) := by
  have h₀ := carry_ok ha hd (show 0 < width by decide)
  have h₁ := carry_ok hb hd h₀.2
  have h₂ := carry_ok hc hd h₁.2
  have h₃ : pack a b c < feltModulus := by
    unfold pack width feltModulus at *
    omega
  have h₄ : d < feltModulus := Nat.lt_trans hd (by decide)
  change short a b c d = (((pack a b c % feltModulus) * (d % feltModulus) % feltModulus : Nat) : Int)
  rw [Nat.mod_eq_of_lt h₃, Nat.mod_eq_of_lt h₄, Int.natCast_emod]
  unfold short
  rw [finish_eq]
  · apply congrArg (fun z : Int => z % (feltModulus : Int))
    unfold pack
    rw [Nat.add_mul, Nat.add_mul, Nat.mul_right_comm b, Nat.mul_right_comm c]
    unfold width at *
    omega
  all_goals
    unfold pack width at *
    omega

end CFast
