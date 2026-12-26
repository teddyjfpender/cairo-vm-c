import CairoVM.Builtins.Registry
import CairoVM.Trace.Types

/-! Independent builtin output requests and segment validation over raw assigned cells. -/

open Lean CairoVM

private def readFelt (s : String) : Except String Felt := do
  let some n := s.toNat? | throw "invalid felt"
  let some x := Felt.ofCanonical? n | throw "noncanonical felt"
  return x

private def runCase (request : Json) : Except String Json := do
  let f ← Trace.decode (← request.getObjVal? "initial")
  let store ← (Store.empty.writeMany
    (f.memory.toList.map fun c => (c.address, c.value))).mapError reprStr
  let name ← request.getObjValAs? String "name"
  let used ← request.getObjValAs? Nat "used"
  let cap ← request.getObjValAs? Nat "capacity"
  let columns ← request.getObjValAs? (List Nat) "columns"
  let signature ← request.getObjValAs? (List String) "signature"
  let segment : Nat := if name == "segment_arena" then 3 else 2
  let base : Address := ⟨segment, 0⟩
  let mut signatures : Builtin.Ecdsa.Registry := ∅
  unless signature.isEmpty do
    let [r, s] := signature | throw "expected two signature components"
    signatures := Builtin.Ecdsa.register signatures base ⟨← readFelt r, ← readFelt s⟩
  let contract ← if name == "segment_arena" then
      pure (Builtin.SegmentArena.Runner.contract ⟨2⟩)
    else do
      let some kind := Builtin.Registry.Name.parse name | throw "unknown builtin"
      pure (kind.contract signatures)
  let b : Builtin.Binding := ⟨contract, ⟨segment, used, cap, none⟩⟩
  let mut values := #[]
  -- Requests are cell offsets, including outputs beyond the first row.
  for offset in columns do
    let i := offset % contract.width
    if h : i < contract.width then
      let result ← match contract.deduce store.read (b.base (offset / contract.width)) ⟨i,h⟩ with
        | .ok none => pure Json.null
        | .ok (some (.felt x)) => pure (Json.str (toString x.val))
        | .ok (some (.relocatable _)) => throw "unexpected pointer output"
        | .error _ => pure (Json.str "invalid_builtin")
      values := values.push result
    else throw "invalid column"
  let valid := b.validate store
  let stop := if valid then toJson (b.stop.segment, b.stop.offset) else Json.null
  return .arr #[.bool valid, stop, .arr values]

def main (args : List String) : IO Unit := do
  let [path] := args | throw (IO.userError "expected a JSONL builtin batch")
  for line in ← IO.FS.lines path do
    IO.println (← IO.ofExcept (Json.parse line >>= runCase)).compress
