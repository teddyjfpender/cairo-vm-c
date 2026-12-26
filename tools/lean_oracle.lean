import CairoVM.Execution.Dispatch
import CairoVM.Trace.Types

/-!
A bounded CPU oracle. A request contains only the input state and the budget.
Take every successor from the existing Lean dispatcher. An error leaves the last
successful prefix observable, including its immutable memory.
-/

open Lean CairoVM

private def addressLT (a b : Trace.Binding) : Bool :=
  a.address.segment < b.address.segment ||
    (a.address.segment == b.address.segment && a.address.offset < b.address.offset)

private def runRequest (request : Json) : Except String Json := do
  let f ← Trace.decode (← request.getObjVal? "initial")
  unless f.layout.val == "plain" && f.builtins.isEmpty && f.successors.isEmpty &&
      f.programBase == ⟨0, 0⟩ && f.initial.pc.segment == 0 &&
      f.initial.pc.offset < f.program.size &&
      f.publicOutput.isEmpty && f.outcome == .executed do
    throw "expected a fresh plain CPU input"
  let limit ← request.getObjValAs? Nat "steps"
  let outputs ← request.getObjValAs? (List (Nat × Nat)) "outputs"
  let initial ← (Store.empty.writeMany
    (f.memory.toList.map fun c => (c.address, c.value))).mapError reprStr
  let mut s : MachineState Store := ⟨f.initial, initial⟩
  let mut history := #[]
  let mut verdict := Trace.Outcome.executed
  for _ in [:limit] do
    match Execution.Dispatch.step f.profile s with
    | .ok next =>
      s := next
      history := history.push s.regs
    | .error e =>
      let stage := match e with
        | .invalidInstruction _ => "decode"
        | _ => "step"
      verdict := .rejected stage (reprStr e)
      break
  let mut publicCells := #[]
  for (segment, offset) in outputs do
    let a : Address := ⟨segment, offset⟩
    let some v := s.memory.read a | throw s!"missing public output {segment}:{offset}"
    publicCells := publicCells.push (Trace.Binding.mk a v)
  let finalCells := s.memory.bindings.toArray.map fun (a, v) => Trace.Binding.mk a v
  return Trace.encode {f with
    successors := history
    memory := finalCells.qsort addressLT
    publicOutput := publicCells.qsort addressLT
    outcome := verdict}

def main (args : List String) : IO Unit := do
  let [path] := args | throw (IO.userError "expected one JSONL batch path")
  for line in ← IO.FS.lines path do
    IO.println (← IO.ofExcept (Json.parse line >>= runRequest)).compress
