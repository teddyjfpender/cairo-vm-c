import CairoVM.Execution.Deduction
import CairoVM.Builtins.RangeCheck

/-!
Guards for specialized ASSERT_EQ arithmetic and indirect runs.
The first results bind both inverse operand positions to the 64-bit
CairoVM subtraction and forward addition rules. The separate C differential
tests exercise operand addressing, atomic writes and fallbacks.
-/
namespace COperands
open CairoVM

/-- The word-sized subtraction in the increasing-address case cannot
underflow. A negative displacement negates the positive magnitude. -/
def displacement (x y : Nat) : Felt :=
  if y ≤ x then Felt.ofNat (x - y)
  else Felt.neg (Felt.ofNat (y - x))

theorem displacement_eq (x y : Nat) :
    displacement x y = Fin.ofNat feltModulus x - Fin.ofNat feltModulus y := by
  unfold displacement
  split
  next h =>
    change Felt.toZMod (Felt.ofNat (x - y)) =
      Felt.toZMod (Felt.ofNat x) - Felt.toZMod (Felt.ofNat y)
    rw [Felt.toZMod_ofNat, Felt.toZMod_ofNat, Felt.toZMod_ofNat, Nat.cast_sub h]
  next h =>
    change Felt.toZMod (Felt.neg (Felt.ofNat (y - x))) =
      Felt.toZMod (Felt.ofNat x) - Felt.toZMod (Felt.ofNat y)
    rw [Felt.toZMod_neg, Felt.toZMod_ofNat, Felt.toZMod_ofNat, Felt.toZMod_ofNat,
        Nat.cast_sub (show x ≤ y by omega), neg_sub]

theorem address_inverse (x y : Address) (hx : x.Valid64) (hy : y.Valid64)
    (same : x.segment = y.segment) :
    let d := Value.felt (displacement x.offset y.offset)
    (Value.relocatable x).sub (.relocatable y) = .ok d ∧
    d.add (.relocatable y) = .ok (.relocatable x) ∧
    (Value.relocatable y).add d = .ok (.relocatable x) := by
  have sub : (Value.relocatable x).sub (.relocatable y) =
      .ok (.felt (displacement x.offset y.offset)) :=
    (Value.sub_addresses_ok_iff ..).mpr ⟨hx, hy, same, by rw [displacement_eq]⟩
  have forward := Execution.Deduction.subtract_sound sub
  exact ⟨sub, forward, forward⟩

theorem segment_mismatch (x y : Address) (diff : x.segment ≠ y.segment) (q : Value) :
    (Value.relocatable x).sub (.relocatable y) ≠ .ok q := by
  intro ok
  exact diff ((Value.sub_addresses_ok_iff ..).mp ok).2.2.1

/-- The standard builtin checks exactly the high two 64-bit limbs.
The low limbs may attain their full word range. -/
theorem range128 (x : Felt) (a b c d : Nat) (ha : a < 2^64) (hb : b < 2^64)
    (repr : x.val = a + b * 2^64 + c * 2^128 + d * 2^192) :
    Builtin.RangeCheck.checkCell .standard (some (.felt x)) = true ↔ c = 0 ∧ d = 0 := by
  simp only [Builtin.RangeCheck.checkCell, Builtin.RangeCheck.Kind.bits, decide_eq_true_eq]
  omega

/-- The op0 slot remains identical even when the first instruction
advances AP. The plan requires op0's base register to be the same. -/
theorem same_slot (ap fp : Nat) (useFp inc : Bool) (d e : Int)
    (plan : d = e + (if !useFp && inc then 1 else 0)) :
    ((if useFp then fp else ap : Nat) : Int) + d =
    ((if useFp then fp else ap + (if inc then 1 else 0) : Nat) : Int) + e := by
  cases useFp <;> cases inc <;> simp at * <;> omega

/-- Consecutive signed off2 values bound every planned run. Combined
with the low-half entry guard this keeps AP and positive dst in range. -/
theorem span_bounds {ap n : Nat} {off last : Int}
    (low : ap < 2^63) (start : -32768 ≤ off) (stop : last < 32768)
    (plan : off + n = last + 1) :
    n ≤ 65536 ∧ ap + n + 32767 < 2^64 := by
  omega

def writes (seg : Int) (start : Nat) : List Value → List (Address × Value)
  | [] => []
  | v :: vs => (⟨seg,start⟩,v) :: writes seg (start+1) vs

/-- Every accepted prefix may be installed sequentially in a fresh
non-stack suffix. The exact previous stack view (holes included) and
freshness of the next suffix survive the batch. -/
theorem fresh_prefix (seg : Int) (space : 2 ≤ seg) (valid : seg < 2^63)
    (start : Nat) (vs : List Value) (m : Store)
    (bound : start + vs.length ≤ 2^64) (values : ∀ v ∈ vs, v.Valid64)
    (fresh : ∀ i ≥ start, m.read ⟨seg,i⟩ = none) :
    ∃ t, m.writeMany (writes seg start vs) = .ok t ∧
      (∀ i, t.read ⟨1,i⟩ = m.read ⟨1,i⟩) ∧
      (∀ i ≥ start + vs.length, t.read ⟨seg,i⟩ = none) := by
  induction vs generalizing start m with
  | nil => exact ⟨m, rfl, fun _ => rfl, fresh⟩
  | cons v vs ih =>
    simp only [List.length_cons] at bound
    have address : Address.Valid64 ⟨seg,start⟩ := by
      simp only [Address.Valid64]
      omega
    have value := values v (.head _)
    have ⟨mid, hw⟩ : ∃ mid, m.write ⟨seg,start⟩ v = .ok mid := by
      simp [Store.write, address, value, fresh start le_rfl]
    have next : ∀ i ≥ start+1, mid.read ⟨seg,i⟩ = none := by
      intro i hi
      rw [Store.read_write hw]
      simp [show start ≠ i by omega, fresh i (by omega)]
    obtain ⟨t, done, stack, rest⟩ :=
      ih (start+1) mid (by omega) (fun x hx => values x (.tail _ hx)) next
    refine ⟨t, by simp only [writes, Store.writeMany, hw, done], ?_, ?_⟩
    · intro i
      rw [stack, Store.read_write hw]
      simp [show seg ≠ 1 by omega]
    · simp only [List.length_cons]
      exact fun i hi => rest i (by omega)

/-- The same unsigned magnitude calculation handles two word-sized felts. -/
theorem felt_difference (x y : Felt) :
    displacement x.val y.val = Felt.sub x y := by
  rw [displacement_eq]
  have hx : Fin.ofNat feltModulus x.val = x := Fin.ext (Nat.mod_eq_of_lt x.isLt)
  have hy : Fin.ofNat feltModulus y.val = y := Fin.ext (Nat.mod_eq_of_lt y.isLt)
  rw [hx, hy]
  rfl

/-- A zero test on a stored felt must include all four limbs. -/
theorem zero_words (x : Felt) (a b c d : Nat)
    (repr : x.val = a + b * 2^64 + c * 2^128 + d * 2^192) :
    x = 0 ↔ a = 0 ∧ b = 0 ∧ c = 0 ∧ d = 0 := by
  rw [Fin.ext_iff]
  change x.val = 0 ↔ _
  omega

/-- When the first operand is zero, the other felt is the sum and
the first is the product. -/
theorem zero_left (x : Felt) :
    (Value.felt 0).add (.felt x) = .ok (.felt x) ∧
    (Value.felt 0).mul (.felt x) = .ok (.felt 0) := by
  have zero : Felt.toZMod 0 = 0 := rfl
  have sum : Felt.add 0 x = x := by
    change Felt.toZMod (Felt.add 0 x) = Felt.toZMod x
    rw [Felt.toZMod_add, zero, zero_add]
  have product : Felt.mul 0 x = 0 := by
    change Felt.toZMod (Felt.mul 0 x) = Felt.toZMod 0
    rw [Felt.toZMod_mul, zero, zero_mul]
  simp [Value.add, Value.mul, sum, product]

/-- The missing factor is zero exactly when the numerator is zero and
the known factor is nonzero. Reject the ambiguous 0/0 case. -/
theorem zero_quotient (x : Felt) :
    Execution.Deduction.quotient (.felt 0) (.felt x) = some (.felt 0) ↔ x ≠ 0 := by
  have zero : Felt.toZMod 0 = 0 := rfl
  by_cases h : x = 0
  · simp [Execution.Deduction.quotient, h, (Felt.div?_eq_none_iff 0 0).mpr rfl]
  · have q : Felt.div? 0 x = some 0 :=
      Felt.div?_eq_some_iff.mpr ⟨h, by rw [zero, zero_div]⟩
    simp [Execution.Deduction.quotient, h, q]

end COperands
