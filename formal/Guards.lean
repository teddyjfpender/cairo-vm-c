namespace CGuards

/-- One unsigned comparison discharges the frame bounds guard.
The uninitialized cell check in the caller remains necessary. -/
theorem frame (fp used : Nat) (reg : fp < 2^64) (size : used < 2^64) :
    (fp + (2^64-1)) % (2^64) < used ↔ 0 < fp ∧ fp ≤ used := by
  omega

/-- The bound and address obtained after a successful frame
check correspond to the mathematical predecessor. -/
theorem frame_index (fp used : Nat) (reg : fp < 2^64) (size : used < 2^64)
    (ok : (fp + (2^64-1)) % (2^64) < used) :
    fp ≠ 0 ∧ (fp + (2^64-1)) % (2^64) = fp-1 ∧ fp-1 < used := by
  have h := (frame fp used reg size).mp ok
  omega

/-- OP_HINT and OP_FUSED are 16 and 17, the ordinary kinds are 0
through 8, and the append family is 9 through 14. An already serviced
hint always resolves to the base kind before reaching this test. -/
theorem resolved (op kind : Nat) (tag : op ≤ 14 ∨ op = 16 ∨ op = 17) (base : kind ≤ 8) :
    let d := if 16 ≤ op then kind else op
    9 ≤ d ↔ 9 ≤ d ∧ d ≤ 14 := by
  dsimp
  split <;> omega

/-- A halt earlier than the current PC cannot enter this span by
unsigned wrap. This also applies to the sentinel 2^64-1. -/
theorem distance (pc stop n : Nat) (target : stop < 2^64) (room : pc+n < 2^64) :
    (stop + 2^64 - pc) % 2^64 < n ↔ pc ≤ stop ∧ stop - pc < n := by
  omega

/-- The bounds are an exclusive prefix sum. Testing each new OP_HINT
byte (excluding the already processed entry) accepts the same prefix
as comparing the two ends of the bounds array. -/
theorem barriers (bounds : Nat → Nat)
    (mono : ∀ i j, i ≤ j → bounds i ≤ bounds j) (pc n : Nat) :
    bounds (pc+1) = bounds (pc+n+1) ↔
      ∀ i, 1 ≤ i → i ≤ n → bounds (pc+i) = bounds (pc+i+1) := by
  constructor
  · intro eq i first last
    have := mono (pc+1) (pc+i) (by omega)
    have := mono (pc+i) (pc+i+1) (by omega)
    have := mono (pc+i+1) (pc+n+1) (by omega)
    omega
  · intro clear
    induction n with
    | zero => rfl
    | succ n ih =>
      have h := ih (fun i lo hi => clear i lo (by omega))
      have e := clear (n+1) (by omega) (by omega)
      exact h.trans e

/-- The direct register lookup table uses one-bit keys from the decoder.
A sparse or absent slot still requires the dynamic capacity and tag tests. -/
theorem select (ap fp : Nat) (i : Fin 2) :
    [ap,fp][i.val]'(by simp) = (if i.val = 0 then ap else fp) := by
  rcases i with ⟨v,h⟩
  have : v = 0 ∨ v = 1 := by omega
  rcases this with rfl|rfl <;> rfl

end CGuards

#print axioms CGuards.frame
#print axioms CGuards.frame_index
#print axioms CGuards.resolved
#print axioms CGuards.distance
#print axioms CGuards.barriers
#print axioms CGuards.select
