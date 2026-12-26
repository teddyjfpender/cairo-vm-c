import CairoVM.Execution.Dispatch
import CairoVM.Trace.Types

/-!
Check an individual foreign execution, including the memory left by a failed step.
The proof concerns the finite witness decoded here. It does not certify the C
implementation, ABI, JSON transport, or other runs of the executable.
-/

open CairoVM

namespace CTrace

abbrev State := MachineState Store

inductive Follows (rule : CpuTransition Store) (p : ExecutionProfile) :
    State → List Registers → State → Prop where
  | empty (s : State) : Follows rule p s [] s
  | next {s t u rows} (edge : rule p s t) (rest : Follows rule p t rows u) :
      Follows rule p s (t.regs :: rows) u

def replay (step : CpuStep Store) (p : ExecutionProfile) :
    State → List Registers → Option State
  | s, [] => some s
  | s, r :: rs =>
    match step p s with
    | .error _ => none
    | .ok t => if t.regs = r then replay step p t rs else none

/-- Once the end instruction really preserves the whole state, repeated
    copies of its register row give the same result as executing every
    padding instruction. Equality of registers alone would not suffice. -/
theorem padding {step : CpuStep Store} {p s t rows}
    (prefixRun : replay step p s rows = some t)
    (fixed : step p t = .ok t) (n : Nat) :
    replay step p s (rows ++ List.replicate n t.regs) = some t := by
  induction rows generalizing s with
  | nil =>
    simp [replay] at prefixRun
    subst s
    simp only [List.nil_append]
    induction n with
    | zero => rfl
    | succ n ih => simp [List.replicate_succ, replay, fixed, ih]
  | cons r rs ih =>
    rw [List.cons_append, replay]
    rw [replay] at prefixRun
    cases e : step p s with
    | error _ => simp [e] at prefixRun
    | ok u =>
      by_cases h : u.regs = r
      · simp [e, h] at prefixRun
        simpa [h] using ih prefixRun
      · simp [e, h] at prefixRun

theorem replay_sound {step : CpuStep Store} {rule : CpuTransition Store}
    (sound : StepSound step rule) {p s rows t}
    (h : replay step p s rows = some t) : Follows rule p s rows t := by
  induction rows generalizing s with
  | nil =>
    simp [replay] at h
    subst t
    exact .empty s
  | cons r rs ih =>
    rw [replay] at h
    split at h
    · contradiction
    next u ok =>
      split at h
      next eq =>
        subst r
        exact .next (sound ok) (ih h)
      · contradiction

def included (m n : Store) : Bool :=
  m.bindings.all fun kv => decide (n.read kv.1 = some kv.2)

theorem included_sound {m n : Store} (h : included m n = true) {a v}
    (hv : m.read a = some v) : n.read a = some v := by
  exact of_decide_eq_true (List.all_eq_true.mp h (a, v) (Store.mem_bindings_iff.mpr hv))

theorem same_memory {m n : Store} (f : included m n = true) (g : included n m = true) :
    m.read = n.read := by
  funext a
  cases hm : m.read a with
  | some x => exact (included_sound f hm).symm
  | none =>
    cases hn : n.read a with
    | none => rfl
    | some y =>
      have hy := included_sound g hn
      rw [hm] at hy
      contradiction

def diagnostic : StepError → Trace.Outcome
  | .invalidInstruction _ => .rejected "decode" "invalid_instruction"
  | .unsupportedExtension _ => .rejected "step" "unsupported_extension"
  | .missingCell _ => .rejected "step" "missing_cell"
  | .conflictingWrite _ => .rejected "step" "conflicting_write"
  | .invalidAddress => .rejected "step" "invalid_address"
  | .invalidOperand => .rejected "step" "invalid_operand"
  | .arithmeticError => .rejected "step" "arithmetic"
  | .assertionFailed => .rejected "step" "assertion_failed"

def finish (step : CpuStep Store) (p : ExecutionProfile) (s : State)
    (count budget : Nat) (verdict : Trace.Outcome) : Bool :=
  if count = budget then decide (verdict = .executed)
  else if count < budget then
    match step p s with
    | .ok _ => false
    | .error e => decide (verdict = diagnostic e)
  else false

def Terminal (step : CpuStep Store) (p : ExecutionProfile) (s : State)
    (count budget : Nat) (verdict : Trace.Outcome) : Prop :=
  (count = budget ∧ verdict = .executed) ∨
  (count < budget ∧ ∃ e, step p s = .error e ∧ verdict = diagnostic e)

theorem finish_sound {step p s count budget verdict}
    (h : finish step p s count budget verdict = true) :
    Terminal step p s count budget verdict := by
  unfold finish at h
  split at h
  next eq => exact .inl ⟨eq, of_decide_eq_true h⟩
  next =>
    split at h
    next lt =>
      split at h
      · contradiction
      next e failed => exact .inr ⟨lt, e, failed, of_decide_eq_true h⟩
    · contradiction

def accepts (step : CpuStep Store) (p : ExecutionProfile) (s : State)
    (rows : List Registers) (mem : Store) (budget : Nat) (verdict : Trace.Outcome) : Bool :=
  match replay step p s rows with
  | none => false
  | some t =>
    included t.memory mem && included mem t.memory &&
      finish step p t rows.length budget verdict

theorem accepts_sound {step : CpuStep Store} {rule : CpuTransition Store}
    (sound : StepSound step rule) {p s rows mem budget verdict}
    (h : accepts step p s rows mem budget verdict = true) :
    ∃ t, Follows rule p s rows t ∧ t.memory.read = mem.read ∧
      Terminal step p t rows.length budget verdict := by
  unfold accepts at h
  split at h
  · contradiction
  next t ok =>
    simp only [Bool.and_eq_true] at h
    exact ⟨t, replay_sound sound ok, same_memory h.1.1 h.1.2, finish_sound h.2⟩

open Execution.Dispatch

theorem checked_execution {p s rows mem budget verdict}
    (h : accepts step p s rows mem budget verdict = true) :
    ∃ t, Follows Transition p s rows t ∧ t.memory.read = mem.read ∧
      Terminal step p t rows.length budget verdict :=
  accepts_sound step_sound h

open Lean

private def asStore (f : Trace.Fixture) : Except String Store :=
  (Store.empty.writeMany (f.memory.toList.map fun c => (c.address, c.value))).mapError reprStr

def check (request : Json) : Except String Bool := do
  let input ← Trace.decode (← request.getObjVal? "initial")
  let observed ← Trace.decode (← request.getObjVal? "observed")
  let budget ← request.getObjValAs? Nat "steps"
  let outputs ← request.getObjValAs? (Array (Nat × Nat)) "outputs"
  -- Trace.decode binds each public value to memory. Also require exactly
  -- the requested addresses, including when this projection is empty.
  let wanted := outputs.map fun (s, o) => Address.mk s o
  let ordered := wanted.qsort fun a b =>
    a.segment < b.segment || (a.segment == b.segment && a.offset < b.offset)
  unless input.layout.val == "plain" && input.builtins.isEmpty &&
      input.programBase == ⟨0, 0⟩ && input.initial.pc.segment == 0 &&
      input.initial.pc.offset < input.program.size &&
      input.outcome == .executed && input.successors.isEmpty && input.publicOutput.isEmpty &&
      observed.initial == input.initial && observed.profile == input.profile &&
      observed.layout.val == input.layout.val && observed.builtins.isEmpty &&
      observed.programBase == input.programBase && observed.program == input.program &&
      observed.publicInput == input.publicInput &&
      observed.publicOutput.map (·.address) == ordered do
    return false
  let start : State := ⟨input.initial, ← asStore input⟩
  return accepts step input.profile start observed.successors.toList
    (← asStore observed) budget observed.outcome

end CTrace

def main (args : List String) : IO Unit := do
  let [path] := args | throw (IO.userError "expected a JSONL witness file")
  for line in ← IO.FS.lines path do
    let result ← IO.ofExcept (Lean.Json.parse line >>= CTrace.check)
    IO.println (if result then "accepted" else "rejected")
