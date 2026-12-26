import CairoVM.Execution.Dispatch

/-!
Use the separate v4 Lean checkout. A successful preassigned Stone step
alone is insufficient to invoke the v4 dispatcher. Check classification
for every fetched instruction, including on the first iteration.
-/
open CairoVM CairoVM.Execution.Base

namespace CStrict

def dedicated (s : MachineState Store) : Bool :=
  match fetch s.memory s.regs with
  | .ok i => i.classify.isSome
  | .error _ => false

theorem dispatch_edge {s t : MachineState Store} (edge : Transition .base s t)
    (classified : dedicated s = true) : Execution.Dispatch.step .base s = .ok t := by
  have ok := (step_ok_iff ..).mpr edge
  have valid := edge.1
  cases fetched : fetch s.memory s.regs with
  | error e => simp [dedicated, fetched] at classified
  | ok i =>
    have cls : i.classify.isSome = true := by simpa [dedicated, fetched] using classified
    have stone : i.opcodeExtension = .stone := by
      by_contra he
      rw [step_rejects_extension valid fetched he] at ok
      contradiction
    rw [Execution.Dispatch.step_eq_handler valid fetched cls, stone]
    exact Execution.Deduction.step_of_assigned ok

/-- A decoded, complete register list, checked against one fixed store. -/
def check (m : Store) (stop : Address) : Registers → List Registers → Bool
  | r, [] => decide (r.pc = stop)
  | r, t :: ts =>
    if r.pc = stop then false else
    dedicated ⟨r, m⟩ &&
      (match step .base ⟨r, m⟩ with
       | .error _ => false
       | .ok s => decide (s.regs = t) && check m stop t ts)

def lastReg : Registers → List Registers → Registers
  | r, [] => r
  | _, t :: ts => lastReg t ts

theorem dispatch_run {m stop r rows} (h : check m stop r rows = true) (fuel : Nat) :
    Runner.runUntil Execution.Dispatch.step .base stop fuel ⟨r, m⟩ =
      if rows.length ≤ fuel then .ok ⟨lastReg r rows, m⟩ else .error .fuelExhausted := by
  induction rows generalizing r fuel with
  | nil =>
    have ended : r.pc = stop := of_decide_eq_true h
    cases fuel <;> simp [Runner.runUntil, ended, lastReg]
  | cons t ts ih =>
    rw [check] at h
    split at h
    · contradiction
    next live =>
      obtain ⟨cls, ok⟩ := Bool.and_eq_true_iff.mp h
      split at ok
      · contradiction
      next u eq =>
        obtain ⟨regs, rest⟩ := Bool.and_eq_true_iff.mp ok
        have same : u = ⟨t, m⟩ := by
          have hr : u.regs = t := of_decide_eq_true regs
          have hm : u.memory = m := (step_sound eq).2.1
          cases u
          simp_all only
        have bridge := dispatch_edge (step_sound eq) cls
        rw [same] at bridge
        cases fuel with
        | zero => simp [Runner.runUntil, live]
        | succ n =>
          simpa [Runner.runUntil, live, bridge, lastReg] using ih rest n

end CStrict
