import CairoVM.Execution.Dispatch

/-!
A guarded, bounded, hint-free chunk can replace any sequence of CPU
steps in a loop which falls back at the first unsupported case. The
recorded prefix contains the registers *before* every successful step.
Failure retains the state before the failing step and the actual error.
These are decoded-state statements. They make no assumption about honest
hints and do not equate an arbitrary implementation with the Lean probe.
-/
namespace CChunks
open CairoVM

abbrev State := MachineState Store
abbrev Tick := State → Except StepError State
abbrev Probe := State → Option State
abbrev Barrier := State → Bool

inductive Reason where
  | stop
  | fuel
  | failed (error : StepError)

structure Result where
  rows : List Registers
  last : State
  reason : Reason

structure Batch where
  rows : List Registers
  last : State

/-- No barrier or end PC can be executed by the batch. The final state
is unrestricted, so the next PC may be a hint, stop or bad instruction. -/
inductive Segment (tick : Tick) (target : Address) (barrier : Barrier) :
    State → List Registers → State → Prop where
  | done {s} : Segment tick target barrier s [] s
  | next {s t u rows} (live : s.regs.pc ≠ target) (clear : barrier s = false)
      (edge : tick s = .ok t) (rest : Segment tick target barrier t rows u) :
      Segment tick target barrier s (s.regs :: rows) u

variable {tick : Tick} {target : Address} {barrier : Barrier}
  {s t u : State} {xs ys : List Registers}

theorem Segment.append (a : Segment tick target barrier s xs t)
    (b : Segment tick target barrier t ys u) :
    Segment tick target barrier s (xs ++ ys) u := by
  induction a with
  | done => exact b
  | next live clear edge _ ih => exact .next live clear edge (ih b)

/-- Split at *any* prefix, including the first unsupported or exhausted
step. Both halves are linked by the same intermediate store. -/
theorem Segment.split (h : Segment tick target barrier s xs t) (k : Nat) :
    ∃ m, Segment tick target barrier s (xs.take k) m ∧
          Segment tick target barrier m (xs.drop k) t := by
  induction h generalizing k with
  | done =>
    simp only [List.take_nil, List.drop_nil]
    exact ⟨_, .done, .done⟩
  | next live clear edge rest ih =>
    cases k with
    | zero => exact ⟨_, .done, .next live clear edge rest⟩
    | succ n =>
      obtain ⟨m, a, b⟩ := ih n
      exact ⟨m, .next live clear edge a, b⟩

/-- Arbitrary behavior on the other side of a boundary is allowed,
including a write proposal, callback, failure or builtin deduction. -/
theorem Segment.lift {other : Tick} (h : Segment tick target barrier s xs t)
    (same : ∀ s, barrier s = false → other s = tick s) :
    Segment other target barrier s xs t := by
  induction h with
  | done => exact .done
  | next live clear edge _ ih => exact .next live clear ((same _ clear).trans edge) ih

def prepend (xs : List Registers) (r : Result) : Result :=
  { r with rows := xs ++ r.rows }

def finish (target : Address) (s : State) : Result :=
  ⟨[], s, if s.regs.pc = target then .stop else .fuel⟩

def scalar (tick : Tick) (target : Address) : Nat → State → Result
  | 0, s => finish target s
  | n+1, s =>
    if s.regs.pc = target then finish target s else
    match tick s with
    | .error e => ⟨[], s, .failed e⟩
    | .ok t => prepend [s.regs] (scalar tick target n t)

theorem scalar_prefix (h : Segment tick target barrier s xs t)
    {fuel : Nat} (fits : xs.length ≤ fuel) :
    scalar tick target fuel s =
      prepend xs (scalar tick target (fuel - xs.length) t) := by
  induction h generalizing fuel with
  | done => simp [prepend]
  | next live clear edge rest ih =>
    cases fuel with
    | zero => simp at fits
    | succ n =>
      rw [scalar, if_neg live, edge]
      simp only [List.length_cons, Nat.succ_sub_succ_eq_sub]
      simp only [List.length_cons, Nat.succ_le_succ_iff] at fits
      rw [ih fits]
      simp [prepend]

def project (r : Result) : Except Runner.RunError State :=
  match r.reason with
  | .stop => .ok r.last
  | .fuel => .error .fuelExhausted
  | .failed e => .error (.step e)

/-- Erasing just the extra diagnostics recovers the repository runner. -/
theorem scalar_runner (step : CpuStep Store) (p : ExecutionProfile)
    (target : Address) (fuel : Nat) (s : State) :
    project (scalar (step p) target fuel s) = Runner.runUntil step p target fuel s := by
  induction fuel generalizing s with
  | zero =>
    by_cases live : s.regs.pc = target <;> simp [scalar, finish, project, Runner.runUntil, live]
  | succ n ih =>
    by_cases live : s.regs.pc = target
    · simp [scalar, finish, project, Runner.runUntil, live]
    · cases edge : step p s with
      | error e => simp [scalar, project, Runner.runUntil, live, edge]
      | ok t =>
        simp only [scalar, Runner.runUntil, if_neg live, edge]
        exact ih t

/-- A guard miss returns none. The caller owns the old state until
a complete specialized successor is available. -/
def Refines (probe : Probe) (tick : Tick) (barrier : Barrier) : Prop :=
  ∀ ⦃s t⦄, barrier s = false → probe s = some t → tick s = .ok t

def collect (probe : Probe) (target : Address) (barrier : Barrier) : Nat → State → Batch
  | 0, s => ⟨[], s⟩
  | n+1, s =>
    if s.regs.pc = target ∨ barrier s = true then ⟨[], s⟩ else
    match probe s with
    | none => ⟨[], s⟩
    | some t =>
      let b := collect probe target barrier n t
      ⟨s.regs :: b.rows, b.last⟩

def Valid (plan : Nat → State → Batch) (tick : Tick) (target : Address)
    (barrier : Barrier) : Prop :=
  ∀ n s, (plan n s).rows.length ≤ n ∧
    Segment tick target barrier s (plan n s).rows (plan n s).last

theorem collect_valid {probe : Probe} (good : Refines probe tick barrier) :
    Valid (collect probe target barrier) tick target barrier := by
  intro n s
  induction n generalizing s with
  | zero => exact ⟨Nat.le_refl _, .done⟩
  | succ n ih =>
    by_cases blocked : s.regs.pc = target ∨ barrier s = true
    · simp only [collect, if_pos blocked]
      exact ⟨Nat.zero_le _, .done⟩
    obtain ⟨live, clear⟩ := not_or.mp blocked
    have noHint : barrier s = false := Bool.eq_false_iff.mpr clear
    cases g : probe s with
    | none =>
      simp only [collect, if_neg blocked, g]
      exact ⟨Nat.zero_le _, .done⟩
    | some t =>
      simp only [collect, if_neg blocked, g]
      exact ⟨Nat.succ_le_succ (ih t).1, .next live noHint (good noHint g) (ih t).2⟩

/-- Each turn commits a nonempty batch or attempts one ordinary step.
A guard miss retries the original state, *including* its hint action.
The turn bound is a termination device. One turn per fuel unit suffices. -/
def hybrid (plan : Nat → State → Batch) (tick : Tick) (target : Address) :
    Nat → Nat → State → Result
  | 0, _, s => finish target s
  | _+1, 0, s => finish target s
  | n+1, f+1, s =>
    if s.regs.pc = target then finish target s else
    let b := plan (f+1) s
    match b.rows with
    | [] =>
      match tick s with
      | .error e => ⟨[], s, .failed e⟩
      | .ok t => prepend [s.regs] (hybrid plan tick target n f t)
    | r :: rs => prepend (r :: rs) (hybrid plan tick target n (f-rs.length) b.last)

/-- Fusing, splitting, truncating or declining to execute eligible chunks
preserves the whole successful prefix, final memory, exact register state
and first failing diagnostic. No injectivity of the PC sequence is needed. -/
theorem hybrid_eq {plan : Nat → State → Batch} (good : Valid plan tick target barrier)
    (turns fuel : Nat) (enough : fuel ≤ turns) (s : State) :
    hybrid plan tick target turns fuel s = scalar tick target fuel s := by
  induction turns generalizing s fuel with
  | zero =>
    have : fuel = 0 := by omega
    simp [this, hybrid, scalar]
  | succ n ih =>
    cases fuel with
    | zero => rfl
    | succ f =>
      have lower : f ≤ n := Nat.le_of_succ_le_succ enough
      by_cases stop : s.regs.pc = target
      · simp [hybrid, scalar, stop]
      obtain ⟨fits, seg⟩ := good (f+1) s
      simp only [hybrid, if_neg stop]
      cases rows : (plan (f+1) s).rows with
      | nil =>
        rw [scalar, if_neg stop]
        cases edge : tick s with
        | error => rfl
        | ok t => simp only [ih f lower t]
      | cons r rs =>
        rw [rows] at fits seg
        rw [scalar_prefix seg fits]
        simp only [List.length_cons, Nat.succ_sub_succ_eq_sub,
          ih _ ((Nat.sub_le f rs.length).trans lower)]

/-- No-hint plans are also valid if individual barriers execute any
other tick. The same memory and hint state are used at the boundary. -/
theorem Valid.lift {plan : Nat → State → Batch} {other : Tick}
    (good : Valid plan tick target barrier)
    (same : ∀ s, barrier s = false → other s = tick s) :
    Valid plan other target barrier :=
  fun n s => ⟨(good n s).1, (good n s).2.lift same⟩

theorem hybrid_runner {plan : Nat → State → Batch} {step : CpuStep Store}
    {p : ExecutionProfile} (good : Valid plan (step p) target barrier)
    (fuel : Nat) (s : State) :
    project (hybrid plan (step p) target fuel fuel s) =
      Runner.runUntil step p target fuel s := by
  rw [hybrid_eq good _ _ (Nat.le_refl _), scalar_runner]

/-- A successful fused execution has an independent dispatch derivation. -/
theorem hybrid_reaches {plan : Nat → State → Batch} {p : ExecutionProfile}
    (good : Valid plan (Execution.Dispatch.step p) target barrier) {fuel : Nat}
    (ok : project (hybrid plan (Execution.Dispatch.step p) target fuel fuel s) = .ok t) :
    ∃ n ≤ fuel, Runner.Reaches Execution.Dispatch.Transition p target n s t := by
  rw [hybrid_runner good] at ok
  exact Runner.runUntil_sound Execution.Dispatch.step_sound ok

end CChunks
