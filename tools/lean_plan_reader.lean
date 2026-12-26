import lean_plan
import lean_quick

/-!
Check the private plan and hint bytes from tests/plan.c. The numbers in
the expected tuples follow src/internal.h, in order: validity, base kind,
unhinted byte and control argument. The actual byte accounts for
the hint on this instruction and any later hint across a repeated span. A counterexample rejects
the entire input. Witnesses are the exact deduplicated input/output pairs,
including the PC for every relative target.
-/

namespace CPlanReader
open CairoVM

abbrev Expected := Nat × Nat × Nat × Nat

def plain : Expected := (1,0,0,0)

private def target (pc next code : Nat) : Expected :=
  let r : Registers := ⟨⟨0,pc⟩,0,0⟩
  let dst := (CControl.relative r (Felt.ofNat next)).offset
  if dst < 2^64 then (1,code,code,dst) else plain

private def append (i : DecodedInstruction) (next : Nat) : Expected :=
  if i.res = .op1 then
    let (src, code) : CPlan.Source × Nat := match i.op1Addr with
      | .ap => (.stack .ap i.offOp1Bits,9)
      | .fp => (.stack .fp i.offOp1Bits,10)
      | _ => (.constant,11)
    if i = CPlan.copy src then (1,1,code,0) else plain
  else if i.res = .add ∧ i.op1Addr = .imm ∧ next < 2^64 then (1,1,12,0)
  else (1,1,13,0)

/-- Unknown data and supported instructions without a plan both stay on
the general path, with distinct wire validity. The sentinel for a missing
immediate is the first non-field natural. -/
def expected (word pc next : Nat) : Expected :=
  match decodeInstruction word with
  | .error _ => (0,0,0,0)
  | .ok i =>
    if i.opcodeExtension ≠ .stone ∨ (i.op1Addr = .imm ∧ next = feltModulus) then plain
    else match i.classify with
      | some .ret => if i = CControl.ret then (1,3,3,0) else plain
      | some .callRelImm => if i = CControl.callRel then target pc next 2 else plain
      | some .jumpRelImm => if i = CControl.jumpRel then target pc next 4 else plain
      | some .jnz =>
        if i = CControl.branch i.dstRegister i.offDstBits (i.apUpdate == .add1)
        then target pc next 5 else plain
      | some .addAp => if i = CControl.advance ∧ next < 2^64 then (1,6,6,next) else plain
      | some .assertEqDoubleDeref => (1,7,7,0)
      | some .assertEqImm | some .assertEq | some .add | some .mul =>
        if i.dstRegister = .ap ∧ i.off0 = 0 ∧ i.apUpdate = .add1
        then append i next else (1,8,8,0)
      | _ => plain

/-- The span count is checked against the original instruction stream
    before deduplication. Only AP[-1] may use feedback. The first hint
    has precedence, while a later hint cancels only the repeated copy. -/
def check : List Nat → Bool
  | [word, pc, next, valid, kind, op, hint, live, arg, span, blocked] =>
    let (v, k, base, targetArg) := expected word pc next
    let eligible := span ≥ 4 && (base == 10 || base == 11 ||
      (base == 9 && word / 2^32 % 65536 == 32767))
    let fast := if eligible then 15 else base
    word < feltModulus && pc < 2^64 && next ≤ feltModulus && hint ≤ 1 && blocked ≤ 1 &&
    ((k == 1 && span > 0 && hint ≤ blocked) || (k != 1 && span == 0 && blocked == 0)) &&
    (valid, kind, op, arg) == (v, k, fast, targetArg) &&
    live == (if hint = 1 then 14 else if blocked = 1 then base else fast)
  | _ => false

private def controls : Bool :=
  let copy := (CPlan.copy (.stack .ap 32767)).encode
  let older := (CPlan.copy (.stack .ap 32766)).encode
  let imm := (CPlan.copy .constant).encode
  let jump := (CControl.branch .fp 32766 true).encode
  check [copy,0,0,1,1,9,0,9,0,1,0] &&
  check [copy,0,0,1,1,15,0,15,0,4,0] &&
  check [copy,0,0,1,1,15,1,14,0,4,1] &&
  check [imm,0,1,1,1,15,0,11,0,4,1] &&
  check [jump,7,feltModulus-4,1,5,5,1,14,3,0,0] &&
  !check [copy,0,0,1,1,15,0,15,0,3,0] &&
  !check [older,0,0,1,1,15,0,15,0,4,0] &&
  !check [imm,0,1,1,1,15,0,15,0,4,1] &&
  !check [copy,0,0,1,0,0,0,0,0,1,0] &&
  !check [copy,0,0,1,1,10,0,10,0,1,0] &&
  !check [copy,0,0,1,1,9,1,9,0,1,1] &&
  !check [jump,7,feltModulus-4,1,5,5,1,14,4,0,0] &&
  !check [jump,7,feltModulus,1,5,5,1,14,3,0,0]

/-- Simple refers to the static shape of all required operands. The
adapter checks layout and derives the words from the CASM itself. The
table byte is read from the private C object. -/
def hintCheck : List Nat → Bool
  | [kind, simple, rhs, actual] =>
    let literal : Option CQuick.Words :=
      if rhs = feltModulus then none
      else some ⟨rhs % 2^64, rhs / 2^64 % 2^64, rhs / 2^128 % 2^64, rhs / 2^192⟩
    let op := match kind with
      | 1 => CQuick.Kind.lt
      | 4 => .divmod
      | _ => .other
    let tag := if simple = 0 then 0 else
      match CQuick.classify op literal with
      | .lt128 => 31
      | .div64 => 32
      | .div128 => 33
      | .plain => match kind with
        | 1 | 2 | 3 | 4 | 5 => kind
        | 12 => 2
        | _ => 0
    kind < 31 && simple ≤ 1 && rhs ≤ feltModulus && actual == tag
  | _ => false

private def hintControls : Bool :=
  hintCheck [1,1,2^128,31] && hintCheck [4,1,2^64,32] &&
  hintCheck [4,1,2^128,33] && hintCheck [12,1,feltModulus,2] &&
  !hintCheck [1,1,2^128+1,31] && !hintCheck [4,1,2^192+2^64,32] &&
  !hintCheck [4,0,2^128,33] && !hintCheck [4,1,feltModulus,32] &&
  !hintCheck [3,1,2^128,33] && !hintCheck [12,1,feltModulus,12]

def verify (label : String) (accept : List Nat → Bool) (expectedRows : Nat)
    (h : IO.FS.Handle) : IO Unit := do
  let mut count := 0
  repeat
    let line ← h.getLine
    if line.isEmpty then break
    let some fields := (line.trim.splitOn " ").mapM String.toNat?
      | throw (IO.userError s!"malformed {label} row")
    unless accept fields do
      throw (IO.userError s!"C {label} disagrees with Lean at row {count}: {fields}")
    count := count + 1
  unless count = expectedRows ∧ count > 0 do throw (IO.userError s!"incomplete {label} witness")
  IO.println s!"Accepted {count} {label} cases"

def audit (path : String) (n : Nat) (tags : String) (m : Nat) : IO Unit := do
  unless controls && hintControls do throw (IO.userError "invalid plan or hint control")
  IO.FS.withFile path .read (verify "predecode" check n)
  IO.FS.withFile tags .read (verify "hint" hintCheck m)

end CPlanReader

def main (args : List String) : IO Unit := do
  let [path,count,tags,number] := args | throw (IO.userError "expected plan and tag paths and counts")
  let some n := count.toNat? | throw (IO.userError "invalid plan count")
  let some m := number.toNat? | throw (IO.userError "invalid hint count")
  CPlanReader.audit path n tags m
