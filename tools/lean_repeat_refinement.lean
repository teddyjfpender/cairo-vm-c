import lean_repeat
import lean_repeat_source

/-! Combine the parsed C kernel with the registered v4 semantics.
    A CvmValue is observed via an arbitrary whole-object decoder. -/
namespace CRepeat
open CairoVM CChunks CPlan

theorem written {s t : Store} {ap n : Nat} {x : Value}
    (ok : s.writeMany (writes ap x n) = .ok t) (a : Address) :
    t.read a = if a.segment = 1 ∧ ap ≤ a.offset ∧ a.offset < ap+n then some x
               else s.read a := by
  induction n generalizing s ap with
  | zero =>
    simp only [writes, Store.writeMany, Except.ok.injEq] at ok
    subst t
    rw [if_neg (by omega)]
  | succ n ih =>
    rw [writes, Store.writeMany] at ok
    split at ok
    · contradiction
    next mid h =>
      rw [ih ok, Store.read_write h]
      obtain ⟨seg,j⟩ := a
      simp only [Address.mk.injEq]
      split_ifs <;> first | rfl | omega

/-- The VM has one stack array in segment 1. Other allocations and
    out-of-range offsets retain their initial observation. -/
def view {Cell : Type} (decode : Cell → Option Value) (cap : Nat)
    (h : CFill.Heap Cell) (initial : Store) (a : Address) : Option Value :=
  if a.segment = 1 ∧ a.offset < cap then decode (h a.offset) else initial.read a

/-- Under the append guards, evaluate the preprocessed source on the actual
    slice [AP,AP+n), sourcing from AP-1. All resulting reads agree with
    the registered CPU, including holes and cells outside the write span.
    No hypothesis about the output of either execution is needed. -/
theorem source_registered {Cell : Type} (decode : Cell → Option Value)
    (h : CFill.Heap Cell) (bs : CAssignments.Bindings) (profile : ExecutionProfile)
    (stop : Address) (hint : Nat → Bool) (cap n : Nat) (s : State) (x : Value)
    (small : cap < 2^63) (space : s.regs.ap+n ≤ cap)
    (code : s.regs.pc.segment = 0) (fits : s.regs.pc.offset+n < 2^64)
    (ready : Ready s) (fresh : Fresh s) (plan : Covers s stop hint n)
    (rep : ∀ i < cap, decode (h i) = s.memory.read ⟨1,i⟩)
    (source : decode (h (s.regs.ap-1)) = some x) :
    ∃ h' t, CFill.exec CFill.program cap s.regs.ap (s.regs.ap-1) n h = some h' ∧
      Segment (Execution.Dispatch.registeredStep bs profile) stop
        (fun u => hint u.regs.pc.offset) s (rows s.regs n) t ∧
      t.memory.read = view decode cap h' s.memory ∧
      t.regs = ⟨⟨0,s.regs.pc.offset+n⟩,s.regs.ap+n,s.regs.fp⟩ ∧ Fresh t := by
  have pos : 0 < s.regs.ap := lt_of_lt_of_le ready.2.1 ready.2.2.1
  have src : s.regs.ap-1 < cap := by omega
  obtain ⟨t, store, segment, regs, final⟩ :=
    run_registered bs profile stop hint cap n s x small space code fits ready fresh plan
      ((rep _ src).symm.trans source)
  refine ⟨_, t, CFill.source_fill cap _ _ n h space (by omega) src,
    segment, ?_, regs, final⟩
  funext a
  rw [written store]
  obtain ⟨seg,j⟩ := a
  simp only [view, CFill.fill]
  by_cases isStack : seg = 1
  · subst seg
    by_cases inside : j < cap
    · simp only [true_and, if_pos inside]
      split <;> first | exact source.symm | exact (rep j inside).symm
    · simp [inside, show ¬(s.regs.ap ≤ j ∧ j < s.regs.ap+n) by omega]
  · simp [isStack]

end CRepeat
