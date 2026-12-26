import lean_chunks_v4

/-!
Finite schedules of fuel cuts for the class loop. A resumption uses the
state that actually ran out of fuel. It cannot replay a successful prefix
or retry a failure. This statement needs no progress assumption about PC.
-/
namespace CSlices
open CairoVM CChunks

def resume (r : Result) (more : State → Result) : Result :=
  match r.reason with
  | .fuel => prepend r.rows (more r.last)
  | _ => r

theorem prepend_resume (xs : List Registers) (r : Result) (more : State → Result) :
    resume (prepend xs r) more = prepend xs (resume r more) := by
  cases r with
  | mk rows last reason => cases reason <;> simp [resume, prepend, List.append_assoc]

/-- A stop wins even if it coincides with the fuel cut. A failed tick
leaves the pre-step state and returns that exact error, with no retry. -/
theorem split (tick : Tick) (stop : Address) (a b : Nat) (s : State) :
    resume (scalar tick stop a s) (scalar tick stop b) = scalar tick stop (a+b) s := by
  induction a generalizing s with
  | zero =>
    by_cases hit : s.regs.pc = stop
    · cases b <;> simp [scalar, finish, hit, resume]
    · simp [scalar, finish, hit, resume, prepend]
  | succ a ih =>
    simp only [Nat.succ_add, scalar]
    by_cases hit : s.regs.pc = stop
    · simp [hit, resume, finish]
    simp only [if_neg hit]
    cases step : tick s with
    | error e => rfl
    | ok t => simp only [prepend_resume, ih]

def slices (plan : Nat → State → Batch) (tick : Tick) (stop : Address) :
    List Nat → State → Result
  | [], s => finish stop s
  | n :: ns, s => resume (hybrid plan tick stop n n s) (slices plan tick stop ns)

/-- Zero-sized calls, cuts inside an append or at a hint boundary, and
extra calls after stop all preserve the same observation. -/
theorem joined {plan : Nat → State → Batch} {tick : Tick} {stop : Address}
    {barrier : Barrier} (good : Valid plan tick stop barrier) (ns : List Nat) (s : State) :
    slices plan tick stop ns s = scalar tick stop ns.sum s := by
  induction ns generalizing s with
  | nil => rfl
  | cons n ns ih =>
    rw [slices, hybrid_eq good n n (Nat.le_refl _), funext ih, split, List.sum_cons]

/-- At a barrier the caller may supply a different scalar transition.
Away from barriers the registered CPU must match it. -/
theorem plan_slices (q : CPlan.Table) (bs : CAssignments.Bindings)
    (p : ExecutionProfile) (stop : Address) (tick : Tick)
    (clear : ∀ s, CPlan.blocked q s = false → tick s = Execution.Dispatch.registeredStep bs p s)
    (ns : List Nat) (s : State) :
    slices (CPlan.run q stop) tick stop ns s = scalar tick stop ns.sum s :=
  joined ((CPlan.run_valid q bs p stop).lift clear) ns s

theorem checked_slices {m stop r rows} (q : CPlan.Table) (bs : CAssignments.Bindings)
    (ns : List Nat) (ok : CStrict.check m stop r rows = true) :
    slices (CPlan.run q stop) (Execution.Dispatch.registeredStep bs .base) stop ns ⟨r,m⟩ =
      ⟨CStrictChunks.before r (rows.take ns.sum), ⟨CStrict.lastReg r (rows.take ns.sum),m⟩,
       if rows.length ≤ ns.sum then .stop else .fuel⟩ := by
  have good := CPlan.run_valid q bs .base stop
  rw [joined good, ← hybrid_eq good ns.sum ns.sum (Nat.le_refl _)]
  exact CStrictChunks.checked_plan q bs ns.sum ok

end CSlices
