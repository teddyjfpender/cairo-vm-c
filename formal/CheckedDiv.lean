import formal.Product
import formal.Hints

/-! Relate the arithmetic returned by each checked PC 6 kernel to the
    existence of a valid trace of the exact typed u64_safe_divmod image.
    Backend and operand order are arbitrary, as are both proposals. -/
namespace CCheckedDiv
open CvmHint

def product (native reverse : Bool) (b q : Nat) :=
  if native then CProduct.columns b (q%W) (q/W)
  else CProduct.portable reverse (q%W) (q/W) b

theorem kernel_eq (native reverse : Bool) (b : UInt64) (q : Nat) (hq : q < R) :
    product native reverse b.toNat q = b.toNat * q := by
  have hi : q / W < W := (Nat.div_lt_iff_lt_mul (by decide : 0 < W)).mpr hq
  have lo := Nat.mod_lt q (by decide : 0 < W)
  unfold product
  have eq : CProduct.columns b.toNat (q%W) (q/W) = b.toNat * q := by
    rw [CProduct.exact_columns b.toNat_lt lo hi, Nat.mod_add_div]
  split
  · exact eq
  · exact (CProduct.portable_exact reverse _ _ _ lo hi b.toNat_lt).trans eq

theorem accept_iff (native reverse : Bool) (a b : UInt64) (nz : b ≠ 0) (q r : Nat) :
    (q < R ∧ r < R ∧ r < b.toNat ∧ product native reverse b.toNat q + r = a.toNat) ↔
    (∃ w, Accept image a.toNat b.toNat w ∧ w.stack 8 = q ∧ w.stack 9 = r) := by
  rw [← guard_iff a b nz]
  by_cases h : q < R
  · rw [kernel_eq native reverse b q h]
  · simp [h]

theorem unique_proposal (native reverse : Bool) (a b : UInt64) (nz : b ≠ 0) (q r : Nat) :
    (q < R ∧ r < R ∧ r < b.toNat ∧ product native reverse b.toNat q + r = a.toNat) ↔
      q = (a / b).toNat ∧ r = (a % b).toNat :=
  (accept_iff native reverse a b nz q r).trans (word_iff a b nz q r)

#print axioms kernel_eq
#print axioms accept_iff
#print axioms unique_proposal
end CCheckedDiv
