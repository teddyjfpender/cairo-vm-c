import formal.spec.Curve
import formal.spec.Reduce
import formal.spec.Finish

/-! The definitions as a program, for comparing with an implementation.

It reads one request per line from standard input and answers each with one line,
in the same order. Tokens are separated by one space. A number is decimal, or
hexadecimal after 0x. Answers are hexadecimal, except that counts, segments and
offsets are decimal. An answer starts with

  ok        the result follows
  refused   the definition gives no result here. The reason follows.
  bad       the line is not a request, or a number is not below its limit

FIELD    add A B, sub A B, mul A B, div A B       A, B below P. div refuses `zero`.
         mont A B      A * B / 2^256 mod P, A and B below P
         reduce A B    the word that `Spec.Reduce.reduce` gives for A * B, which
                       may be P or more. A and B below 2^256.
CURVE    pedersen A B              refuses `infinity`
         ec_op PX PY QX QY M       P + M*Q as X Y. Refuses `curve` or `sameX`.
BLAKE2S  compress H0 .. H7 M0 .. M15 T LAST       32-bit words, T the byte count
                       before 2^64, LAST 0 or 1. Eight words come back.
         blake2s HEX   the bytes as hex without 0x, or - for none. The digest is
                       hex in the same form.
         blake_felts N ..  Starknet's Blake2s hash of field elements

STEPS    run KEY=VALUE ..   with the keys
  steps=N     the limit, 1 if left out
  pc=S:O      where to begin
  ap=O fp=O   offsets in segment 1
  stop=S:O    an exit before the instruction there. Leave out for none.
  strict=0    accept every instruction that decodes, not only the forms of version 4
  blake=0     switch the Blake2s extension off
  trace=1     ask for the registers before every completed step
  groups=1    the same rows, but from the engine of Class.lean, which takes the
              shortcuts of the class loop. The answer also has groups=N,.., the
              number of steps in each block, 1 for a step that no shortcut took
  seg=CAP/CELLS     one per segment, the program first and the stack second. CAP,
                    below 2^24, is how many cells fit. CELLS are separated by commas: a
                    number, S:O for a pointer, or _ for an empty cell.
  range=CAP/CELLS   the same for a segment that takes only numbers below 2^128
 The answer is
  ok done=N error=E pc=S:O ap=O fp=O [trace=PC,AP,FP;..] seg=CELLS ..
 where E is none, instruction, operand, address, missing, conflict, assertion,
 extension, limit or builtin. After an error the state is the one before the
 refused step. Hints, and builtins that compute cells, are not part of `run`:
 put the cells that a hint would write into the segments.

PROOF    proof KEY=VALUE ..   a run to the end loop, then the end step and the padding.
  The keys are those of `run`, where steps is the limit and stop the end loop, and
  layout=small   plain if left out
 The answer is
  ok used=N steps=N holes=N span=LOW:HIGH sizes=N,.. rows=AP,FP,PC;.. cells=ADDRESS,VALUE;..
 with final addresses. `used` counts the steps before the end loop: the first
 used + 1 rows are the unpadded trace. Refused with the name of an error above,
 `limit` if the padded run does not fit, `instruction` if no end loop is there or a
 step of the program was a Blake2s step.

Example
  run steps=2 pc=0:0 ap=1 fp=1 seg=9/0x480680017fff8000,7,0x208b7fff7fff7ffe seg=9/3
  ok done=1 error=address pc=0:2 ap=2 fp=1 seg=0x480680017fff8000,0x7,0x208b7fff7fff7ffe seg=0x3,0x7
-/
namespace Spec.Oracle
open Spec.Field

abbrev Parse := Except String

def hexDigit (c : Char) : Option Nat :=
  if '0' ≤ c ∧ c ≤ '9' then some (c.toNat - 48)
  else if 'a' ≤ c ∧ c ≤ 'f' then some (c.toNat - 87)
  else if 'A' ≤ c ∧ c ≤ 'F' then some (c.toNat - 55)
  else none

def natural (s : String) : Parse Nat :=
  let digits (base : Nat) (l : List Char) : Option Nat :=
    if l.isEmpty then none
    else l.foldlM (init := 0) fun n c => match hexDigit c with
      | some d => if d < base then some (n * base + d) else none
      | none => none
  let r := match s.toList with
    | '0' :: 'x' :: l => digits 16 l
    | l => digits 10 l
  match r with
  | some n => .ok n
  | none => .error s!"'{s}' is not a number"

def below (limit : Nat) (name s : String) : Parse Nat := do
  let n ← natural s
  if n < limit then .ok n else .error s!"{s} is not below {name}"

def felt (s : String) : Parse Fp := return Fin.ofNat P (← below P "P" s)
def full (s : String) : Parse Nat := below (2^256) "2^256" s
def word32 (s : String) : Parse UInt32 := return UInt32.ofNat (← below (2^32) "2^32" s)

def hex (n : Nat) : String := "0x" ++ String.mk (Nat.toDigits 16 n)
def showWords (a : Array UInt32) : String := " ".intercalate (a.toList.map fun w => hex w.toNat)

def pair (s : String) : Parse (Nat × Nat) := do
  match s.splitOn ":" with
  | [a, b] => return (← natural a, ← below (2^64) "2^64" b)
  | _ => .error s!"'{s}' is not SEGMENT:OFFSET"

def value (s : String) : Parse (Option Step.Value) := do
  if s = "_" then return none
  else if s.contains ':' then let (t, o) ← pair s; return some (.ptr t o)
  else return some (.num (← felt s))

def showValue : Option Step.Value → String
  | none => "_"
  | some (.num n) => hex n.val
  | some (.ptr t o) => s!"{t}:{o}"

def segment (range : Bool) (s : String) : Parse Step.Segment := do
  match s.splitOn "/" with
  | [cap, cells] =>
    let cap ← below (2^24) "2^24" cap
    let cells ← if cells.isEmpty then pure #[] else (cells.splitOn ",").toArray.mapM value
    let g : Step.Segment := {cells, cap, range}
    if cap < cells.size then .error s!"a segment of {cells.size} cells is over its capacity {cap}"
    else if cells.any fun v => v.any fun v => !g.accepts v then
      .error "a range check segment holds a value that is not a number below 2^128"
    else return g
  | _ => .error s!"'{s}' is not CAP/CELLS"

structure Request where
  steps : Nat := 1
  pc : Option (Nat × Nat) := none
  ap : Option Nat := none
  fp : Option Nat := none
  stop : Option (Nat × Nat) := none
  config : Step.Config := {}
  trace : Bool := false
  groups : Bool := false
  small : Bool := false
  mem : Step.Memory := #[]

def flag (s : String) : Parse Bool :=
  match s with
  | "0" => .ok false
  | "1" => .ok true
  | _ => .error s!"'{s}' is not 0 or 1"

def Request.read (r : Request) (token : String) : Parse Request := do
  match token.splitOn "=" with
  | ["steps", v] => return {r with steps := ← natural v}
  | ["pc", v] => return {r with pc := some (← pair v)}
  | ["ap", v] => return {r with ap := some (← below (2^64) "2^64" v)}
  | ["fp", v] => return {r with fp := some (← below (2^64) "2^64" v)}
  | ["stop", v] => return {r with stop := some (← pair v)}
  | ["strict", v] => return {r with config := {r.config with strict := ← flag v}}
  | ["blake", v] => return {r with config := {r.config with blake := ← flag v}}
  | ["trace", v] => return {r with trace := ← flag v}
  | ["groups", v] => return {r with groups := ← flag v}
  | ["layout", v] => match v with
    | "plain" => return {r with small := false}
    | "small" => return {r with small := true}
    | _ => .error s!"'{v}' is not plain or small"
  | ["seg", v] => return {r with mem := r.mem.push (← segment false v)}
  | ["range", v] => return {r with mem := r.mem.push (← segment true v)}
  | _ => .error s!"run does not know '{token}'"

def showError : Option Step.Refusal → String
  | none => "none"
  | some e => ((toString (repr e)).splitOn ".").getLastD ""

def report (o : Block.Outcome Step.State Step.Refusal) (trace : String) : String :=
  let s := o.state
  s!"done={o.done} error={showError o.error} pc={s.pcSegment}:{s.pc} ap={s.ap} fp={s.fp}{trace}" ++
    String.join (s.mem.toList.map fun g => " seg=" ++ ",".intercalate (g.cells.toList.map showValue))

def Request.start (r : Request) : Parse Step.State := do
  match r.pc, r.ap, r.fp with
  | some pc, some ap, some fp =>
    if r.mem.size < 2 then .error "run needs a program and a stack segment"
    else return ⟨pc.1, pc.2, ap, fp, r.mem⟩
  | _, _, _ => .error "run needs pc, ap and fp"

def showRows (rows : Array Class.Row) : String :=
  " trace=" ++ ";".intercalate (rows.toList.map fun r => s!"{r.2.1},{r.2.2.1},{r.2.2.2}")

def run (tokens : List String) : Parse String := do
  let r ← tokens.foldlM Request.read {}
  let s ← r.start
  let m := Step.machine r.config r.stop
  if r.groups then
    let o := Class.grouped r.config r.stop r.steps s
    let sizes := " groups=" ++ ",".intercalate (o.state.2.toList.map toString)
    return report (o.view (·.1.state)) (showRows (Trace.filled o.state.1.buffer o.state.1.count) ++ sizes)
  else if r.trace then
    let o := (m.traced Class.row).loop r.steps 0 (s, #[])
    return report (o.view Prod.fst) (showRows o.state.2)
  else return report (m.loop r.steps 0 s) ""

def proof (tokens : List String) : Parse String := do
  let r ← tokens.foldlM Request.read {}
  let s ← r.start
  let some stop := r.stop | .error "proof needs stop, the place of the end loop"
  match Finish.proof r.config r.small stop r.steps s with
  | .error e => return s!"refused {showError (some e)}"
  | .ok q =>
    let numbers (l : List Nat) := ",".intercalate (l.map toString)
    let rows := q.rows.toList.map fun x => let (ap, fp, pc) := Finish.finalRow q.sizes x; numbers [ap, fp, pc]
    let cells := (Finish.finalMemory q.sizes q.state.mem).map fun (a, v) => s!"{a},{hex v}"
    return s!"ok used={q.used} steps={q.steps} holes={q.holes} span={q.span.1}:{q.span.2} sizes={numbers q.sizes}" ++
      " rows=" ++ ";".intercalate rows ++ " cells=" ++ ";".intercalate cells

def bytes (s : String) : Parse (Array UInt8) :=
  let rec go : List Char → Array UInt8 → Option (Array UInt8)
    | [], a => some a
    | c :: d :: l, a => do go l (a.push (UInt8.ofNat ((← hexDigit c) * 16 + (← hexDigit d))))
    | _, _ => none
  if s = "-" then .ok #[] else match go s.toList #[] with
    | some a => .ok a
    | none => .error s!"'{s}' is not a row of bytes in hex"

def digestHex (a : Array UInt32) : String :=
  let two (n : Nat) : String := String.mk [Nat.digitChar (n / 16), Nat.digitChar (n % 16)]
  String.join (a.toList.map fun w => String.join ((List.range 4).map fun i => two (w.toNat / 2^(8*i) % 256)))

def answer (line : String) : Parse String := do
  match line.splitOn " " with
  | ["add", a, b] => return s!"ok {hex ((← felt a) + (← felt b)).val}"
  | ["sub", a, b] => return s!"ok {hex ((← felt a) - (← felt b)).val}"
  | ["mul", a, b] => return s!"ok {hex ((← felt a) * (← felt b)).val}"
  | ["div", a, b] => match divide (← felt a) (← felt b) with
    | some q => return s!"ok {hex q.val}"
    | none => return "refused zero"
  | ["mont", a, b] =>
    return s!"ok {hex ((← felt a) * (← felt b) * inverse (Fin.ofNat P (2^256))).val}"
  | ["reduce", a, b] => return s!"ok {hex (Reduce.reduce ((← full a) * (← full b)))}"
  | ["pedersen", a, b] => match Curve.pedersen (← felt a) (← felt b) with
    | some h => return s!"ok {hex h.val}"
    | none => return "refused infinity"
  | ["ec_op", px, py, qx, qy, m] =>
    match Curve.ecOp (← felt px, ← felt py) (← felt qx, ← felt qy) (← felt m) with
    | .ok (x, y) => return s!"ok {hex x.val} {hex y.val}"
    | .error .curve => return "refused curve"
    | .error .sameX => return "refused sameX"
  | "compress" :: rest =>
    if rest.length ≠ 26 then .error "compress needs 8 state words, 16 message words, T and LAST"
    let words ← (rest.take 24).toArray.mapM word32
    let t ← below (2^64) "2^64" (rest.getD 24 "")
    let last ← flag (rest.getD 25 "")
    return s!"ok {showWords (Blake.compress (words.extract 0 8) (words.extract 8 24) t last)}"
  | ["blake2s", b] => return s!"ok {digestHex (Blake.digest (← bytes b))}"
  | "blake_felts" :: rest => return s!"ok {hex (Fin.ofNat P (Blake.hashNumbers (← rest.mapM fun s => return (← felt s).val))).val}"
  | "run" :: rest => return s!"ok {← run rest}"
  | "proof" :: rest => proof rest
  | name :: _ => .error s!"'{name}' with these arguments is not a request. Oracle.lean lists them."
  | [] => .error "empty line"

partial def serve (input output : IO.FS.Stream) : IO Unit := do
  let line ← input.getLine
  if line.isEmpty then return
  let line := (line.dropRightWhile (· = '\n')).dropRightWhile (· = '\r')
  output.putStrLn (match answer line with | .ok s => s | .error e => s!"bad {e}")
  output.flush
  serve input output

end Spec.Oracle

def main : IO Unit := do Spec.Oracle.serve (← IO.getStdin) (← IO.getStdout)
