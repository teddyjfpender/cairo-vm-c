import CairoVM.Decode.Stwo

/-! Optional v4 check. Resolve this import from the caller's separate checkout.
The decoder and classifier distinguish the signed offsets only through equality
tests. Enumerate a representative from each partition and every 17-bit flag word.
-/

open CairoVM

def main (args : List String) : IO Unit := do
  let [path] := args | throw (IO.userError "expected output path")
  let mut rows := ByteArray.empty
  -- Biased encodings for dst = {-2,-1,0,other}, op0 = {-1,1,other},
  -- op1 = {-1,1,other}. Include the two extreme i16 values.
  for dst in [32766, 32767, 32768, 65535] do
    for op0 in [32767, 32769, 0] do
      for op1 in [32767, 32769, 32768] do
        let low := dst + 65536 * (op0 + 65536 * op1)
        for i in [:131072] do
          let word := low + 2^48 * i
          let code := match decodeInstruction word with
            | .error _ => 0
            | .ok d => if d.classify.isSome then 2 else 1
          rows := rows.push (UInt8.ofNat code)
  IO.FS.writeBinFile path rows
