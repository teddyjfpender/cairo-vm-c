import formal.spec.Field
import formal.spec.Blake
import formal.spec.Block

/-! One step of the Cairo machine, by definition.

Sources: the Cairo paper, section 4 (the word layout, the flags, the state
transition); the documentation of cairo-vm 4.0.0 for what the paper leaves to
the VM: pointers next to numbers, filling in the one unknown operand of an
instruction, the instruction forms that version 4 still accepts, the opcode
extension in bits 63 and up, and the Blake2s instruction.

A refused step changes nothing. The kinds of refusal carry the names of
`CvmError` in include/cvm.h. Memory is write-once: a cell gets one value and
any other value later is a conflict.

Left out: builtins that compute a cell when it is read (Pedersen, EC_OP and so
on are defined on their own in Curve.lean), the QM31 extension, and temporary
segments. A step that needs QM31 is refused with `extension`. -/
namespace Spec.Step
open Spec.Field

inductive Refusal where
  | instruction  -- the word is not an instruction, or not one that is accepted
  | operand      -- a number where a pointer is needed, or the reverse
  | address      -- an offset outside [0, 2^64), or a segment that does not exist
  | missing      -- a cell that is needed is empty and nothing determines it
  | conflict     -- another value in a cell that already has one
  | assertion    -- both sides are known and differ
  | extension    -- an opcode extension that is not switched on
  | limit        -- a segment is full. The size is chosen by the caller, not by Cairo
  | builtin      -- a value that the segment's builtin does not accept
deriving DecidableEq, Repr

inductive Value where
  | num (n : Fp)
  | ptr (segment offset : Nat)
deriving DecidableEq, Repr

/-! ### Memory -/

structure Segment where
  cells : Array (Option Value)
  cap : Nat
  range : Bool := false      -- a range check segment: numbers below 2^128 only
deriving DecidableEq, Repr

abbrev Memory := Array Segment

def Segment.read (g : Segment) (i : Nat) : Option Value := g.cells.getD i none

def valueAt (m : Memory) (segment i : Nat) : Option Value :=
  match m[segment]? with
  | some g => g.read i
  | none => none

def Segment.accepts (g : Segment) (v : Value) : Bool :=
  !g.range || match v with
    | .num n => n.val < 2^128
    | .ptr .. => false

/-- The size of a segment is one more than its highest cell in use. Cells that
are jumped over stay empty. -/
def Segment.write (g : Segment) (i : Nat) (v : Value) : Except Refusal Segment :=
  match g.read i with
  | some old => if old = v then .ok g else .error .conflict
  | none =>
    if g.cap ≤ i then .error .limit
    else if !g.accepts v then .error .builtin
    else if i < g.cells.size then .ok {g with cells := g.cells.setIfInBounds i (some v)}
    else .ok {g with cells := (g.cells ++ Array.replicate (i - g.cells.size) none).push (some v)}

def write (m : Memory) (segment i : Nat) (v : Value) : Except Refusal Memory :=
  match m[segment]? with
  | none => .error .address
  | some g => match g.write i v with
    | .ok g => .ok (m.setIfInBounds segment g)
    | .error e => .error e

/-! ### Instructions -/

inductive Register where | ap | fp deriving DecidableEq, Repr
inductive Source where | op0 | imm | fp | ap deriving DecidableEq, Repr
inductive Result where | op1 | add | mul deriving DecidableEq, Repr
inductive Jump where | next | abs | rel | jnz deriving DecidableEq, Repr
inductive Bump where | none | add | one deriving DecidableEq, Repr
inductive Opcode where | nop | call | ret | assertEq deriving DecidableEq, Repr
inductive Extension where | none | blake | blakeLast | qm31 deriving DecidableEq, Repr

structure Instruction where
  (dst op0 op1 : Int)
  (dstReg op0Reg : Register)
  source : Source
  result : Result
  jump : Jump
  bump : Bump
  opcode : Opcode
  extension : Extension
deriving DecidableEq, Repr

/-- Bits 0 to 47 hold three offsets, each plus 2^15. Then come 15 flags, in the
order of the paper: dst_reg, op0_reg, op1_imm, op1_fp, op1_ap, res_add, res_mul,
pc_jump_abs, pc_jump_rel, pc_jnz, ap_add, ap_add1, call, ret, assert_eq. At most
one flag of a group may be set. The extension starts at bit 63. -/
def decode (w : Nat) : Option Instruction := do
  let offset at_ : Int := (w / 2^at_ % 2^16 : Nat) - 2^15
  let flag i := w / 2^(48+i) % 2 = 1
  let source ← match w / 2^50 % 8 with
    | 0 => some .op0 | 1 => some .imm | 2 => some .fp | 4 => some .ap | _ => none
  let result ← match w / 2^53 % 4 with
    | 0 => some .op1 | 1 => some .add | 2 => some .mul | _ => none
  let jump ← match w / 2^55 % 8 with
    | 0 => some .next | 1 => some .abs | 2 => some .rel | 4 => some .jnz | _ => none
  let bump ← match w / 2^58 % 4 with
    | 0 => some .none | 1 => some .add | 2 => some .one | _ => none
  let opcode ← match w / 2^60 % 8 with
    | 0 => some .nop | 1 => some .call | 2 => some .ret | 4 => some .assertEq | _ => none
  let extension ← match w / 2^63 with
    | 0 => some .none | 1 => some .blake | 2 => some .blakeLast | 3 => some .qm31 | _ => none
  let i : Instruction := {
    dst := offset 0, op0 := offset 16, op1 := offset 32
    dstReg := if flag 0 then .fp else .ap
    op0Reg := if flag 1 then .fp else .ap
    source, result, jump, bump, opcode, extension }
  -- A conditional jump has no result, so it cannot ask for a sum or a product.
  guard (i.jump = .jnz → i.result = .op1)
  -- A call stores fp in [ap] and the return address in [ap + 1].
  guard (i.opcode = .call → i.dst = 0 ∧ i.op0 = 1 ∧ i.dstReg = .ap ∧ i.op0Reg = .ap ∧ i.bump = .none)
  -- A return jumps to [fp - 1] and restores fp from [fp - 2].
  guard (i.opcode = .ret → i.dst = -2 ∧ i.op1 = -1 ∧ i.dstReg = .fp ∧ i.source = .fp ∧
    i.result = .op1 ∧ i.jump = .abs)
  guard (i.extension = .blake ∨ i.extension = .blakeLast →
    i.opcode = .nop ∧ (i.source = .fp ∨ i.source = .ap) ∧ i.result = .op1 ∧ i.jump = .next ∧ i.bump ≠ .add)
  guard (i.extension = .qm31 →
    i.opcode = .assertEq ∧ i.source ≠ .op0 ∧ i.result ≠ .op1 ∧ i.jump = .next ∧ i.bump ≠ .add)
  return i

/-- The forms that version 4 executes. An operand that a form does not use has
to be written as [fp - 1]. -/
def supported (i : Instruction) : Bool :=
  let noOp0 := i.op0Reg = .fp ∧ i.op0 = -1
  let noDst := i.dstReg = .fp ∧ i.dst = -1
  let register := i.source = .fp ∨ i.source = .ap
  let plain := i.bump = .none ∨ i.bump = .one
  let form : Bool := match i.opcode, i.jump, i.result with
    | .ret, _, _ => noOp0 ∧ i.bump = .none                                             -- ret
    | .nop, .next, .op1 => i.bump = .add ∧ i.source ≠ .op0 ∧ noOp0 ∧ noDst              -- ap += x
    | .nop, .rel, .op1 => plain ∧ i.source ≠ .op0 ∧ noOp0 ∧ noDst                       -- jmp rel x
    | .nop, .abs, .op1 => plain ∧ noDst ∧ (i.source = .op0 ∨ register ∧ noOp0)          -- jmp abs x
    | .nop, .jnz, .op1 => plain ∧ i.source = .imm ∧ noOp0                       -- jmp rel imm if x != 0
    | .call, .rel, .op1 => i.source = .imm                                             -- call rel imm
    | .call, .abs, .op1 => register                                                    -- call abs x
    | .assertEq, .next, .op1 => plain ∧ (i.source = .op0 ∨ noOp0)        -- x = [[y]], x = z, x = imm
    | .assertEq, .next, _ => plain ∧ i.source ≠ .op0                             -- x = y + z, x = y * z
    | _, _, _ => false
  (i.source ≠ .imm || i.op1 = 1) && (i.extension ≠ .none || form)

def Instruction.size (i : Instruction) : Nat := if i.source = .imm then 2 else 1

/-! ### Arithmetic on numbers and pointers -/

/-- A register plus an offset. Nothing wraps. -/
def offset (at_ : Nat) (by_ : Int) : Except Refusal Nat :=
  if 0 ≤ at_ + by_ ∧ at_ + by_ < 2^64 then .ok (at_ + by_).toNat else .error .address

/-- A pointer plus or minus a number is reckoned in the field, so P - 1 moves
back by one. The new offset has to fit in 64 bits. -/
def move (at_ : Nat) (by_ : Fp) : Except Refusal Nat :=
  let r := (Fin.ofNat P at_ + by_).val
  if r < 2^64 then .ok r else .error .address

def plus : Value → Value → Except Refusal Value
  | .num a, .num b => .ok (.num (a + b))
  | .ptr s o, .num b => (move o b).map (.ptr s)
  | .num a, .ptr s o => (move o a).map (.ptr s)
  | .ptr .., .ptr .. => .error .operand

def minus : Value → Value → Except Refusal Value
  | .num a, .num b => .ok (.num (a - b))
  | .ptr s o, .num b => (move o (-b)).map (.ptr s)
  | .ptr s o, .ptr t u => if s = t then .ok (.num (Fin.ofNat P o - Fin.ofNat P u)) else .error .operand
  | .num _, .ptr .. => .error .operand

def product : Value → Value → Except Refusal Value
  | .num a, .num b => .ok (.num (a * b))
  | _, _ => .error .operand

/-- The factor that is not known. Dividing by zero determines nothing. -/
def quotient : Value → Value → Except Refusal Value
  | .num a, .num b => match divide a b with
    | some q => .ok (.num q)
    | none => .error .missing
  | _, _ => .error .missing

/-! ### The step -/

structure Config where
  strict : Bool := true   -- accept only the forms of version 4
  blake : Bool := true    -- the Blake2s extension is on
deriving Repr

/-- ap and fp are offsets in segment 1. -/
structure State where
  (pcSegment pc ap fp : Nat)
  mem : Memory
deriving DecidableEq, Repr

def State.base (s : State) : Register → Nat
  | .ap => s.ap
  | .fp => s.fp

def fetch (c : Config) (s : State) : Except Refusal Instruction :=
  match valueAt s.mem s.pcSegment s.pc with
  | none => .error .missing
  | some (.ptr ..) => .error .operand
  | some (.num w) => match decode w.val with
    | none => .error .instruction
    | some i => if c.strict && !supported i then .error .instruction else .ok i

/-- Where the three operands are. op1 may be behind the pointer in op0. -/
structure Places where
  (dst op0 op1Segment op1 : Nat)

def places (s : State) (i : Instruction) : Except Refusal Places := do
  let dst ← offset (s.base i.dstReg) i.dst
  let op0 ← offset (s.base i.op0Reg) i.op0
  match i.source with
  | .op0 => match valueAt s.mem 1 op0 with
    | none => .error .missing
    | some (.num _) => .error .operand
    | some (.ptr t o) => return ⟨dst, op0, t, ← offset o i.op1⟩
  | .imm =>
    if i.op1 ≠ 1 then .error .operand
    else return ⟨dst, op0, s.pcSegment, ← offset s.pc i.op1⟩
  | .fp => return ⟨dst, op0, 1, ← offset s.fp i.op1⟩
  | .ap => return ⟨dst, op0, 1, ← offset s.ap i.op1⟩

structure Operands where
  (dst op0 op1 : Value)
  res : Option Value       -- a conditional jump has none

def back (s : State) (i : Instruction) : Except Refusal Value :=
  (offset s.pc i.size).map (.ptr s.pcSegment)

/-- op0 when its cell is empty: the return address of a call, or what the
equation of an assertion leaves for it. -/
def deduceOp0 (s : State) (i : Instruction) (dst op1 : Option Value) : Except Refusal Value :=
  match i.opcode, i.jump, i.result, dst, op1 with
  | .call, _, _, _, _ => back s i
  | .assertEq, .jnz, _, _, _ => .error .missing
  | .assertEq, _, .add, some d, some b => minus d b
  | .assertEq, _, .mul, some d, some b => quotient d b
  | _, _, _, _, _ => .error .missing

def deduceOp1 (i : Instruction) (dst : Option Value) (op0 : Value) : Except Refusal Value :=
  match i.opcode, i.jump, i.result, dst with
  | .assertEq, .jnz, _, _ => .error .missing
  | .assertEq, _, .op1, some d => .ok d
  | .assertEq, _, .add, some d => match minus d op0 with
    | .ok v => .ok v
    | .error _ => .error .missing
  | .assertEq, _, .mul, some d => quotient d op0
  | _, _, _, _ => .error .missing

def compute (i : Instruction) (op0 op1 : Value) : Except Refusal (Option Value) :=
  match i.jump, i.result with
  | .jnz, _ => .ok none
  | _, .op1 => .ok (some op1)
  | _, .add => (plus op0 op1).map some
  | _, .mul => (product op0 op1).map some

def deduceDst (s : State) (i : Instruction) (res : Option Value) : Except Refusal Value :=
  match i.opcode, res with
  | .call, _ => .ok (.ptr 1 s.fp)
  | .assertEq, some r => .ok r
  | _, _ => .error .missing

def known (v : Option Value) (otherwise : Except Refusal Value) : Except Refusal Value :=
  match v with
  | some v => .ok v
  | none => otherwise

def operands (s : State) (i : Instruction) (p : Places) : Except Refusal Operands := do
  let dst := valueAt s.mem 1 p.dst
  let op1 := valueAt s.mem p.op1Segment p.op1
  let a ← known (valueAt s.mem 1 p.op0) (deduceOp0 s i dst op1)
  let b ← known op1 (deduceOp1 i dst a)
  let res ← compute i a b
  let d ← known dst (deduceDst s i res)
  return ⟨d, a, b, res⟩

/-- Writing a value that is already there changes nothing, so all three
operands can be written, one after another. -/
def store (m : Memory) (p : Places) (o : Operands) : Except Refusal Memory := do
  let m ← write m 1 p.op0 o.op0
  let m ← write m p.op1Segment p.op1 o.op1
  write m 1 p.dst o.dst

def assertions (s : State) (i : Instruction) (o : Operands) : Except Refusal Unit := do
  match i.opcode with
  | .assertEq => if o.res = some o.dst then .ok () else .error .assertion
  | .call =>
    let ret ← back s i
    if o.op0 = ret ∧ o.dst = .ptr 1 s.fp then .ok () else .error .assertion
  | _ => .ok ()

def nextFp (s : State) (i : Instruction) (o : Operands) : Except Refusal Nat :=
  match i.opcode, o.dst with
  | .call, _ => offset s.ap 2
  | .ret, .ptr _ o => .ok o
  | .ret, .num n => if n.val < 2^64 then .ok n.val else .error .address
  | _, _ => .ok s.fp

def nextAp (s : State) (i : Instruction) (o : Operands) : Except Refusal Nat :=
  match i.opcode, i.bump, o.res with
  | .call, _, _ => offset s.ap 2
  | _, .none, _ => .ok s.ap
  | _, .one, _ => offset s.ap 1
  | _, .add, some (.num n) => move s.ap n
  | _, .add, _ => .error .operand

def nextPc (s : State) (i : Instruction) (o : Operands) : Except Refusal (Nat × Nat) :=
  let relative (v : Option Value) : Except Refusal (Nat × Nat) := match v with
    | some (.num n) => (move s.pc n).map (s.pcSegment, ·)
    | _ => .error .operand
  let straight := (offset s.pc i.size).map (s.pcSegment, ·)
  match i.jump with
  | .next => straight
  | .abs => match o.res with
    | some (.ptr t o) => .ok (t, o)
    | _ => .error .operand
  | .rel => relative o.res
  | .jnz => if o.dst = .num 0 then straight else relative (some o.op1)

def finish (s : State) (i : Instruction) (o : Operands) (m : Memory) : Except Refusal State := do
  let fp ← nextFp s i o
  let ap ← nextAp s i o
  let (t, pc) ← nextPc s i o
  return ⟨t, pc, ap, fp, m⟩

/-! ### The Blake2s instruction

op0 points to the 8 words of the state, op1 to the 16 words of the message, dst
is the byte count, and [ap] points to the 8 cells of the output. -/

def word : Option Value → Except Refusal UInt32
  | none => .error .missing
  | some (.num n) => if n.val < 2^32 then .ok (UInt32.ofNat n.val) else .error .operand
  | some (.ptr ..) => .error .operand

def words (m : Memory) (v : Value) (count : Nat) : Except Refusal (Array UInt32) :=
  match v with
  | .num _ => .error .operand
  | .ptr t o => (Array.range count).mapM fun (k : Nat) => do word (valueAt m t (← offset o (k : Int)))

def blake (s : State) (o : Operands) (last : Bool) : Except Refusal Memory := do
  let count ← word (some o.dst)
  let h ← words s.mem o.op0 8
  let m ← words s.mem o.op1 16
  match valueAt s.mem 1 s.ap with
  | none => .error .missing
  | some (.num _) => .error .operand
  | some (.ptr t out) =>
    let _ ← offset out 7
    let h := Blake.compress h m count.toNat last
    (List.range 8).foldlM (init := s.mem) fun mem k => write mem t (out + k) (.num (Fin.ofNat P (h.getD k 0).toNat))

/-- ONE STEP. -/
def step (c : Config) (s : State) : Except Refusal State := do
  let i ← fetch c s
  if i.extension = .qm31 ∨ (i.extension ≠ .none ∧ !c.blake) then .error .extension
  let p ← places s i
  let o ← operands s i p
  let m ← if i.extension = .none then store s.mem p o else blake s o (i.extension = .blakeLast)
  assertions s i o
  finish s i o m

/-! ### The machine of a run -/

/-- Stop at `stop` if there is one. `hints` runs before each instruction and may
be any function of the state. -/
def machine (c : Config) (stop : Option (Nat × Nat))
    (hints : State → Except (Refusal × State) State := .ok) : Block.Machine State Refusal where
  exit s := some (s.pcSegment, s.pc) = stop
  before := hints
  exec s := match step c s with
    | .ok t => .ok t
    | .error e => .error (e, s)

/-- A refused instruction leaves the state as its hints left it. -/
theorem refused (c : Config) (stop : Option (Nat × Nat)) (hints : State → Except (Refusal × State) State)
    (s t : State) (e : Refusal) (h : (machine c stop hints).exec s = .error (e, t)) : t = s ∧ step c s = .error e := by
  simp only [machine] at h
  split at h
  · simp at h
  · next eq => simp only [Except.error.injEq, Prod.mk.injEq] at h; exact ⟨h.2.symm, h.1 ▸ eq⟩

end Spec.Step

#print axioms Spec.Step.refused
