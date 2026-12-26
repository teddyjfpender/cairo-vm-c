import lean_assignments
import lean_chunks
import lean_plan
import lean_v4

/-! Bridge complete decoded traces checked by CStrict to the chunk scheduler.
The trace checker consumes successors while the C loop exposes pre-step rows.
Both forms are tied to the same final registers and frozen assignment. -/
namespace CStrictChunks
open CairoVM CairoVM.Execution.Base CChunks

def before : Registers → List Registers → List Registers
  | _, [] => []
  | r, t :: ts => r :: before t ts

theorem before_length (r : Registers) (xs : List Registers) :
    (before r xs).length = xs.length := by
  induction xs generalizing r <;> simp_all [before]

theorem before_join (r : Registers) (xs : List Registers) :
    before r xs ++ [CStrict.lastReg r xs] = r :: xs := by
  induction xs generalizing r <;> simp_all [before, CStrict.lastReg]

private def Certified (tick : Tick) : Prop :=
  ∀ {s t}, Transition .base s t → CStrict.dedicated s = true → tick s = .ok t

private theorem check_edge {m stop r t ts} {tick : Tick} (certified : Certified tick)
    (h : CStrict.check m stop r (t :: ts) = true) :
    r.pc ≠ stop ∧ tick ⟨r, m⟩ = .ok ⟨t, m⟩ ∧
    CStrict.check m stop t ts = true := by
  rw [CStrict.check] at h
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
      rw [same] at eq
      exact ⟨live, certified (step_sound eq) cls, rest⟩

/-- Cut the run just before any hint, or at any fuel or chunk limit.
The unconsumed suffix, even if nonempty, still passes the checker. -/
theorem checked_prefix {m stop r rows} {barrier : Barrier} (k : Nat)
    (ok : CStrict.check m stop r rows = true)
    (clear : ∀ q ∈ before r (rows.take k), barrier ⟨q, m⟩ = false) :
    Segment (Execution.Dispatch.step .base) stop barrier ⟨r,m⟩ (before r (rows.take k))
      ⟨CStrict.lastReg r (rows.take k),m⟩ ∧
    CStrict.check m stop (CStrict.lastReg r (rows.take k)) (rows.drop k) = true := by
  induction rows generalizing r k with
  | nil =>
    simp only [List.take_nil, List.drop_nil, before, CStrict.lastReg]
    exact ⟨.done, ok⟩
  | cons t ts ih =>
    cases k with
    | zero => exact ⟨.done, ok⟩
    | succ n =>
      obtain ⟨live, edge, rest⟩ := check_edge (tick:=Execution.Dispatch.step .base) CStrict.dispatch_edge ok
      simp only [List.take_succ_cons, List.drop_succ_cons, before, CStrict.lastReg] at clear ⊢
      obtain ⟨part, tail⟩ := ih n rest (fun q hq => clear q (List.mem_cons_of_mem r hq))
      exact ⟨.next live (clear r (by simp)) edge part, tail⟩

private theorem scalar_of_certified {tick : Tick} (certified : Certified tick)
    {m stop r rows} (fuel : Nat) (ok : CStrict.check m stop r rows = true) :
    scalar tick stop fuel ⟨r,m⟩ =
      ⟨before r (rows.take fuel), ⟨CStrict.lastReg r (rows.take fuel),m⟩,
        if rows.length ≤ fuel then .stop else .fuel⟩ := by
  induction rows generalizing r fuel with
  | nil =>
    have hit : r.pc = stop := of_decide_eq_true ok
    cases fuel <;> simp [scalar, CChunks.finish, hit, before, CStrict.lastReg]
  | cons t ts ih =>
    obtain ⟨live, edge, rest⟩ := check_edge certified ok
    cases fuel with
    | zero => simp [scalar, CChunks.finish, live, before, CStrict.lastReg]
    | succ n =>
      simp [scalar, live, edge, ih n rest, before, CStrict.lastReg, prepend]

/-- Unlike erasing the result to Runner.runUntil, the exact state at an
early fuel cut is retained. At the exact end PC stop wins over exhaustion. -/
theorem checked_scalar {m stop r rows} (fuel : Nat) (ok : CStrict.check m stop r rows = true) :
    scalar (Execution.Dispatch.step .base) stop fuel ⟨r,m⟩ =
      ⟨before r (rows.take fuel), ⟨CStrict.lastReg r (rows.take fuel),m⟩,
        if rows.length ≤ fuel then .stop else .fuel⟩ := by
  exact scalar_of_certified CStrict.dispatch_edge fuel ok

theorem checked_hybrid {m stop r rows} {plan : Nat → State → Batch} {barrier : Barrier}
    (good : Valid plan (Execution.Dispatch.step .base) stop barrier)
    (fuel : Nat) (ok : CStrict.check m stop r rows = true) :
    hybrid plan (Execution.Dispatch.step .base) stop fuel fuel ⟨r,m⟩ =
      ⟨before r (rows.take fuel), ⟨CStrict.lastReg r (rows.take fuel),m⟩,
        if rows.length ≤ fuel then .stop else .fuel⟩ := by
  rw [hybrid_eq good _ _ (Nat.le_refl _), checked_scalar fuel ok]

/-- A predecoder may cap each plan at any length, including zero.
The scheduler still respects dynamic fuel, hints and early stop. -/
def bounded (probe : Probe) (limit : State → Nat) (stop : Address)
    (barrier : Barrier) (fuel : Nat) (s : State) : Batch :=
  collect probe stop barrier (min fuel (limit s)) s

theorem bounded_valid {probe : Probe} {tick : Tick} {barrier : Barrier}
    (stop : Address) (limit : State → Nat) (good : Refines probe tick barrier) :
    Valid (bounded probe limit stop barrier) tick stop barrier := by
  intro n s
  obtain ⟨len, seg⟩ := collect_valid (target:=stop) good (min n (limit s)) s
  exact ⟨len.trans (Nat.min_le_left ..), seg⟩

/-- A direct hit can skip consulting registered owners. No inverse gets
that privilege. An independent proposal must succeed before the inverse. -/
def fast (bs : CAssignments.Bindings) (p : ExecutionProfile) (s : State) : Option State :=
  match CAssignments.probe s with
  | some t => some t
  | none => CAssignments.registered bs p s

theorem fast_valid (bs : CAssignments.Bindings) (p : ExecutionProfile)
    (stop : Address) (limit : State → Nat) (barrier : Barrier) :
    Valid (bounded (fast bs p) limit stop barrier) (Execution.Dispatch.registeredStep bs p)
      stop barrier := by
  apply bounded_valid
  intro s t _ ok
  unfold fast at ok
  split at ok
  next u hit =>
    cases ok
    exact CAssignments.probe_registered hit
  next => exact CAssignments.registered_sound ok

/-- Arbitrary memory effects at a boundary are allowed. The tick on every
clear instruction is exactly the registered dispatcher. This proof works
also with unassigned cells, invalid plans and failed executions. -/
theorem fast_hybrid (bs : CAssignments.Bindings) (p : ExecutionProfile)
    (stop : Address) (limit : State → Nat) (barrier : Barrier)
    (tick : Tick) (clear : ∀ s, barrier s = false → tick s = Execution.Dispatch.registeredStep bs p s)
    (fuel : Nat) (s : State) :
    hybrid (bounded (fast bs p) limit stop barrier) tick stop fuel fuel s =
      scalar tick stop fuel s :=
  hybrid_eq ((fast_valid bs p stop limit barrier).lift clear) fuel fuel (Nat.le_refl _) s

theorem checked_assignments {m stop r rows} (limit : State → Nat) (barrier : Barrier)
    (fuel : Nat) (ok : CStrict.check m stop r rows = true) :
    hybrid (bounded CAssignments.assign limit stop barrier)
        (Execution.Dispatch.step .base) stop fuel fuel ⟨r,m⟩ =
      ⟨before r (rows.take fuel), ⟨CStrict.lastReg r (rows.take fuel),m⟩,
        if rows.length ≤ fuel then .stop else .fuel⟩ := by
  exact checked_hybrid (barrier:=barrier)
    (bounded_valid stop limit (fun {_ _} _ hit => CAssignments.assign_dispatch hit)) fuel ok

/-- All reads on a checked frozen step were assigned. In particular, even
on an indirect load, the builtin registry has nothing to supply. This is
a fact about replay and does not justify skipping an absent live input. -/
theorem assigned_registered {s t : State} (bs : CAssignments.Bindings)
    (edge : Transition .base s t) (cls : CStrict.dedicated s = true) :
    Execution.Dispatch.registeredStep bs .base s = .ok t := by
  have dispatched := CStrict.dispatch_edge edge cls
  obtain ⟨valid, _, w, i, o, _, read, legal, encoding, stone, _, inputs, _⟩ := edge
  obtain ⟨_, a0, a1, _, pos0, _, read0, pos1, read1⟩ := inputs
  have fetched : fetch s.memory s.regs = .ok i := by
    have decoded := (decodeInstruction_ok_iff ..).mpr ⟨legal, encoding⟩
    simp [fetch, readCell, read, decoded, bind, Except.bind, Except.mapError]
  have dedicated : i.classify.isSome = true := by
    simpa [CStrict.dedicated, fetched] using cls
  have empty : Execution.Dispatch.requestFor .v4 s .base = none := by
    by_cases ind : i.op1Addr = .op0
    · simp only [Op1At, ind] at pos1
      obtain ⟨base, pointer, pos⟩ := pos1
      have h0 : op0Address s.regs i = .ok a0 := (offsetAddress_ok_iff ..).mpr pos0
      have h1 : op1Address s.regs i a0 (some o.op0) = .ok a1 := by
        simp only [op1Address, ind, pointer]
        exact (offsetAddress_ok_iff ..).mpr pos
      simp [Execution.Dispatch.requestFor, Execution.Dispatch.indirectOperand, valid,
        fetched, dedicated, stone, ExecutionProfile.supports, ind, h0, read0, h1, read1,
        guard, Except.toOption]
    · simp [Execution.Dispatch.requestFor, Execution.Dispatch.indirectOperand, valid,
        fetched, dedicated, stone, ExecutionProfile.supports, ind, guard, Except.toOption]
      intro a h; change none = some a at h; cases h
  unfold Execution.Dispatch.registeredStep Execution.Dispatch.registeredWith
  simp only [Execution.Dispatch.candidateFor, empty]
  exact dispatched

/-- The live-style registered scheduler and the preassigned checker agree
on the exact prefix at every fuel and plan limit. Compare them on one
decoded frozen store. Neither checker attests host-side hint effects. -/
theorem checked_fast {m stop r rows} (bs : CAssignments.Bindings)
    (limit : State → Nat) (barrier : Barrier)
    (fuel : Nat) (ok : CStrict.check m stop r rows = true) :
    hybrid (bounded (fast bs .base) limit stop barrier)
        (Execution.Dispatch.registeredStep bs .base) stop fuel fuel ⟨r,m⟩ =
      ⟨before r (rows.take fuel), ⟨CStrict.lastReg r (rows.take fuel),m⟩,
        if rows.length ≤ fuel then .stop else .fuel⟩ := by
  rw [hybrid_eq (fast_valid bs .base stop limit barrier) _ _ (Nat.le_refl _)]
  exact scalar_of_certified (assigned_registered bs) fuel ok

/-- The concrete plan scheduler on a checked capture agrees at *every*
fuel cut, even if the plan starts inside a previous append sequence.
The check concerns the frozen assignment supplied by the live reader. -/
theorem checked_plan {m stop r rows} (q : CPlan.Table) (bs : CAssignments.Bindings)
    (fuel : Nat) (ok : CStrict.check m stop r rows = true) :
    hybrid (CPlan.run q stop) (Execution.Dispatch.registeredStep bs .base) stop fuel fuel ⟨r,m⟩ =
      ⟨before r (rows.take fuel), ⟨CStrict.lastReg r (rows.take fuel),m⟩,
        if rows.length ≤ fuel then .stop else .fuel⟩ := by
  rw [hybrid_eq (CPlan.run_valid q bs .base stop) _ _ (Nat.le_refl _)]
  exact scalar_of_certified (assigned_registered bs) fuel ok

end CStrictChunks
