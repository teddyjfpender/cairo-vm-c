import lean_v4
import Lean.Data.Json.Parser

/-!
Strict, assigned Stone replay of a finite stream produced by tests/live_cpu.py.
Every checked register row must be explained by the recorded memory. In
particular the CPU does not trust register successors from the trace. Output
attests to the decoded run, not the origin of the assigned host cells.
-/

open CairoVM Lean

namespace CLive

private abbrev Checked := Except String

private def felt (j : Json) : Checked Value := do
  let n ← j.getNat?
  if h : n < feltModulus then return .felt ⟨n,h⟩
  throw "noncanonical felt"

private def address (j : Json) (n : Nat) : Checked Address := do
  let [s,o] := (← j.getArr?).toList | throw "bad pointer shape"
  let s ← s.getNat?
  let o ← o.getNat?
  unless s < n && o < 2^47 do throw "pointer outside profile"
  return ⟨Int.ofNat s, o⟩

private def registers (j : Json) (n : Nat) : Checked Registers := do
  let [s,p,a,f] := (← j.getArr?).toList | throw "bad register shape"
  let pc ← address (.arr #[s,p]) n
  let ap ← a.getNat?
  let fp ← f.getNat?
  unless ap < 2^47 && fp < 2^47 do throw "register outside profile"
  return ⟨pc, ap, fp⟩

private structure Image where
  mem : Store
  words : Nat

private def image (j : Json) : Checked Image := do
  let xs ← j.getArr?
  unless 1 < xs.size && xs.size ≤ 131072 do throw "program size"
  unless (← xs[xs.size-1]!.getNat?) == 0x208b7fff7fff7ffe do throw "missing RET"
  let mut mem := Store.empty
  for x in xs, i in [:xs.size] do
    mem ← (mem.write ⟨0,i⟩ (← felt x)).mapError reprStr
  return ⟨mem,xs.size⟩

private def frame (code : Image) (start stop last count data trace : Json) : Checked Nat := do
  let segments ← data.getArr?
  let n := segments.size
  unless 3 ≤ n && n ≤ 1024 do throw "segment count"
  let first ← registers start n
  let target ← address stop n
  let final ← registers last n
  let steps ← count.getNat?
  let rows ← trace.getArr?
  unless first.pc.segment == 0 && first.pc.offset + 1 < code.words &&
         target.segment ≥ 2 && target.offset == 0 && final.pc == target &&
         steps == rows.size && 0 < steps && steps ≤ 100000 do throw "invalid frame"
  let mut mem := code.mem
  let mut cells := 0
  for segment in segments, s in [:n] do
    let row ← segment.getArr?
    cells := cells + row.size
    unless cells ≤ 131072 do throw "too many cells"
    if s == 0 then
      unless row.size == 1 && row[0]!.getArr?.isOk do throw "missing builtin cost pointer"
    if s == 1 then
      unless final.ap == row.size && final.fp == 0 do throw "invalid final stack"
    let offset := if s == 0 then code.words else 0
    for x in row, i in [:row.size] do
      unless x.isNull do
        let v ← match x with
          | .arr _ => Value.relocatable <$> address x n
          | _ => felt x
        mem ← (mem.write ⟨Int.ofNat s, offset+i⟩ v).mapError reprStr
  unless (← registers rows[0]! n) == first do throw "wrong initial row"
  let mut succ := [final]
  for i in [1:steps] do
    succ := (← registers rows[steps-i]! n) :: succ
  unless CStrict.check mem target first succ do throw "rejected v4 CPU trace"
  return steps

def checkFile (stream : IO.FS.Handle) : IO Unit := do
  let mut images : Array Image := #[]
  let mut frames := 0
  let mut steps := 0
  repeat
    let line ← stream.getLine
    if line.isEmpty then break
    let row ← IO.ofExcept (Json.parse line >>= Json.getArr?)
    match row.toList with
    | [id, key, words] =>
      unless (← IO.ofExcept id.getNat?) == images.size && key.getStr?.isOk && images.size < 128 do
        throw (IO.userError "invalid program index")
      images := images.push (← IO.ofExcept (image words))
    | [id, tx, path, start, stop, last, count, cells, rows] =>
      let i ← IO.ofExcept id.getNat?
      let some code := images[i]? | throw (IO.userError "unknown image")
      let label ← IO.ofExcept path.getStr?
      let _ ← IO.ofExcept tx.getStr?
      let executed ← IO.ofExcept ((frame code start stop last count cells rows).mapError
                                   fun e => s!"{frames} {label}: {e}")
      frames := frames + 1
      steps := steps + executed
      if frames % 250 == 0 then
        IO.println s!"Checked {frames} frames and {steps} steps"
        (← IO.getStdout).flush
    | _ => throw (IO.userError "unexpected record")
  unless frames > 0 do throw (IO.userError "empty file")
  IO.println s!"Accepted {frames} frames, {images.size} images, {steps} strict v4 steps"

end CLive

-- Exercise all negative controls in one Lean process. The normal replay
-- command below always propagates a rejected frame to the caller.
private def controls : List String → IO Unit
  | [] => pure ()
  | diagnostic :: path :: rest => do
    let result ← try
        IO.FS.withFile path .read CLive.checkFile
        pure none
      catch e => pure (some e.toString)
    let some message := result | throw (IO.userError "accepted corrupted frame")
    unless message.endsWith diagnostic do throw (IO.userError message)
    IO.println s!"Rejected: {diagnostic}"
    controls rest
  | _ => throw (IO.userError "expected diagnostic and path")

def main (args : List String) : IO Unit := do
  if let "--negative-controls" :: cases := args then
    unless cases.length == 14 do throw (IO.userError "expected seven controls")
    return ← controls cases
  let [path] := args | throw (IO.userError "expected captured CPU trace")
  IO.FS.withFile path .read CLive.checkFile
