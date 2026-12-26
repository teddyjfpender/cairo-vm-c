import CairoVM.Hints.Relation

/-!
Arithmetic and memory guards of the direct CASM hints in src/quick.h.
The Cairo VM treats hint outputs as untrusted proposals. These lemmas
check the shortcuts and exhibit the exact write-once proposal supplied
to the CPU. The dispatch and CPU checks are separate obligations.
-/
namespace CQuick
open CairoVM

def pack (a b c d : Nat) := a + b * 2^64 + c * 2^128 + d * 2^192

/-- Every high limb below 2^59 identifies a canonical four-word value. -/
theorem canonical {a b c d : Nat} (ha : a < 2^64) (hb : b < 2^64)
    (hc : c < 2^64) (hd : d < 2^59) : pack a b c d < feltModulus := by
  unfold pack feltModulus
  omega

/-- Cast the public signed displacement to unsigned before the bias. -/
theorem signed_offset {k : Int} (lo : -2^31 ≤ k) (hi : k < 2^31) :
    (k + 32768) % 2^32 ≤ 65535 ↔ -32768 ≤ k ∧ k ≤ 32767 := by omega

def before (a b c d w x y z : Nat) : Prop :=
  d < z ∨ d = z ∧ (c < y ∨ c = y ∧ (b < x ∨ b = x ∧ a < w))

/-- High-limb comparison implements strict order. Reversing the arguments
and complementing the comparison includes equality for both LE tags. -/
theorem comparison {a b c d w x y z : Nat}
    (ha : a < 2^64) (hb : b < 2^64) (hc : c < 2^64)
    (hw : w < 2^64) (hx : x < 2^64) (hy : y < 2^64) :
    (before a b c d w x y z ↔ pack a b c d < pack w x y z) ∧
    (¬before w x y z a b c d ↔ pack a b c d ≤ pack w x y z) := by
  unfold before pack
  omega

/-- Combine the top five bits of lo with the low 59 bits of hi.
The sum represents OR of disjoint bit ranges. -/
def cross (lo hi : Nat) := lo / 2^59 + (hi * 32) % 2^64

/-- Model the unsigned shifts and low-bit mask in the 123-bit split. -/
theorem cross_bits {lo hi : Nat} (bound : lo < 2^64) :
    (lo >>> 59) ||| ((hi <<< 5) % 2^64) = cross lo hi ∧
    lo &&& (2^59 - 1) = lo % 2^59 := by
  have small : lo / 2^59 < 2^5 := by omega
  have high : (hi * 2^5) % 2^64 = 2^5 * (hi % 2^59) := by omega
  refine ⟨?_, Nat.and_two_pow_sub_one_eq_mod _ _⟩
  rw [Nat.shiftRight_eq_div_pow, Nat.shiftLeft_eq, high, Nat.or_comm,
      ← Nat.two_pow_add_eq_or_of_lt small]
  unfold cross
  omega

theorem split123 {a b c d : Nat} (ha : a < 2^64) :
    pack (cross b c) (cross c d) (d / 2^59) 0 = pack a b c d / 2^123 ∧
    pack a (b % 2^59) 0 0 = pack a b c d % 2^123 := by
  unfold pack cross
  omega

theorem split_words {a b c d : Nat} (ha : a < 2^64) (hb : b < 2^64) :
    (pack b c d 0, a) = (pack a b c d / 2^64, pack a b c d % 2^64) ∧
    (pack c d 0 0, pack a b 0 0) = (pack a b c d / 2^128, pack a b c d % 2^128) := by
  simp only [pack, Prod.mk.injEq]
  omega

/-- An uncapped LinearSplit is the Euclidean quotient and remainder. -/
theorem uncapped (a b cap : Nat) (ok : a / b ≤ cap) :
    let q := min (a / b) cap
    (q, a - b*q) = (a / b, a % b) := by
  simp only [min_eq_left ok, Nat.mod_eq_sub_mul_div]

/-- A fresh quotient and a fresh or already matching remainder form
an admissible proposal. No identifying assumption is made about inputs
and the old remainder. In particular it may have supplied an operand. -/
theorem supply_pair (s : MachineState Store) (q r : Address) (x y : Felt)
    (hq : q.Valid64) (hr : r.Valid64) (sep : q ≠ r)
    (fresh : s.memory.read q = none)
    (compatible : s.memory.read r = none ∨ s.memory.read r = some (.felt y)) :
    ∃ t, Hints.supply s [(q,.felt x),(r,.felt y)] = .ok t ∧
      t.regs = s.regs ∧ t.memory.read q = some (.felt x) ∧
      t.memory.read r = some (.felt y) ∧
      ∀ k, k ≠ q → k ≠ r → t.memory.read k = s.memory.read k := by
  let model : MemoryView := fun k =>
    if k = q then some (.felt x) else if k = r then some (.felt y) else s.memory.read k
  have extendsInput : model.Extends s.memory.read := by
    intro k v hv
    by_cases qk : k = q
    · subst k; rw [fresh] at hv; contradiction
    by_cases rk : k = r
    · subst k
      rcases compatible with hole | known
      · rw [hole] at hv; contradiction
      · simpa [model, qk] using (known.symm.trans hv)
    · simp [model, qk, rk, hv]
  have legal : ∀ p ∈ ([(q,.felt x),(r,.felt y)] : Hints.Proposal),
      p.1.Valid64 ∧ p.2.Valid64 ∧ model p.1 = some p.2 := by
    simp [model, hq, hr, Ne.symm sep, Value.Valid64]
  obtain ⟨t, done, _⟩ := Hints.supply_complete (s := s) extendsInput legal
  obtain ⟨regs, _, cells⟩ := Hints.supply_sound done
  refine ⟨t, done, regs, cells (q,.felt x) (.head _),
    cells (r,.felt y) (.tail _ (.head _)), ?_⟩
  intro k nq nr
  apply Hints.supply_frame done
  simp [Ne.symm nq, Ne.symm nr]


/-- The selector and signed displacement filters can be moved from the
hot path to installation. Dynamic capacity and presence are separate. -/
theorem ref_guard (fp off : Int) (lo : -2^31 ≤ fp) (hi : fp < 2^31)
    (l : -2^31 ≤ off) (h : off < 2^31) :
    (fp % 2^32 ≤ 1 ∧ (off + 32768) % 2^32 ≤ 65535) ↔
    (fp = 0 ∨ fp = 1) ∧ -32768 ≤ off ∧ off ≤ 32767 := by
  rw [signed_offset l h]
  omega

structure Words where
  a : Nat
  b : Nat
  c : Nat
  d : Nat
  deriving DecidableEq

def Words.val (w : Words) := pack w.a w.b w.c w.d

def word64 : Words := ⟨0,1,0,0⟩
def word128 : Words := ⟨0,0,1,0⟩

/-- No high limb or low bit may be ignored in a fast divisor tag. -/
theorem divisors (w : Words) (a : w.a < 2^64) (b : w.b < 2^64)
    (c : w.c < 2^64) :
    (w = word64 ↔ w.val = 2^64) ∧ (w = word128 ↔ w.val = 2^128) := by
  cases w
  simp [Words.val, word64, word128, pack] at *
  omega

inductive Kind where
  | lt | divmod | other

inductive Tag where
  | plain | lt128 | div64 | div128

/-- The tag only specializes static immediates. A dereference uses
the dynamic handler even if its current value equals a power of two. -/
def classify (op : Kind) (rhs : Option Words) : Tag :=
  match op with
  | .lt => if rhs = some word128 then .lt128 else .plain
  | .divmod =>
      if rhs = some word64 then .div64
      else if rhs = some word128 then .div128
      else .plain
  | .other => .plain

def proposal (op : Kind) (x y : Nat) : Option (Nat × Nat) :=
  match op with
  | .lt => some (if x < y then 1 else 0, 0)
  | .divmod => if y = 0 then none else some (x/y, x%y)
  | .other => none

def tagged (tag : Tag) (op : Kind) (x : Words) (y : Nat) : Option (Nat × Nat) :=
  match tag with
  | .plain => proposal op x.val y
  | .lt128 => some (if x.d = 0 ∧ x.c = 0 then 1 else 0, 0)
  | .div64 => some (pack x.b x.c x.d 0, x.a)
  | .div128 => some (pack x.c x.d 0 0, pack x.a x.b 0 0)

theorem high_test {x : Words} (a : x.a < 2^64) (b : x.b < 2^64) :
    x.d = 0 ∧ x.c = 0 ↔ x.val < 2^128 := by
  unfold Words.val pack
  omega

/-- Equality of proposals for every specialized arithmetic tag. The
ordinary case passes through unchanged, including division by zero.
A successful read of a static immediate must deliver its exact value.
The separate supply lemma checks aliasing and write-once memory. -/
theorem tagged_eq (op : Kind) (rhs : Option Words) (x : Words) (y : Nat)
    (a : x.a < 2^64) (b : x.b < 2^64)
    (read : ∀ w, rhs = some w → y = w.val) :
    tagged (classify op rhs) op x y = proposal op x.val y := by
  cases op with
  | other => rfl
  | lt =>
    simp only [classify]
    split
    next h =>
      rw [read _ h, show word128.val = 2^128 by decide]
      simp only [tagged, proposal, high_test a b]
    next => rfl
  | divmod =>
    simp only [classify]
    split
    next h =>
      rw [read _ h, show word64.val = 2^64 by decide]
      simp only [tagged, proposal, if_neg (show (2:Nat)^64 ≠ 0 by decide)]
      exact congrArg some (split_words (c:=x.c) (d:=x.d) a b).1
    next =>
      split
      next h =>
        rw [read _ h, show word128.val = 2^128 by decide]
        simp only [tagged, proposal, if_neg (show (2:Nat)^128 ≠ 0 by decide)]
        exact congrArg some (split_words (c:=x.c) (d:=x.d) a b).2
      next => rfl

end CQuick
