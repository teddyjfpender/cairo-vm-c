import CairoVM.Execution.Base
import CairoVM.Trace.Types

/-!
The preassigned Stone rule reads operands in a different order from general
deduction. In particular a missing destination can precede an invalid indirect
source. Run the original rule through the first failure or budget exhaustion.
-/

open Lean CairoVM

private def row (r : Registers) : Json :=
  toJson #[toJson r.pc.segment, toJson r.pc.offset, toJson r.ap, toJson r.fp]

private def execute (request : Json) : Except String Json := do
  let f ← Trace.decode (← request.getObjVal? "initial")
  let budget ← request.getObjValAs? Nat "steps"
  unless f.profile == .base && f.successors.isEmpty && f.builtins.isEmpty do
    throw "expected an initial Stone state"
  let m ← (Store.empty.writeMany
    (f.memory.toList.map fun c => (c.address, c.value))).mapError reprStr
  let mut s : MachineState Store := ⟨f.initial, m⟩
  let mut rows := #[row s.regs]
  for _ in [:budget] do
    match Execution.Base.step .base s with
    | .ok next =>
      s := next
      rows := rows.push (row next.regs)
    | .error e =>
      return toJson #[toJson (reprStr e), toJson rows]
  return toJson #[Json.null, toJson rows]

def main (args : List String) : IO Unit := do
  let [path] := args | throw (IO.userError "expected a JSONL batch path")
  for line in ← IO.FS.lines path do
    IO.println (← IO.ofExcept (Json.parse line >>= execute)).compress
