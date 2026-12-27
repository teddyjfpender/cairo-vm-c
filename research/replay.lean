import Lean.Replay
import Lean.Util.CollectAxioms

/-! `lean --run research/replay.lean FILE.olean`

What the compiled file claims, checked again by the kernel. The elaborator of the file can
be told not to ask the kernel (`debug.skipKernelTC`), or to say something else than it
does. So this is a second process that reads the constants as data, imports only what the
file imports, and never runs the file's own code. -/
open Lean

def allowed : List Name := [``propext, ``Classical.choice, ``Quot.sound]

def main (args : List String) : IO UInt32 := do
  let [file] := args | throw (.userError "give one .olean file")
  initSearchPath (← findSysroot)
  let (data, _) ← readModuleData file
  for i in data.imports do
    unless i.module.getRoot ∈ [`Init, `Std] || (`formal.spec).isPrefixOf i.module do
      throw (.userError s!"it imports {i.module}. Use Init, Std and formal.spec")
  let mut own : Std.HashMap Name ConstantInfo := {}
  for info in data.constants do
    if let .axiomInfo _ := info then throw (.userError s!"{info.name} is an axiom")
    -- `native_decide` asks the compiler, and the kernel would run the file's own code.
    for a in [``Lean.reduceBool, ``Lean.reduceNat, ``Lean.ofReduceBool, ``Lean.ofReduceNat] do
      if info.getUsedConstantsAsSet.contains a then throw (.userError s!"{info.name} rests on {a}")
    own := own.insert info.name info
  let before ← importModules data.imports {}
  let env ← before.replay own
  let mut theorems := #[]
  for info in data.constants do
    if info.isUnsafe || info.isPartial then continue
    let (_, found) := ((CollectAxioms.collect info.name).run env).run {}
    for a in found.axioms do
      unless allowed.contains a do throw (.userError s!"{info.name} rests on {a}")
    if let .thmInfo _ := info then
      unless info.name.isInternal do theorems := theorems.push info.name
  IO.println s!"{theorems.size} theorems, no new axiom: {theorems.toList}"
  return 0
