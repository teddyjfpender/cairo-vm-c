import lean_plan
import lean_operands

/-!
A decoded-state model of the direct equation helper in src/specialize.h.
Its arithmetic and inverse guards may be more restrictive than the
reference. A miss is a side exit with no assignment. A hit must match
the strict registered dispatcher. No disjointness of slots is assumed.
-/
namespace CEquations
open CairoVM CairoVM.Execution.Base CChunks
open CControl (index nextPC)

/-- The post-addition wrap check in cvm_result agrees with the limit
check performed before the addition for the specialized OP_BUMP byte. -/
theorem bump_guard {start byWord : Nat} (a : start < 2^64) (b : byWord < 2^64) :
    start ≤ (start + byWord) % 2^64 ↔ byWord ≤ (2^64-1) - start := by
  omega

theorem bump {a : Address} {v : CairoVM.Felt} (valid : a.Valid64) (word : v.val < 2^64)
    (checked : a.offset ≤ (a.offset + v.val) % 2^64) :
    (Value.relocatable a).add (.felt v) =
      .ok (.relocatable {a with offset := (a.offset + v.val) % 2^64}) := by
  have start := valid.2.2
  have fit : a.offset + v.val < 2^64 := by omega
  have large : 2^64 < feltModulus := by decide
  have old : (Fin.ofNat feltModulus a.offset).val = a.offset :=
    Nat.mod_eq_of_lt (start.trans large)
  have sum : (Fin.ofNat feltModulus a.offset + v).val = a.offset + v.val := by
    change ((Fin.ofNat feltModulus a.offset).val + v.val) % feltModulus = _
    rw [old, Nat.mod_eq_of_lt (fit.trans large)]
  have addr : a.addFelt v = .ok {a with offset := (a.offset + v.val) % 2^64} := by
    rw [Address.addFelt_ok_iff, sum, Nat.mod_eq_of_lt fit]
    exact ⟨valid,fit,rfl⟩
  exact congrArg (Except.map Value.relocatable) addr

def compute : Res → Value → Value → Option Value
  | .op1, _, y => some y
  | .add, .felt a, .felt b => some (.felt (if a = 0 then b else Felt.add a b))
  | .mul, .felt a, .felt b => some (.felt (if a = 0 then a else Felt.mul a b))
  | .add, .relocatable p, .felt b =>
    let off := (p.offset + b.val) % 2^64
    if b.val < 2^64 ∧ p.offset ≤ off then some (.relocatable {p with offset := off}) else none
  | _, _, _ => none

theorem compute_ok {i : DecodedInstruction} {x y z : Value}
    (valid : x.Valid64) (ok : compute i.res x y = some z) :
    result i x y = .ok (some z) := by
  cases op : i.res <;> rw [op] at ok
  · cases ok; simp [result,op]
  · cases x with
    | felt a =>
      cases y with
      | relocatable => contradiction
      | felt b =>
        cases ok
        by_cases zero : a = 0
        · subst a
          have sum := (COperands.zero_left b).1
          simp only [result, op, if_true, checked, sum]
          rfl
        · simp [result, op, zero, Value.add, checked, Except.mapError, Except.map]
    | relocatable a =>
      cases y with
      | relocatable => contradiction
      | felt b =>
        simp only [compute] at ok
        split at ok
        next fit =>
          cases ok
          have sum := bump (a:=a) (v:=b) valid fit.1 fit.2
          simp only [result, op, checked, sum]
          rfl
        next => contradiction
  · cases x with
    | relocatable => contradiction
    | felt a =>
      cases y with
      | relocatable => contradiction
      | felt b =>
        cases ok
        by_cases zero : a = 0
        · subst a
          have mul := (COperands.zero_left b).2
          simp only [result,op,if_true,checked,mul]
          rfl
        · simp [result, op, zero, Value.mul, checked, Except.mapError, Except.map]
  · contradiction

def inverse (op : Res) (z x : Value) : Option Value :=
  match z, x with
  | .felt d, .felt k =>
    if op = .add then
      if d.val < 2^64 ∧ k.val < 2^64 then some (.felt (COperands.displacement d.val k.val))
      else some (.felt (Felt.sub d k))
    else if op = .mul ∧ d = 0 ∧ k ≠ 0 then some z else none
  | .relocatable d, .relocatable k =>
    if op = .add ∧ d.segment = k.segment
    then some (.felt (COperands.displacement d.offset k.offset)) else none
  | _, _ => none

theorem inverse_eq (op : Res) {z x : Value} (hz : z.Valid64) (hx : x.Valid64) :
    inverse op z x = CAssignments.recover op z x := by
  cases z with
  | felt d =>
    cases x with
    | felt k => simp [inverse, CAssignments.recover, COperands.felt_difference]
    | relocatable => rfl
  | relocatable d =>
    cases x with
    | felt => rfl
    | relocatable k =>
      change d.Valid64 at hz
      change k.Valid64 at hx
      by_cases same : d.segment = k.segment
      · have sub := (COperands.address_inverse d k hz hx same).1
        simp [inverse, CAssignments.recover, same, sub, Except.toOption]
      · simp [inverse, CAssignments.recover, same, Value.sub, hz, hx, Except.toOption]

def target (r : Registers) (i : DecodedInstruction) : Address :=
  index r i.dstRegister i.offDstBits

def left (r : Registers) (i : DecodedInstruction) : Address :=
  index r i.op0Register i.offOp0Bits

def right (r : Registers) (i : DecodedInstruction) : Address :=
  if i.op1Addr = .imm then nextPC r 1
  else index r (if i.op1Addr = .fp then .fp else .ap) i.offOp1Bits

/-- Immediate words must be in the image. The caller supplies the image
length and the original stack capacity. The register tests do not require
FP ≤ AP or even that either register point to a committed stack cell. -/
def guards (cap count : Nat) (r : Registers) (i : DecodedInstruction) : Prop :=
  r.ap < 2^63 ∧ r.fp < 2^63 ∧
  (left r i).offset < cap ∧ (target r i).offset < cap ∧
  i.op1Addr ≠ .op0 ∧
  (if i.op1Addr = .imm then i.off2 = 1 else (right r i).offset < cap) ∧
  r.pc.offset + i.size ≤ count

instance (cap count : Nat) (r : Registers) (i : DecodedInstruction) :
    Decidable (guards cap count r i) := by
  unfold guards
  split <;> infer_instance

private theorem stack {cap : Nat} {r : Registers} {reg : Register} {bits : Fin 65536}
    (size : cap < 2^63) (ap : r.ap < 2^63) (fp : r.fp < 2^63)
    (bound : (index r reg bits).offset < cap) :
    offsetAddress (registerAddress r reg) bits = .ok (index r reg bits) :=
  (offsetAddress_ok_iff ..).mpr (CControl.index_offset ap (Nat.le_max_left r.fp cap)
    (max_lt fp size) (bound.trans_le (Nat.le_max_right ..)))

structure Ready (r : Registers) (i : DecodedInstruction) : Prop where
  linear : CAssignments.linear r i
  direct : i.op1Addr ≠ .op0
  hd : dstAddress r i = .ok (target r i)
  h0 : op0Address r i = .ok (left r i)
  h1 : ∀ x, op1Address r i (left r i) x = .ok (right r i)

theorem ready {cap count : Nat} {r : Registers} {i : DecodedInstruction}
    (size : cap < 2^63) (limit : count < 2^64) (valid : RegistersValid r)
    (stone : i.opcodeExtension = .stone) (op : i.opcode = .assertEq)
    (pc : i.pcUpdate = .regular) (inc : i.apUpdate = .regular ∨ i.apUpdate = .add1)
    (ok : guards cap count r i) : Ready r i := by
  obtain ⟨ap,fp,x,d,dir,y,room⟩ := ok
  have fit := room.trans_lt limit
  have step : (CAssignments.advance r i).ap < 2^64 := by
    simp only [CAssignments.advance]
    split <;> omega
  refine ⟨⟨valid, stone, op, pc, inc, fit, step⟩, dir, stack size ap fp d, stack size ap fp x, ?_⟩
  intro val
  cases mode : i.op1Addr with
  | op0 => contradiction
  | imm =>
    simp [mode] at y
    have width : r.pc.offset + 2 < 2^64 := by simpa [DecodedInstruction.size,mode] using fit
    simp only [op1Address, mode, y, if_true, right, offsetAddress_ok_iff]
    change Offset r.pc i.off2 (nextPC r 1)
    rw [y]
    have same : ((r.pc.offset : Int) + 1).toNat = r.pc.offset + 1 := by omega
    exact ⟨valid.1,by omega,by omega,by rw [same]; rfl⟩
  | fp =>
    simp [mode,right] at y
    simp [op1Address,mode,right]
    exact stack (reg:=.fp) size ap fp y
  | ap =>
    simp [mode,right] at y
    simp [op1Address,mode,right]
    exact stack (reg:=.ap) size ap fp y

inductive Slot where
  | dst | op0 | op1

def location (r : Registers) (i : DecodedInstruction) : Slot → Address
  | .dst => target r i
  | .op0 => left r i
  | .op1 => right r i

/-- Decide on at most one write. The all-known case checks the proposed
destination against the old one at commit. Neither a missing immediate nor
an absent operand pair can be filled by the fast path. -/
def choose (i : DecodedInstruction) (dst x y : Option Value) : Option (Slot × Value) :=
  match x,y with
  | some a, some b => (compute i.res a b).map fun z => (.dst,z)
  | none, some b =>
    match dst with
    | some d => (inverse i.res d b).map fun v => (.op0,v)
    | none => none
  | some a, none =>
    match dst with
    | some d =>
      if i.op1Addr = .imm then none else
      if i.res = .op1 then some (.op1,d) else
      (inverse i.res d a).map fun v => (.op1,v)
    | none => none
  | _, _ => none

theorem no_immediate {i : DecodedInstruction} {dst x y v}
    (chosen : choose i dst x y = some (.op1,v)) : i.op1Addr ≠ .imm := by
  intro immediate
  cases dst <;> cases x <;> cases y <;> simp [choose,immediate] at chosen

theorem within {cap count : Nat} {r : Registers} {i : DecodedInstruction}
    {dst x y v place} (ok : guards cap count r i)
    (chosen : choose i dst x y = some (place,v)) :
    (location r i place).segment = 1 ∧ (location r i place).offset < cap := by
  have one (reg bits) : (index r reg bits).segment = 1 := by cases reg <;> rfl
  obtain ⟨_, _, lhs, d, _, rhs, _⟩ := ok
  cases place with
  | dst => exact ⟨one _ _,d⟩
  | op0 => exact ⟨one _ _,lhs⟩
  | op1 =>
    have stack := no_immediate chosen
    rw [if_neg stack] at rhs
    exact ⟨by simp only [location,right,if_neg stack]; exact one _ _,rhs⟩

def proposal (m : Store) (r : Registers) (i : DecodedInstruction) : Option (Slot × Value) :=
  choose i (m.read (target r i)) (m.read (left r i)) (m.read (right r i))

theorem resolved {r : Registers} {i : DecodedInstruction} {m n : Store} {place v}
    (h : Ready r i) (chosen : proposal m r i = some (place,v))
    (write : m.write (location r i place) v = .ok n) :
    ∃ z x y, Execution.Deduction.resolve m r i = .ok ⟨n,⟨z,x,y⟩,some z⟩ := by
  have stone := h.linear.2.1
  have op := h.linear.2.2.1
  unfold proposal choose at chosen
  split at chosen
  next a b hx hy =>
    obtain ⟨z,computed,eq⟩ := Option.map_eq_some_iff.mp chosen
    cases eq
    exact ⟨v,a,b,CAssignments.resolve_target stone op h.hd h.h0 hx (h.h1 _) hy
      (compute_ok (Store.valid_of_read hx).2 computed) write⟩
  next b hx hy =>
    split at chosen
    next d hd =>
      obtain ⟨a,inv,eq⟩ := Option.map_eq_some_iff.mp chosen
      cases eq
      rw [inverse_eq _ (Store.valid_of_read hd).2 (Store.valid_of_read hy).2] at inv
      obtain ⟨back,forward,_⟩ := CAssignments.recover_sound inv
      exact ⟨d,v,b,CAssignments.resolve_left stone op h.hd h.h0 hx (h.h1 _) hy hd
        back forward write⟩
    next => contradiction
  next a hx hy =>
    split at chosen
    next d hd =>
      split at chosen
      · contradiction
      split at chosen
      next copy =>
        cases chosen
        exact ⟨v,a,v,CAssignments.resolve_right stone op h.hd h.h0 hx (h.h1 _) hy hd
          (.inl ⟨copy,rfl⟩) (by simp [result,copy]) write⟩
      next =>
        obtain ⟨b,inv,eq⟩ := Option.map_eq_some_iff.mp chosen
        cases eq
        rw [inverse_eq _ (Store.valid_of_read hd).2 (Store.valid_of_read hx).2] at inv
        obtain ⟨back,_,forward⟩ := CAssignments.recover_sound inv
        exact ⟨d,a,v,CAssignments.resolve_right stone op h.hd h.h0 hx (h.h1 _) hy hd
          (.inr back) forward write⟩
    next => contradiction
  next => contradiction

theorem direct_handler {r : Registers} {i : DecodedInstruction} {m : Store}
    (bs : CAssignments.Bindings) (p : ExecutionProfile)
    (fetched : fetch m r = .ok i) (cls : i.classify.isSome = true) (h : Ready r i) :
    Execution.Dispatch.registeredStep bs p ⟨r,m⟩ = Execution.Deduction.step p ⟨r,m⟩ := by
  have valid := h.linear.1
  have stone := h.linear.2.1
  have req : Execution.Dispatch.requestFor .v4 ⟨r,m⟩ p = none := by
    simp [Execution.Dispatch.requestFor, Execution.Dispatch.indirectOperand, valid,
      fetched, cls, stone, ExecutionProfile.supports, h.direct, guard, Except.toOption]
    intro a impossible
    change none = some a at impossible
    contradiction
  unfold Execution.Dispatch.registeredStep Execution.Dispatch.registeredWith
  simp only [Execution.Dispatch.candidateFor, req]
  change Execution.Dispatch.step p ⟨r,m⟩ = _
  rw [Execution.Dispatch.step_eq_handler valid fetched cls, stone]
  rfl

theorem registered {r : Registers} {i : DecodedInstruction} {m n : Store} {place v}
    (bs : CAssignments.Bindings) (p : ExecutionProfile)
    (fetched : fetch m r = .ok i) (cls : i.classify.isSome = true)
    (h : Ready r i) (chosen : proposal m r i = some (place,v))
    (write : m.write (location r i place) v = .ok n) :
    Execution.Dispatch.registeredStep bs p ⟨r,m⟩ =
      .ok ⟨CAssignments.advance r i,n⟩ := by
  obtain ⟨_,_,_,solved⟩ := resolved h chosen write
  obtain ⟨valid,_,op,pc,inc,room,step⟩ := h.linear
  rw [direct_handler bs p fetched cls h]
  exact CAssignments.linear_step valid fetched op pc inc room step solved

def fresh (m : Store) (used : Nat) : Prop :=
  ∀ k ≥ used, m.read ⟨1,k⟩ = none

def commit (locked : Bool) (m : Store) (a : Address) (v : Value) : Option Store :=
  match m.read a with
  | some old => if old = v then some m else none
  | none => if locked then none else (m.write a v).toOption

/-- Checking an assigned alias has no write effect. The new extent is
the old extent on any such hit, including read-only execution. -/
theorem committed {m n : Store} {used : Nat} {locked : Bool} {a : Address} {v : Value}
    (prev : fresh m used) (inside : a.segment = 1) (ok : commit locked m a v = some n) :
    m.write a v = .ok n ∧ fresh n (max used (a.offset+1)) ∧
    (locked = true ∨ (m.read a).isSome = true → n = m ∧ max used (a.offset+1) = used) := by
  unfold commit at ok
  split at ok
  next old read =>
    split at ok
    next eq =>
      subst old
      cases ok
      have low : a.offset < used := by
        by_contra high
        have unwritten := prev a.offset (Nat.le_of_not_lt high)
        rw [← inside] at unwritten
        exact (show (none : Option Value) ≠ some v from by simp) (unwritten.symm.trans read)
      have size := max_eq_left (show a.offset+1 ≤ used from low)
      rw [size]
      exact ⟨Store.write_same read,prev, fun _ => ⟨rfl,rfl⟩⟩
    next => contradiction
  next absent =>
    split at ok
    · contradiction
    next unlocked =>
      have written : m.write a v = .ok n := by
        cases hit : m.write a v <;> simp [hit, Except.toOption] at ok
        cases ok; rfl
      refine ⟨written, ?_, ?_⟩
      · intro k hi
        have diff : a ≠ ⟨1,k⟩ := by
          intro eq
          have off := congrArg Address.offset eq
          change a.offset = k at off
          omega
        rw [Store.read_write written, if_neg diff]
        exact prev _ (by omega)
      · simp [unlocked,absent]

def run (cap count used : Nat) (locked : Bool) (s : State) (i : DecodedInstruction) :
    Option (State × Nat) :=
  if guards cap count s.regs i then
    match proposal s.memory s.regs i with
    | none => none
    | some (place,v) =>
      let a := location s.regs i place
      match commit locked s.memory a v with
      | none => none
      | some m => some (⟨CAssignments.advance s.regs i,m⟩, max used (a.offset+1))
  else none

theorem run_sound {cap count used after : Nat} {locked : Bool} {s t : State}
    {i : DecodedInstruction} (size : cap < 2^63) (limit : count < 2^64) (fits : used ≤ cap)
    (valid : RegistersValid s.regs) (prev : fresh s.memory used)
    (fetched : fetch s.memory s.regs = .ok i) (cls : i.classify.isSome = true)
    (stone : i.opcodeExtension = .stone) (op : i.opcode = .assertEq)
    (pc : i.pcUpdate = .regular) (inc : i.apUpdate = .regular ∨ i.apUpdate = .add1)
    (success : run cap count used locked s i = some (t,after)) :
    (∀ bs p, Execution.Dispatch.registeredStep bs p s = .ok t) ∧
      used ≤ after ∧ after ≤ cap ∧ fresh t.memory after ∧
      (locked = true → t.memory = s.memory ∧ after = used) := by
  unfold run at success
  split at success
  next guardsPass =>
    have h := ready size limit valid stone op pc inc guardsPass
    split at success
    · contradiction
    next place v chosen =>
      dsimp only at success
      split at success
      · contradiction
      next m write =>
        cases success
        obtain ⟨inside,bounded⟩ := within guardsPass chosen
        obtain ⟨edge,empty,same⟩ := committed prev inside write
        exact ⟨fun bs p => registered bs p fetched cls h chosen edge,
          le_max_left ..,max_le fits bounded,empty,fun locked => same (.inl locked)⟩
  next => contradiction


/-- The checked-destination branch computes to a temporary. In
particular a conflict cannot overwrite a source alias. The reference
step on this very memory returns the corresponding assertion error. -/
theorem conflict {s : State} {i : DecodedInstruction} {x y old v : Value}
    (cap count used : Nat) (locked : Bool) (bs : CAssignments.Bindings)
    (p : ExecutionProfile) (fetched : fetch s.memory s.regs = .ok i)
    (cls : i.classify.isSome = true) (h : Ready s.regs i)
    (dst : s.memory.read (target s.regs i) = some old)
    (lhs : s.memory.read (left s.regs i) = some x)
    (rhs : s.memory.read (right s.regs i) = some y)
    (computed : compute i.res x y = some v) (different : old ≠ v) :
    run cap count used locked s i = none ∧
      Execution.Dispatch.registeredStep bs p s = .error .assertionFailed := by
  constructor
  · simp [run,proposal,choose,lhs,rhs,dst,computed,commit,location,different]
  · rw [direct_handler bs p fetched cls h]
    have inputs : readOperands s.memory s.regs i = .ok ⟨old,x,y⟩ := by
      simp [readOperands,readCell,h.hd,h.h0,h.h1,dst,lhs,rhs,bind,Except.bind,pure,Except.pure]
    have result := compute_ok (Store.valid_of_read lhs).2 computed
    have solved := Execution.Deduction.resolve_assigned h.linear.2.1 inputs result
    have denied : assertOpcode s.regs i ⟨old,x,y⟩ (some v) = .error .assertionFailed := by
      simp only [assertOpcode,h.linear.2.2.1,Option.some.injEq,if_neg (Ne.symm different)]
      rfl
    simp only [Execution.Deduction.step,if_pos h.linear.1,fetched,solved,denied,bind,Except.bind]

/-- A direct arithmetic append hit also passes the mixed append
scheduler. Preserve the same destination, new used extent and registers,
even if either source was written by the previous instruction. -/
theorem append_hit {q : CPlan.Table} {s t : State} {i : DecodedInstruction}
    {used after : Nat} {x y : Value} (limit : q.count < 2^64)
    (valid : RegistersValid s.regs) (prev : fresh s.memory used) (gap : used ≤ s.regs.ap)
    (fetched : fetch s.memory s.regs = .ok i) (cls : i.classify.isSome = true)
    (stone : i.opcodeExtension = .stone) (op : i.opcode = .assertEq)
    (pc : i.pcUpdate = .regular) (inc : i.apUpdate = .add1)
    (dst : i.dstRegister = .ap) (dz : i.off0 = 0)
    (arithmetic : i.res = .add ∨ i.res = .mul)
    (lhs : s.memory.read (left s.regs i) = some x)
    (rhs : s.memory.read (right s.regs i) = some y)
    (hit : run q.cap q.count used false s i = some (t,after)) :
    CPlan.arithmetic q s = some t ∧ after = s.regs.ap+1 := by
  have same : target s.regs i = s.regs.apAddr := by
    have off : DecodedInstruction.signedOffset i.offDstBits = 0 := dz
    have width := valid.2.1
    simp [target,index,dst,off,registerAddress,Registers.apAddr]
    omega
  unfold run at hit
  split at hit
  next pass =>
    have h := ready q.small limit valid stone op pc (.inr inc) pass
    have below : s.regs.ap < q.cap := by
      have bound := pass.2.2.2.1
      rw [same] at bound
      exact bound
    have room := pass.2.2.2.2.2.2
    cases eq : compute i.res x y with
    | none => simp [proposal,choose,lhs,rhs,eq] at hit
    | some v =>
      have computed := compute_ok (Store.valid_of_read lhs).2 eq
      simp only [proposal,choose,lhs,rhs,eq,Option.map,location] at hit
      split at hit
      · contradiction
      next m write =>
        cases hit
        have seg : (target s.regs i).segment = 1 := by rw [same]; rfl
        have assigned := (committed prev seg write).1
        constructor
        · simp only [CPlan.arithmetic, fetched,
            if_pos (show s.regs.ap < q.cap ∧ s.regs.pc.offset + i.size ≤ q.count ∧
              i.classify.isSome = true ∧ i.opcode = .assertEq ∧ i.dstRegister = .ap ∧
              i.off0 = 0 ∧ i.apUpdate = .add1 ∧ (i.res = .add ∨ i.res = .mul) from
              ⟨below,room,cls,op,dst,dz,inc,arithmetic⟩)]
          simp [CAssignments.direct,h.linear,h.hd,h.h0,h.h1,lhs,rhs,computed,assigned,Except.toOption]
        · rw [same]
          exact max_eq_right (gap.trans (Nat.le_succ _))
  next => contradiction

end CEquations
