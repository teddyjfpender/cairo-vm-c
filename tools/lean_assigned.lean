import CairoVM.Execution.Dispatch
import Lean.Data.Json.Parser

/-!
Check finite assigned CPU traces against the existing preassigned Stone semantics.
The checker receives the original JSONL requests and a separate response file.
Python checks byte identities, duplicate keys and hashes. The theorem is about decoded execution,
not serialization, the origin of assigned cells, or the C implementation itself.
-/
open Lean CairoVM CairoVM.Execution.Base

namespace CAssigned

inductive Follows (mem : Store) (stop : Address) : Registers → List Registers → Prop where
  | done {r} (last : r.pc = stop) : Follows mem stop r []
  | next {r t rs} (live : r.pc ≠ stop)
      (edge : Transition .base ⟨r, mem⟩ ⟨t, mem⟩)
      (rest : Follows mem stop t rs) : Follows mem stop r (t :: rs)

def accepts (mem : Store) (stop : Address) : Registers → List Registers → Bool
  | r, [] => decide (r.pc = stop)
  | r, t :: rs =>
    if r.pc = stop then false else
    match step .base ⟨r, mem⟩ with
    | .error _ => false
    | .ok s => if s.regs = t then accepts mem stop t rs else false

/-- A successful check binds all instruction fetches and operand reads to one
store and each register row to the declarative transition up to the first stop. -/
theorem accepted_frame {mem stop r rows} :
    accepts mem stop r rows = true ↔ Follows mem stop r rows := by
  constructor
  · intro h
    induction rows generalizing r with
    | nil => exact .done (of_decide_eq_true h)
    | cons t ts ih =>
      rw [accepts] at h
      split at h
      · contradiction
      next live =>
        split at h
        · contradiction
        next u ok =>
          split at h
          next eq =>
            have edge := step_sound ok
            have same : u = ⟨t, mem⟩ := by
              have sameMem : u.memory = mem := edge.2.1
              cases u
              simp_all only
            rw [same] at edge
            exact .next live edge (ih h)
          · contradiction
  · intro h
    induction h with
    | done last => simp [accepts, last]
    | next live edge _ ih =>
      simp [accepts, live, (step_ok_iff ..).mpr edge, ih]

/-- Determinism and the first-stop requirement fix the entire register trace,
including its length. No other complete transcript can pass on this memory. -/
theorem unique_frame {mem stop r xs ys}
    (left : accepts mem stop r xs = true) (right : accepts mem stop r ys = true) :
    xs = ys := by
  have a := accepted_frame.mp left
  have b := accepted_frame.mp right
  clear left right
  induction a generalizing ys with
  | done last =>
    cases b with
    | done => rfl
    | next live => exact False.elim (live last)
  | next live edge _ ih =>
    cases b with
    | done last => exact False.elim (live last)
    | next _ edge' rest =>
      have h := congrArg MachineState.regs (transition_deterministic edge edge')
      simp only at h
      cases h
      exact congrArg (List.cons _) (ih rest)

/-- The general dispatcher agrees at each accepted preassigned Stone step.
All three operands are present, so deduction cannot add a binding. -/
theorem dispatch_edge {s t : MachineState Store} (edge : Transition .base s t) :
    Execution.Dispatch.step .base s = .ok t := by
  have ok := (step_ok_iff ..).mpr edge
  have valid := edge.1
  cases fetched : fetch s.memory s.regs with
  | error e => simp [step, valid, fetched, bind, Except.bind] at ok
  | ok i =>
    have stone : i.opcodeExtension = .stone := by
      by_contra he
      rw [step_rejects_extension valid fetched he] at ok
      contradiction
    rw [Execution.Dispatch.step_eq_handler valid fetched, stone]
    exact Execution.Deduction.step_of_assigned ok

def terminal : Registers → List Registers → Registers
  | r, [] => r
  | _, t :: rest => terminal t rest

/-- For any fuel budget, the ordinary deducing dispatcher exhausts it before
the first stop or returns the exact terminal registers and unchanged store. -/
theorem dispatch_run {mem stop r rows} (h : accepts mem stop r rows = true)
    (fuel : Nat) :
    Runner.runUntil Execution.Dispatch.step .base stop fuel ⟨r, mem⟩ =
      if rows.length ≤ fuel then .ok ⟨terminal r rows, mem⟩ else .error .fuelExhausted := by
  have path := accepted_frame.mp h
  clear h
  induction path generalizing fuel with
  | done ended => cases fuel <;> simp [Runner.runUntil, ended, terminal]
  | next live edge _ ih =>
    cases fuel with
    | zero => simp [Runner.runUntil, live]
    | succ n =>
      simpa [Runner.runUntil, live, dispatch_edge edge, terminal] using ih n

private def within (a : Address) (n : Nat) : Bool :=
  a.segment < n && a.offset < 2^47

private def addr (n : Nat) (j : Json) : Except String Address := do
  let [s, o] := (← j.getArr?).toList | throw "expected address"
  let a : Address := ⟨Int.ofNat (← s.getNat?), ← o.getNat?⟩
  unless within a n do throw "address outside assigned bounds"
  return a

private def regs (n : Nat) (j : Json) : Except String Registers := do
  let [s, pc, ap, fp] := (← j.getArr?).toList | throw "expected registers"
  let r : Registers := ⟨⟨Int.ofNat (← s.getNat?), ← pc.getNat?⟩, ← ap.getNat?, ← fp.getNat?⟩
  unless within r.pc n && r.ap < 2^47 && r.fp < 2^47 do
    throw "registers outside assigned bounds"
  return r

private def word (j : Json) : Except String Value := do
  let n ← j.getNat?
  if h : n < feltModulus then return .felt ⟨n, h⟩
  throw "non-canonical felt"

private structure Image where
  id : String
  mem : Store
  size : Nat

private def header (j : Json) : Except String Nat := do
  let index ← j.getObjValAs? Nat "image"
  unless (← j.getObjValAs? String "profile") == "cairo-vm-lean/assigned-cpu/v1" &&
      index < 128 do throw "invalid assigned header"
  return index

private def image (j : Json) (index : Nat) : Except String Image := do
  let words ← j.getObjValAs? (Array Json) "words"
  unless (← header j) == index && !words.isEmpty && words.size ≤ 131072 do
    throw "invalid image"
  let mut m := Store.empty
  for c in words, i in [:words.size] do
    m ← (m.write ⟨0, i⟩ (← word c)).mapError reprStr
  return ⟨← j.getObjValAs? String "class_hash", m, words.size⟩

private def check (program : Image) (q a : Json) : Except String Nat := do
  for field in ["block", "transaction", "transaction_hash", "class_hash", "path"] do
    unless (← q.getObjVal? field) == (← a.getObjVal? field) do throw s!"mismatched {field}"
  unless (← q.getObjValAs? String "class_hash") == program.id do throw "mismatched image"
  let data ← q.getObjValAs? (Array (Array Json)) "segments"
  let n := data.size
  unless 2 ≤ n && n ≤ 1024 && (data[0]?.map Array.size) == some 2 &&
      data.foldl (fun t row => t + row.size) 0 ≤ 131072 do throw "invalid memory shape"
  let start ← regs n (← q.getObjVal? "initial")
  let stop ← addr n (← q.getObjVal? "stop_pc")
  unless start.pc.segment == 0 && start.pc.offset < program.size &&
      stop.segment ≥ 2 && stop.offset == 0 do throw "invalid entry or stop"
  let mut mem := program.mem
  for cells in data, s in [:n] do
    let base := if s == 0 then program.size else 0
    for c in cells, i in [:cells.size] do
      unless c.isNull do
        let v ← match c with
          | .arr _ => Value.relocatable <$> addr n c
          | _ => word c
        mem ← (mem.write ⟨s, base + i⟩ v).mapError reprStr
  let rows ← a.getObjValAs? (Array Json) "registers"
  unless 2 ≤ rows.size && rows.size ≤ 100001 do throw "invalid row count"
  let first :: rest := rows.toList | throw "empty response"
  unless (← regs n first) == start && accepts mem stop start (← rest.mapM (regs n)) do
    throw "rejected assigned execution"
  return rest.length

private def test (j : Json) : Except String Nat := do
  let program ← image (← j.getObjVal? "image") 0
  let q ← j.getObjVal? "request"
  unless (← header q) == 0 do throw "unknown test image"
  check program q (← j.getObjVal? "answer")

/-- Run single-image regression cases in the same interpreter as the full replay. -/
def controls (path : String) : IO Unit := do
  let lines ← IO.FS.lines path
  unless !lines.isEmpty do throw (IO.userError "empty controls")
  for line in lines do
    let j ← IO.ofExcept (Json.parse line)
    let expected ← IO.ofExcept (j.getObjValAs? Bool "accept")
    unless (test j).isOk == expected do
      throw (IO.userError s!"unexpected assigned verdict for {line}")
  IO.println s!"Lean passed {lines.size} assigned controls"

def run (inputs answers : IO.FS.Handle) : IO Unit := do
  let mut images := #[]
  let mut frames := 0
  let mut steps := 0
  repeat
    let line ← inputs.getLine
    if line.isEmpty then break
    let q ← IO.ofExcept (Json.parse line)
    let index ← IO.ofExcept (header q)
    if let .ok _ := q.getObjVal? "words" then
      images := images.push (← IO.ofExcept (image q images.size))
    else
      let some image := images[index]? | throw (IO.userError "unknown image")
      let a ← IO.ofExcept (Json.parse (← answers.getLine))
      let path ← IO.ofExcept (q.getObjValAs? String "path")
      let n ← IO.ofExcept ((check image q a).mapError fun e => s!"{path}: {e}")
      frames := frames + 1
      steps := steps + n
  unless frames > 0 && (← answers.getLine).isEmpty do
    throw (IO.userError "empty input or trailing response")
  IO.println s!"Lean accepted {frames} assigned frames, {steps} steps"

end CAssigned

def main (args : List String) : IO Unit := do
  let inputs :: answers :: rest := args | throw (IO.userError "expected requests and responses")
  match rest with
  | [] => pure ()
  | [path] => CAssigned.controls path
  | _ => throw (IO.userError "expected optional controls file")
  IO.FS.withFile inputs .read fun stream =>
    IO.FS.withFile answers .read (CAssigned.run stream)
