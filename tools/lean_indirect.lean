import lean_plan
import lean_operands

/-!
Indirect stores in src/cpu.c. op0 is a fixed execution-stack slot,
even when an AP increment changes its signed displacement. The written
suffix begins at the exact used extent of a different segment. Only
ordinary memory and the standard range-check builtin qualify.
-/
namespace CIndirect
open CairoVM CairoVM.Execution.Base CChunks
open CControl (index)

structure Entry where
  dst : Register
  dstBits : Fin 65536
  base : Register
  baseBits : Fin 65536
  displacement : Fin 65536
  inc : Bool

def Entry.insn (d : Entry) : DecodedInstruction :=
  ⟨d.dstBits, d.baseBits, d.displacement, d.dst, d.base, .op0, .default, .regular,
    if d.inc then .add1 else .default, .assertEq, .stone⟩

theorem valid (d : Entry) : d.insn.Valid := by
  have off : (Decode.fieldsOf d.insn).offsetsOK := by
    constructor
    · intro h; change (4 : Nat) = 1 at h; contradiction
    · intro h; change (4 : Nat) = 2 at h; contradiction
  refine ⟨Or.inl rfl, Or.inl rfl, ⟨?_, fun _ => rfl⟩, Or.inr (Or.inr (Or.inr rfl)),
    ?_, ?_, ?_, ⟨?_, ?_⟩, off⟩
  · change (0 : Nat) < 3; decide
  · change (0 : Nat) < 4; decide
  · rintro (h | h) <;> change (0 : Nat) = _ at h <;> contradiction
  · intro h; change (0 : Nat) = 3 at h; contradiction
  · cases d with
    | mk _ _ _ _ _ inc =>
      cases inc
      · change (0 : Nat) < 3; decide
      · change (2 : Nat) < 3; decide
  · intro h; change (4 : Nat) = 1 at h; contradiction

private theorem classify_indirect {i : DecodedInstruction}
    (ind : i.op1Addr = .op0) (op : i.opcode = .assertEq) (pc : i.pcUpdate = .regular)
    (res : i.res = .op1) (stone : i.opcodeExtension = .stone)
    (ap : i.apUpdate = .regular ∨ i.apUpdate = .add1) :
    i.classify = some .assertEqDoubleDeref := by
  rcases ap with stay | inc
  · simp [DecodedInstruction.classify, ind, op, pc, res, stone, stay, guard]
  · simp [DecodedInstruction.classify, ind, op, pc, res, stone, inc, guard]

theorem inc_cases (d : Entry) : d.insn.apUpdate = .regular ∨ d.insn.apUpdate = .add1 := by
  cases d with
  | mk _ _ _ _ _ inc =>
    cases inc
    · exact .inl rfl
    · exact .inr rfl

theorem classified (d : Entry) : d.insn.classify = some .assertEqDoubleDeref :=
  classify_indirect rfl rfl rfl rfl rfl (inc_cases d)

theorem fetch_row {s : State} {d : Entry} (image : CPlan.image s d.insn = true) :
    fetch s.memory s.regs = .ok d.insn := by
  obtain ⟨w, read, code⟩ := CPlan.encoded image
  have dec := (decodeInstruction_ok_iff ..).mpr ⟨valid d,code⟩
  simp [fetch, readCell, read, dec, bind, Except.bind, Except.mapError]

def successor (r : Registers) (d : Entry) : Registers :=
  ⟨CControl.nextPC r 1, r.ap + (if d.inc then 1 else 0), r.fp⟩

private theorem advance_eq (r : Registers) (d : Entry) :
    CAssignments.advance r d.insn = successor r d := by
  cases d with
  | mk _ _ _ _ _ inc => cases inc <;> rfl

/-- Local conditions checked by the backwards pass in src/plan.c. -/
structure Follows (d e : Entry) : Prop where
  base : d.base = e.base
  slot : d.insn.off1 = e.insn.off1 + if !(d.base == .fp) && d.inc then 1 else 0
  step : d.insn.off2 + 1 = e.insn.off2

/-- Unsigned 16-bit slices from tests/live_plans.py. Add in an
unbounded temporary before comparing, as in the C integer promotions. -/
def adjacent (d e : Entry) : Bool :=
  d.base == e.base &&
  d.baseBits.val == e.baseBits.val + (if !(d.base == .fp) && d.inc then 1 else 0) &&
  d.displacement.val+1 == e.displacement.val

theorem adjacent_iff (d e : Entry) : adjacent d e = true ↔ Follows d e := by
  simp only [adjacent, Bool.and_eq_true, beq_iff_eq]
  constructor
  · rintro ⟨⟨eq,slot⟩,step⟩
    refine ⟨eq,?_,?_⟩
    · simp only [DecodedInstruction.off1, Entry.insn, DecodedInstruction.signedOffset]
      cases flag : d.base <;> cases inc : d.inc <;> simp [flag,inc] at slot ⊢ <;> omega
    · simp only [DecodedInstruction.off2, Entry.insn, DecodedInstruction.signedOffset]
      omega
  · rintro ⟨eq,slot,step⟩
    refine ⟨⟨eq,?_⟩,?_⟩
    · simp only [DecodedInstruction.off1, Entry.insn, DecodedInstruction.signedOffset] at slot
      cases flag : d.base <;> cases inc : d.inc <;> simp [flag,inc] at slot ⊢ <;> omega
    · simp only [DecodedInstruction.off2, Entry.insn, DecodedInstruction.signedOffset] at step
      omega

def Planned : List Entry → Prop
  | [] | [_] => True
  | d :: e :: ds => Follows d e ∧ Planned (e :: ds)

theorem last_offset {d : Entry} {ds : List Entry} (plan : Planned (d :: ds)) :
    d.insn.off2 + (ds.length : Int) < 32768 := by
  induction ds generalizing d with
  | nil =>
    have bound : d.insn.off2 < 32768 := (DecodedInstruction.signedOffset_bounds d.displacement).2
    simpa using bound
  | cons e es ih =>
    obtain ⟨link, tail⟩ := plan
    have upper := ih tail
    rw [← link.step] at upper
    simp only [List.length_cons]
    omega

theorem ap_width {d : Entry} {ds : List Entry} {ap : Nat}
    (plan : Planned (d :: ds)) (low : ap < 2^63) :
    (d :: ds).length ≤ 65536 ∧ ap + (d :: ds).length + 32767 < 2^64 := by
  have start : -32768 ≤ d.insn.off2 := (DecodedInstruction.signedOffset_bounds d.displacement).1
  exact COperands.span_bounds low start (last_offset plan)
    (by simp only [List.length_cons]; omega)

private theorem base_ok {r : Registers} (good : RegistersValid r) (reg : Register) :
    (registerAddress r reg).Valid64 := by
  cases reg
  · exact ⟨by change -(2^63 : Int) ≤ 1; decide, by change (1 : Int) < 2^63; decide,
      good.2.1⟩
  · exact ⟨by change -(2^63 : Int) ≤ 1; decide, by change (1 : Int) < 2^63; decide,
      good.2.2⟩

/-- AP may have moved into the high half *inside* a group. The entry
span bound, rather than a repeated low-half assumption, excludes wrap. -/
theorem stack_offset {r : Registers} {reg : Register} {bits : Fin 65536}
    (good : RegistersValid r) (ap : r.ap + 32767 < 2^64) (fp : r.fp < 2^63)
    (checked : (index r reg bits).offset < 2^63) :
    Offset (registerAddress r reg) (DecodedInstruction.signedOffset bits) (index r reg bits) := by
  have hi : (registerAddress r reg).offset + 32767 < 2^64 := by
    cases reg
    · exact ap
    · change r.fp + 32767 < 2^64; omega
  obtain ⟨neg,pos⟩ := DecodedInstruction.signedOffset_bounds bits
  dsimp only [index] at checked ⊢
  have lo : 0 ≤ ((registerAddress r reg).offset : Int) + DecodedInstruction.signedOffset bits := by
    omega
  refine ⟨base_ok good _, lo, by omega, ?_⟩
  rw [Int.emod_eq_of_lt lo (by omega)]

theorem next_slot {d e : Entry} {slot : Address} {r : Registers}
    (link : Follows d e) (good : RegistersValid (successor r d))
    (here : Offset (registerAddress r d.base) d.insn.off1 slot) :
    Offset (registerAddress (successor r d) e.base) e.insn.off1 slot := by
  have equal : ((registerAddress r d.base).offset : Int) + d.insn.off1 =
      ((registerAddress (successor r d) e.base).offset : Int) + e.insn.off1 := by
    rw [← link.base]
    have shift := COperands.same_slot r.ap r.fp (d.base == .fp) d.inc _ _ link.slot
    cases base : d.base <;> simp [base, registerAddress, successor, Registers.apAddr,
      Registers.fpAddr] at shift ⊢ <;> exact shift
  obtain ⟨_, lo, hi, eq⟩ := here
  refine ⟨base_ok good _, ?_, ?_, ?_⟩ <;> rw [← equal]
  · exact lo
  · exact hi
  · rw [← eq]
    cases d.base <;> cases e.base <;> rfl

inductive Mode where
  | memory
  | range128

structure Cache where
  mode : Mode
  slot : Address
  ptr : Address
  stackUsed : Nat
  cap : Nat
  external : 2 ≤ ptr.segment
  stackSmall : stackUsed < 2^63
  capSmall : cap < 2^63

def dest (c : Cache) (used : Nat) : Address := {c.ptr with offset := used}

def Fresh (c : Cache) (s : State) (used : Nat) : Prop :=
  ∀ k ≥ used, s.memory.read (dest c k) = none

structure Position (c : Cache) (s : State) (used : Nat) (d : Entry) : Prop where
  atSlot : Offset (registerAddress s.regs d.base) d.insn.off1 c.slot
  atPtr : (c.ptr.offset : Int) + d.insn.off2 = used

/-- Facts carried once for the batch, including the pointer and the
remaining headroom. No bound on AP relative to stackUsed is needed. -/
structure Cursor (c : Cache) (s : State) (used : Nat) (ds : List Entry) : Prop where
  good : RegistersValid s.regs
  ap : s.regs.ap + ds.length + 32767 < 2^64
  fp : s.regs.fp < 2^63
  pc : s.regs.pc.offset + ds.length < 2^64
  pointer : s.memory.read c.slot = some (.relocatable c.ptr)
  fresh : Fresh c s used
  head : ∀ {d tail}, ds = d :: tail → Position c s used d

theorem enter {c : Cache} {s : State} {d : Entry} {ds : List Entry} {used : Nat}
    (plan : Planned (d :: ds)) (good : RegistersValid s.regs)
    (ap : s.regs.ap < 2^63) (fp : s.regs.fp < 2^63)
    (pc : s.regs.pc.offset + (d::ds).length < 2^64)
    (slot : c.slot = index s.regs d.base d.baseBits) (present : c.slot.offset < c.stackUsed)
    (pointer : s.memory.read c.slot = some (.relocatable c.ptr))
    (low : c.ptr.offset < 2^63) (usedCap : used ≤ c.cap)
    (same : (((c.ptr.offset : Int) + d.insn.off2) % 2^64).toNat = used)
    (fresh : Fresh c s used) :
    Cursor c s used (d :: ds) := by
  refine ⟨good, (ap_width plan ap).2, fp, pc, pointer, fresh, ?_⟩
  intro e es eq
  cases eq
  constructor
  · rw [slot] at present ⊢
    exact stack_offset good (by omega) fp (present.trans c.stackSmall)
  · have small := usedCap.trans_lt c.capSmall
    have bounds : -32768 ≤ d.insn.off2 ∧ d.insn.off2 < 32768 :=
      DecodedInstruction.signedOffset_bounds d.displacement
    omega

/-- The matching owner is either absent or exactly the standard range
runner. Other registered owners may exist and can change with state. -/
def Owners (c : Cache) (bs : CAssignments.Bindings) : Prop :=
  ∀ s, (match (bs s).find? (fun b => c.ptr.segment == (b.allocation.segment : Int)) with
    | none => c.mode = .memory
    | some b => c.mode = .range128 ∧ b.contract = Builtin.RangeCheck.contract .standard)

theorem memory_owner {c : Cache} (mode : c.mode = .memory) : Owners c (fun _ => []) := by
  intro _
  exact mode

theorem range_owner {c : Cache} (mode : c.mode = .range128)
    (extent : State → Nat) (slot : Option Address) :
    Owners c (fun s => [Builtin.RangeCheck.binding .standard
      ⟨c.ptr.segment.toNat, extent s, c.cap, slot⟩]) := by
  intro s
  have ext := c.external
  have seg : (c.ptr.segment.toNat : Int) = c.ptr.segment := by omega
  simp [Builtin.RangeCheck.binding, seg, mode]

theorem no_candidate {c : Cache} {bs : CAssignments.Bindings} (owners : Owners c bs)
    (s : State) (k : Nat) : Builtin.Registry.deduce (bs s) s.memory.read (dest c k) = .ok none := by
  specialize owners s
  unfold Builtin.Registry.deduce
  simp only [dest]
  split
  · rfl
  next b found =>
    rw [found] at owners
    have same : b.contract = Builtin.RangeCheck.contract .standard := owners.2
    cases b with
    | mk contract allocation =>
      change contract = _ at same
      subst contract
      split <;> rfl

def admits : Mode → Value → Bool
  | .memory, _ => true
  | .range128, x => Builtin.RangeCheck.checkCell .standard (some x)

theorem limb_guard (x : CairoVM.Felt) (a b hi top : Nat) (ha : a < 2^64) (hb : b < 2^64)
    (repr : x.val = a + b * 2^64 + hi * 2^128 + top * 2^192) :
    admits .range128 (.felt x) = true ↔ hi = 0 ∧ top = 0 :=
  COperands.range128 x a b hi top ha hb repr

def put (c : Cache) (s : State) (used : Nat) (d : Entry) : Option (Value × State) :=
  let a := index s.regs d.dst d.dstBits
  if CPlan.image s d.insn = true ∧ used < c.cap ∧ a.offset < c.stackUsed then
    match s.memory.read a with
    | none => none
    | some v =>
      if admits c.mode v then
        match s.memory.write (dest c used) v with
        | .error _ => none
        | .ok n => some (v,⟨successor s.regs d,n⟩)
      else none
  else none

structure Candidate (c : Cache) (s : State) (used : Nat) (d : Entry)
    (v : Value) (t : State) : Prop where
  image : CPlan.image s d.insn = true
  fits : used < c.cap
  bounded : (index s.regs d.dst d.dstBits).offset < c.stackUsed
  read : s.memory.read (index s.regs d.dst d.dstBits) = some v
  write : s.memory.write (dest c used) v = .ok t.memory
  regs : t.regs = successor s.regs d

structure Installed (c : Cache) (s : State) (used : Nat) (d : Entry)
    (v : Value) (t : State) : Prop extends Candidate c s used d v t where
  accepted : admits c.mode v = true

theorem installed {c : Cache} {s t : State} {k : Nat} {d : Entry} {v : Value}
    (ok : put c s k d = some (v,t)) : Installed c s k d v t := by
  unfold put at ok
  dsimp only at ok
  split at ok
  next guards =>
    split at ok
    · contradiction
    next x read =>
      split at ok
      next accepted =>
        split at ok
        · contradiction
        next n write =>
          cases ok
          exact ⟨⟨guards.1,guards.2.1,guards.2.2,read,write,rfl⟩,accepted⟩
      next => contradiction
  next => contradiction

theorem slot_segment {c : Cache} {s : State} {used : Nat} {d : Entry}
    (pos : Position c s used d) : c.slot.segment = 1 := by
  have eq := congrArg Address.segment pos.atSlot.2.2.2
  cases flag : d.base <;> simp [flag, registerAddress, Registers.apAddr, Registers.fpAddr] at eq <;>
    exact eq.symm

theorem preserve {c : Cache} {s t : State} {used : Nat} {d : Entry} {ds : List Entry}
    {v : Value} (plan : Planned (d::ds)) (cur : Cursor c s used (d::ds))
    (hit : Installed c s used d v t) : Cursor c t (used+1) ds := by
  have pos := cur.head rfl
  have high := cur.ap
  have space := cur.pc
  simp only [List.length_cons] at high space
  have apNext : t.regs.ap + ds.length + 32767 < 2^64 := by
    rw [hit.regs]
    simp only [successor]
    split <;> omega
  have pcNext : t.regs.pc.offset + ds.length < 2^64 := by
    rw [hit.regs]
    simp only [successor, CControl.nextPC]
    omega
  have fpNext : t.regs.fp = s.regs.fp := by rw [hit.regs]; rfl
  have good : RegistersValid t.regs := by
    have seg : t.regs.pc.segment = s.regs.pc.segment := by rw [hit.regs]; rfl
    refine ⟨⟨?_, ?_, by omega⟩, by omega, ?_⟩
    · rw [seg]; exact cur.good.1.1
    · rw [seg]; exact cur.good.1.2.1
    · rw [fpNext]; exact cur.good.2.2
  refine ⟨good,apNext,by rw [fpNext]; exact cur.fp,pcNext,?_,?_,?_⟩
  · have distinct : dest c used ≠ c.slot := by
      intro bad
      have same := congrArg Address.segment bad
      change c.ptr.segment = c.slot.segment at same
      have one := slot_segment pos
      have external := c.external
      omega
    rw [Store.read_write hit.write, if_neg distinct]
    exact cur.pointer
  · intro i hi
    have distinct : dest c used ≠ dest c i := by
      simp [dest]
      omega
    rw [Store.read_write hit.write, if_neg distinct]
    exact cur.fresh _ (by omega)
  · intro e es eq
    cases eq
    have link : Follows d e := (show Follows d e ∧ Planned (e::es) from plan).1
    constructor
    · rw [hit.regs]
      rw [hit.regs] at good
      exact next_slot link good pos.atSlot
    · have same := pos.atPtr
      rw [← link.step]
      omega

theorem registered_edge {c : Cache} {s t : State} {used : Nat} {d : Entry} {ds : List Entry}
    {bs : CAssignments.Bindings} {v : Value} (p : ExecutionProfile)
    (owners : Owners c bs) (cur : Cursor c s used (d::ds))
    (hit : Candidate c s used d v t) :
    Execution.Dispatch.registeredStep bs p s = .ok t := by
  have pos := cur.head rfl
  have high := cur.ap
  have space := cur.pc
  simp only [List.length_cons] at high space
  have fetched := fetch_row hit.image
  have hd : dstAddress s.regs d.insn = .ok (index s.regs d.dst d.dstBits) :=
    (offsetAddress_ok_iff ..).mpr (stack_offset cur.good (by omega) cur.fp
      (hit.bounded.trans c.stackSmall))
  have h0 : op0Address s.regs d.insn = .ok c.slot :=
    (offsetAddress_ok_iff ..).mpr pos.atSlot
  have h1 : op1Address s.regs d.insn c.slot (some (.relocatable c.ptr)) = .ok (dest c used) := by
    change offsetAddress c.ptr d.displacement = _
    rw [offsetAddress_ok_iff]
    change Offset c.ptr d.insn.off2 _
    have ptr : c.ptr.Valid64 := (Store.valid_of_read cur.pointer).2
    have fits := hit.fits.trans c.capSmall
    unfold Offset
    rw [pos.atPtr]
    exact ⟨ptr, by omega, by omega, by simp [dest]⟩
  have absent := cur.fresh used (Nat.le_refl _)
  have cls : d.insn.classify.isSome = true := by rw [classified]; rfl
  have ind : d.insn.op1Addr = .op0 := rfl
  have stone : d.insn.opcodeExtension = .stone := rfl
  have req : Execution.Dispatch.requestFor .v4 s p = some (dest c used) := by
    simp [Execution.Dispatch.requestFor, Execution.Dispatch.indirectOperand, cur.good,
      fetched, cls, stone, ExecutionProfile.supports, ind, h0, cur.pointer, h1,
      absent, guard, Except.toOption]
  have empty : Execution.Dispatch.candidateFor .v4 (bs s) p s = .ok [] := by
    unfold Execution.Dispatch.candidateFor
    rw [req]
    simp [no_candidate owners, Except.map]
  have dispatched : Execution.Dispatch.step p s = .ok t := by
    rw [Execution.Dispatch.step_eq_handler cur.good fetched cls, stone]
    have resolved := CAssignments.resolve_right (y:=v) stone rfl hd h0 cur.pointer h1 absent
      hit.read (.inl ⟨rfl,rfl⟩) rfl hit.write
    have pc : s.regs.pc.offset + d.insn.size < 2^64 := by
      change s.regs.pc.offset + 1 < 2^64
      omega
    have ap : (CAssignments.advance s.regs d.insn).ap < 2^64 := by
      rw [advance_eq]
      simp only [successor]
      split <;> omega
    have cpu := CAssignments.linear_step (p:=p) cur.good fetched rfl rfl
      (inc_cases d) pc ap resolved
    rw [advance_eq, ← hit.regs] at cpu
    exact cpu
  unfold Execution.Dispatch.registeredStep Execution.Dispatch.registeredWith
  simp only [empty]
  exact dispatched

/-- Range checking is a builtin obligation, separate from operand
deduction. Check every new assignment to this segment before accepting
the CPU step. The CPU error type has no dedicated builtin constructor,
so the caller chooses the diagnostic for a rejected range value. -/
def validates (c : Cache) (s t : State) : Bool :=
  t.memory.bindings.all fun x =>
    if x.1.segment = c.ptr.segment ∧ s.memory.read x.1 = none then admits c.mode x.2 else true

def checkedStep (c : Cache) (bs : CAssignments.Bindings) (p : ExecutionProfile)
    (reject : StepError) : Tick := fun s =>
  match Execution.Dispatch.registeredStep bs p s with
  | .error e => .error e
  | .ok t => if validates c s t then .ok t else .error reject

theorem validate_write {c : Cache} {s t : State} {used : Nat} {d : Entry} {v : Value}
    (hit : Installed c s used d v t) : validates c s t = true := by
  rw [validates, List.all_eq_true]
  intro x mem
  obtain ⟨a,y⟩ := x
  have read : t.memory.read a = some y := Store.mem_bindings_iff.mp mem
  rw [Store.read_write hit.write] at read
  split
  next candidate =>
    have fresh : s.memory.read a = none := candidate.2
    split at read
    · cases read; exact hit.accepted
    · rw [fresh] at read; contradiction
  next => rfl

theorem reject_write {c : Cache} {s t : State} {bs : CAssignments.Bindings} {p : ExecutionProfile}
    {k : Nat} {v : Value} (reject : StepError)
    (edge : Execution.Dispatch.registeredStep bs p s = .ok t)
    (new : s.memory.read (dest c k) = none)
    (assigned : t.memory.read (dest c k) = some v) (bad : admits c.mode v = false) :
    checkedStep c bs p reject s = .error reject := by
  rw [checkedStep, edge]
  have invalid : validates c s t ≠ true := by
    intro valid
    have h := (List.all_eq_true.mp valid) (dest c k,v)
      ((Store.mem_bindings_iff (a:=dest c k) (v:=v)).mpr assigned)
    simp only [if_pos (show (dest c k).segment = c.ptr.segment ∧
      s.memory.read (dest c k) = none from ⟨rfl,new⟩), bad] at h
    contradiction
  simp [invalid]

/-- A failed range guard is not proved away by assuming an accepted
CPU edge. Derive the exact rejected CPU proposal from the live source
and cursor, without assuming a successful assignment or dispatcher. -/
theorem bad_source {c : Cache} {s : State} {k : Nat} {d : Entry} {ds : List Entry}
    {bs : CAssignments.Bindings} {v : Value} (p : ExecutionProfile) (reject : StepError)
    (owners : Owners c bs) (cur : Cursor c s k (d::ds))
    (image : CPlan.image s d.insn = true) (fits : k < c.cap)
    (bounded : (index s.regs d.dst d.dstBits).offset < c.stackUsed)
    (read : s.memory.read (index s.regs d.dst d.dstBits) = some v)
    (bad : admits c.mode v = false) :
    put c s k d = none ∧ checkedStep c bs p reject s = .error reject := by
  constructor
  · simp [put,image,fits,bounded,read,bad]
  have ptr : c.ptr.Valid64 := (Store.valid_of_read cur.pointer).2
  have addr : (dest c k).Valid64 :=
    ⟨ptr.1,ptr.2.1,by have := fits.trans c.capSmall; change k < 2^64; omega⟩
  have val := (Store.valid_of_read read).2
  have absent := cur.fresh k (Nat.le_refl _)
  have ⟨m,w⟩ : ∃ m, s.memory.write (dest c k) v = .ok m := by
    simp [Store.write, addr, val, absent]
  have next : Candidate c s k d v ⟨successor s.regs d,m⟩ :=
    ⟨image,fits,bounded,read,w,rfl⟩
  refine reject_write reject (registered_edge p owners cur next) absent ?_ bad
  change m.read (dest c k) = some v
  rw [Store.read_write w, if_pos rfl]

def RangePrefix (c : Cache) (s : State) (used : Nat) : Prop :=
  ∀ k < used, Builtin.RangeCheck.Accepts .standard (s.memory.read (dest c k))

theorem range_push {c : Cache} {s t : State} {used : Nat} {d : Entry} {v : Value}
    (range : c.mode = .range128) (hit : Installed c s used d v t)
    (before : RangePrefix c s used) : RangePrefix c t (used+1) := by
  intro k hk
  by_cases eq : k = used
  · subst k
    rw [Store.read_write hit.write, if_pos rfl]
    have admitted := hit.accepted
    rw [range] at admitted
    exact (Builtin.RangeCheck.checkCell_iff ..).mp admitted
  · have distinct : dest c used ≠ dest c k := by simp [dest,Ne.symm eq]
    rw [Store.read_write hit.write, if_neg distinct]
    exact before _ (by omega)

/-- The complete range runner accepts every intermediate extent. If
there is a stack stop cell, its value must describe that exact extent.
Ordinary memory and any unrelated builtin segments are unconstrained. -/
theorem range_valid {c : Cache} {s : State} {used : Nat} {stop : Option Address}
    (ptr : c.ptr.Valid64) (fits : used ≤ c.cap) (fresh : Fresh c s used)
    (done : RangePrefix c s used)
    (included : ∀ a, stop = some a → s.memory.read a = some (.relocatable (dest c used))) :
    (Builtin.RangeCheck.binding .standard ⟨c.ptr.segment.toNat,used,c.cap,stop⟩).validate
      s.memory = true := by
  let a : Builtin.Allocation := ⟨c.ptr.segment.toNat,used,c.cap,stop⟩
  let b := Builtin.RangeCheck.binding .standard a
  have ext := c.external
  have seg : (a.segment : Int) = c.ptr.segment := by simp [a]; omega
  have addr (i : Nat) : a.addr i = dest c i := by simp [Builtin.Allocation.addr,dest,seg]
  change b.validate s.memory = true
  apply (Builtin.RangeCheck.validate_iff .standard a s.memory).mpr
  refine ⟨?_, ?_, ?_, ?_⟩
  · change b.Fits
    have top : (a.addr c.cap).Valid64 := by
      rw [addr]
      exact ⟨ptr.1,ptr.2.1,by have := c.capSmall; change c.cap < 2^64; omega⟩
    exact ⟨top, Nat.zero_le _, fits, by
      change ((Builtin.RangeCheck.binding .standard a).stop).offset ≤ c.cap
      rw [Builtin.RangeCheck.stop]
      exact fits⟩
  · constructor
    · intro key v read same
      change key.segment = (a.segment : Int) at same
      rw [seg] at same
      change key.offset < used
      by_contra h
      have atKey : dest c key.offset = key := by
        cases key; simp [dest] at same ⊢; exact same.symm
      have none := fresh key.offset (Nat.le_of_not_lt h)
      rw [atKey,read] at none
      contradiction
    · change used = 0 ∨ (s.memory.read (a.addr (used - 1))).isSome = true
      by_cases zero : used = 0
      · exact .inl zero
      · obtain ⟨x, read, _⟩ := done (used-1) (by omega)
        exact .inr (by rw [addr, read]; rfl)
  · unfold Builtin.Binding.StopMatches
    rw [Builtin.RangeCheck.stop, addr]
    cases stop
    · trivial
    · exact included _ rfl
  · intro k hk
    rw [addr]
    exact done _ hk

/-- The first instruction has already gone through the hint scheduler.
The exact C cumulative-bound comparison cannot hide an intervening hint. -/
def intervening (bounds : Nat → Nat) (start : Nat) : Barrier := fun s =>
  bounds (s.regs.pc.offset + 1) != bounds (start+1)

theorem before_hint {bounds : Nat → Nat} {start pc : Nat} {s : State}
    (mono : Monotone bounds) (later : start < pc) (reached : pc ≤ s.regs.pc.offset)
    (hint : bounds pc ≠ bounds (pc+1)) : intervening bounds start s = true := by
  have low : bounds (start+1) ≤ bounds pc := mono (show start+1 ≤ pc from later)
  have high := mono (Nat.succ_le_succ reached)
  have strict := (mono (Nat.le_succ pc)).lt_of_ne hint
  simp only [intervening, bne_iff_ne]
  exact (lt_of_le_of_lt low (lt_of_lt_of_le strict high)).ne'

structure Output where
  rows : List Registers
  values : List Value
  last : State

def group (c : Cache) (stop : Address) (barrier : Barrier) :
    Nat → List Entry → Nat → State → Output
  | 0, _, _, s | _+1, [], _, s => ⟨[],[],s⟩
  | n+1, d::ds, used, s =>
    if s.regs.pc = stop ∨ barrier s = true then ⟨[],[],s⟩ else
    match put c s used d with
    | none => ⟨[],[],s⟩
    | some (v,t) =>
      let tail := group c stop barrier n ds (used+1) t
      ⟨s.regs :: tail.rows, v :: tail.values, tail.last⟩

def bumps : List Entry → Nat
  | [] => 0
  | d :: ds => (if d.inc then 1 else 0) + bumps ds

structure Sound (c : Cache) (bs : CAssignments.Bindings) (p : ExecutionProfile)
    (stop : Address) (barrier : Barrier) (fuel : Nat) (ds : List Entry)
    (used : Nat) (s : State) (out : Output) : Prop where
  budget : out.rows.length ≤ fuel
  span : out.rows.length ≤ ds.length
  cap : used + out.rows.length ≤ c.cap
  count : out.values.length = out.rows.length
  pc : out.last.regs.pc = CControl.nextPC s.regs out.rows.length
  ap : out.last.regs.ap = s.regs.ap + bumps (ds.take out.rows.length)
  fp : out.last.regs.fp = s.regs.fp
  regs : RegistersValid out.last.regs
  cpu : Segment (Execution.Dispatch.registeredStep bs p) stop barrier s out.rows out.last
  checked : ∀ reject, Segment (checkedStep c bs p reject) stop barrier s out.rows out.last
  writes : s.memory.writeMany (COperands.writes c.ptr.segment used out.values) = .ok out.last.memory
  stack : ∀ k, out.last.memory.read ⟨1,k⟩ = s.memory.read ⟨1,k⟩
  fresh : Fresh c out.last (used + out.rows.length)
  cursor : Cursor c out.last (used + out.rows.length) (ds.drop out.rows.length)
  range : c.mode = .range128 → RangePrefix c s used →
    RangePrefix c out.last (used + out.rows.length)

private theorem empty {c : Cache} {bs p stop barrier fuel ds used s}
    (fits : used ≤ c.cap) (cur : Cursor c s used ds) :
    Sound c bs p stop barrier fuel ds used s ⟨[],[],s⟩ :=
  ⟨Nat.zero_le _, Nat.zero_le _, fits, rfl, rfl, rfl, rfl, cur.good, .done,
    fun _ => .done, rfl, fun _ => rfl, cur.fresh, cur, fun _ h => h⟩

theorem group_sound {c : Cache} {s : State} {used : Nat} {ds : List Entry}
    {bs : CAssignments.Bindings} (p : ExecutionProfile) (stop : Address)
    (barrier : Barrier) (fuel : Nat) (plan : Planned ds)
    (owners : Owners c bs) (fits : used ≤ c.cap) (cur : Cursor c s used ds) :
    Sound c bs p stop barrier fuel ds used s (group c stop barrier fuel ds used s) := by
  induction fuel generalizing ds used s with
  | zero => exact empty fits cur
  | succ n ih =>
    cases ds with
    | nil => exact empty fits cur
    | cons d ds =>
      by_cases done : s.regs.pc = stop ∨ barrier s = true
      · rw [group, if_pos done]
        exact empty fits cur
      obtain ⟨live, clear⟩ := not_or.mp done
      have clear := Bool.eq_false_iff.mpr clear
      cases result : put c s used d with
      | none =>
        simp only [group, if_neg done, result]
        exact empty fits cur
      | some pair =>
        obtain ⟨v,t⟩ := pair
        have hit := installed result
        have step := registered_edge p owners cur hit.toCandidate
        have rest : Planned ds := by
          cases ds
          · trivial
          · exact plan.2
        have tail := ih (used:=used+1) rest hit.fits (preserve plan cur hit)
        have shift : used + ((group c stop barrier n ds (used+1) t).rows.length+1) =
            used+1 + (group c stop barrier n ds (used+1) t).rows.length := by omega
        simp only [group, if_neg done, result]
        refine ⟨Nat.succ_le_succ tail.budget, Nat.succ_le_succ tail.span,
          ?_, congrArg Nat.succ tail.count, ?_, ?_, ?_, tail.regs, .next live clear step tail.cpu,
          fun reject => .next live clear ?_ (tail.checked reject), ?_, ?_, ?_, ?_, ?_⟩
        · simp only [List.length_cons]
          have := tail.cap
          omega
        · rw [tail.pc, hit.regs]
          simp only [successor,CControl.nextPC,List.length_cons,Address.mk.injEq]
          exact ⟨trivial, by omega⟩
        · rw [tail.ap,hit.regs]
          simp only [successor,List.length_cons,List.take_succ_cons,bumps,Nat.add_assoc]
        · rw [tail.fp, hit.regs]
          rfl
        · simp [checkedStep, step, validate_write hit]
        · have write : s.memory.write ⟨c.ptr.segment,used⟩ v = .ok t.memory := hit.write
          simp only [COperands.writes, Store.writeMany, write]
          exact tail.writes
        · intro k
          rw [tail.stack, Store.read_write hit.write]
          have diff : dest c used ≠ ⟨1,k⟩ := by
            have := c.external
            simp [dest]; omega
          rw [if_neg diff]
        · simp only [List.length_cons]
          rw [shift]
          exact tail.fresh
        · simp only [List.length_cons, List.drop_succ_cons]
          rw [shift]
          exact tail.cursor
        · intro range before
          simp only [List.length_cons]
          rw [shift]
          exact tail.range range (range_push range hit before)

/-- On hitting a hint, resume at exactly its pre-state with the
remaining fuel. The callback or general handler may have arbitrary
effects, including failure. No claims are made about those effects. -/
theorem resume {c bs p stop barrier fuel ds used s out} {tick : Tick}
    (h : Sound c bs p stop barrier fuel ds used s out) (reject : StepError)
    (same : ∀ x, barrier x = false → tick x = checkedStep c bs p reject x) :
    scalar tick stop fuel s =
      prepend out.rows (scalar tick stop (fuel - out.rows.length) out.last) :=
  scalar_prefix ((h.checked reject).lift same) h.budget

theorem cut {c bs p stop barrier fuel ds used s out}
    (h : Sound c bs p stop barrier fuel ds used s out) (reject : StepError) :
    scalar (checkedStep c bs p reject) stop fuel s =
      prepend out.rows (scalar (checkedStep c bs p reject) stop
        (fuel - out.rows.length) out.last) :=
  resume h reject (fun _ _ => rfl)

theorem failure {c bs p stop barrier fuel ds used s out e}
    (h : Sound c bs p stop barrier fuel ds used s out) (reject : StepError)
    (fuelLeft : out.rows.length < fuel) (live : out.last.regs.pc ≠ stop)
    (miss : checkedStep c bs p reject out.last = .error e) :
    scalar (checkedStep c bs p reject) stop fuel s = ⟨out.rows,out.last,.failed e⟩ := by
  rw [cut h reject]
  cases remain : fuel - out.rows.length with
  | zero => omega
  | succ n => simp [scalar, live, miss, prepend]

theorem range_failure {c bs p stop barrier fuel ds used s out} {d tail v}
    (h : Sound c bs p stop barrier fuel ds used s out) (reject : StepError)
    (fuelLeft : out.rows.length < fuel) (live : out.last.regs.pc ≠ stop)
    (owners : Owners c bs) (next : ds.drop out.rows.length = d::tail)
    (image : CPlan.image out.last d.insn = true) (space : used + out.rows.length < c.cap)
    (bounded : (index out.last.regs d.dst d.dstBits).offset < c.stackUsed)
    (read : out.last.memory.read (index out.last.regs d.dst d.dstBits) = some v)
    (bad : admits c.mode v = false) :
    scalar (checkedStep c bs p reject) stop fuel s = ⟨out.rows,out.last,.failed reject⟩ := by
  have cur := h.cursor
  rw [next] at cur
  exact failure h reject fuelLeft live
    (bad_source p reject owners cur image space bounded read bad).2

end CIndirect

/-!
Relate the *unmodified input stack* scan of indirect_run to the
per-step model, including C's clipping and its delayed publication.
We require image agreement only at plan creation. A stop outside the
program segment (e.g. a return target) never clips the group.
-/
namespace CIndirect
open CairoVM CChunks

/-- A whole-program image invariant is stronger than needed. -/
def Predecoded (m : Store) : Registers → List Entry → Prop
  | _, [] => True
  | r, d :: ds => CPlan.image ⟨r,m⟩ d.insn = true ∧ Predecoded m (successor r d) ds

def clip (c : Cache) (stop : Address) (r : Registers) (used fuel span : Nat) : Nat :=
  let n := min (min span fuel) (c.cap - used)
  if stop.segment = r.pc.segment ∧ stop.offset ≥ r.pc.offset ∧ stop.offset - r.pc.offset < n then
    stop.offset - r.pc.offset
  else n

theorem clip_stop {r : Registers} {stop : Address} (c : Cache) (used fuel span : Nat)
    (hit : r.pc = stop) : clip c stop r used fuel span = 0 := by
  subst stop
  by_cases zero : min (min span fuel) (c.cap - used) = 0
  · simp [clip,zero]
  · have eq : r.pc.segment = r.pc.segment ∧ r.pc.offset ≥ r.pc.offset ∧
        r.pc.offset - r.pc.offset < min (min span fuel) (c.cap - used) :=
      ⟨rfl, Nat.le_refl _, by rw [Nat.sub_self]; exact Nat.pos_of_ne_zero zero⟩
    unfold clip
    dsimp only
    rw [if_pos eq, Nat.sub_self]

theorem clip_next {c : Cache} {stop : Address} {r : Registers} {used : Nat}
    (d : Entry) (fuel span : Nat) (live : r.pc ≠ stop) (space : used < c.cap) :
    clip c stop r used (fuel+1) (span+1) =
      clip c stop (successor r d) (used+1) fuel span + 1 := by
  have different : stop.segment = r.pc.segment → stop.offset ≠ r.pc.offset := by
    intro segment offset
    apply live
    exact (congr (congrArg Address.mk segment) offset).symm
  simp only [clip, successor, CControl.nextPC]
  split_ifs <;> omega

/-- Every iteration reads from one and the same store. -/
def source (c : Cache) (m : Store) (r : Registers) (d : Entry) : Option Value :=
  let a := CControl.index r d.dst d.dstBits
  if a.offset < c.stackUsed then
    match m.read a with
    | some x => if admits c.mode x then some x else none
    | none => none
  else none

def scan (c : Cache) (m : Store) (bounds : Nat → Nat) (start : Nat) :
    Nat → Registers → List Entry → List Registers × List Value
  | 0, _, _ | _+1, _, [] => ([],[])
  | n+1, r, d::ds =>
    if bounds (r.pc.offset+1) != bounds (start+1) then ([],[]) else
    match source c m r d with
    | none => ([],[])
    | some x =>
      let tail := scan c m bounds start n (successor r d) ds
      (r :: tail.1, x :: tail.2)

def Same (s : State) (m : Store) : Prop :=
  ∀ a : Address, a.segment ≤ 1 → s.memory.read a = m.read a

theorem unchanged {m : Store} {c : Cache} {s t : State} {k : Nat} {d : Entry} {v : Value}
    (before : Same s m) (hit : Installed c s k d v t) : Same t m := by
  intro a low
  have diff : dest c k ≠ a := by
    intro bad
    have eq := congrArg Address.segment bad
    change c.ptr.segment = a.segment at eq
    have := c.external
    omega
  rw [Store.read_write hit.write, if_neg diff]
  exact before _ low

theorem source_eq {c : Cache} {s : State} {m : Store} {k : Nat} {d : Entry} {ds : List Entry}
    (cur : Cursor c s k (d :: ds)) (space : k < c.cap) (prog : s.regs.pc.segment = 0)
    (same : Same s m) (image : CPlan.image ⟨s.regs,m⟩ d.insn = true) :
    source c m s.regs d = (put c s k d).map Prod.fst := by
  have here : CPlan.image s d.insn = true := by
    simp only [CPlan.image, same _ (show s.regs.pc.segment ≤ 1 by omega)] at image ⊢
    exact image
  have one : (CControl.index s.regs d.dst d.dstBits).segment ≤ 1 := by
    cases flag : d.dst <;> change (1 : Int) ≤ 1 <;> exact le_rfl
  simp only [source, put, here, space, true_and, ← same _ one]
  split
  · cases read : s.memory.read (CControl.index s.regs d.dst d.dstBits) with
    | some x =>
      have ptr : c.ptr.Valid64 := (Store.valid_of_read cur.pointer).2
      have a : (dest c k).Valid64 :=
        ⟨ptr.1,ptr.2.1,by have := space.trans c.capSmall; change k < 2^64; omega⟩
      have v := (Store.valid_of_read read).2
      have ⟨n,w⟩ : ∃ n, s.memory.write (dest c k) x = .ok n := by
        simp [Store.write, a, v, cur.fresh _ (Nat.le_refl _)]
      cases ok : admits c.mode x <;> simp [ok,w]
    | none => rfl
  · rfl

/-- Match the exact maximal prefix, including the first failure of any
source or range guard. Between steps only the shadow registers change.
This equality uses neither final memory nor a supplied execution trace. -/
theorem scan_eq {c : Cache} {m : Store} {s : State} {k : Nat} {ds : List Entry}
    (stop : Address) (bounds : Nat → Nat) (start fuel : Nat)
    (plan : Planned ds) (cur : Cursor c s k ds) (prog : s.regs.pc.segment = 0)
    (same : Same s m) (decoded : Predecoded m s.regs ds) :
    scan c m bounds start (clip c stop s.regs k fuel ds.length) s.regs ds =
      let out := group c stop (intervening bounds start) fuel ds k s
      (out.rows, out.values) := by
  induction fuel generalizing ds k s with
  | zero => simp [clip, scan, group]
  | succ fuel ih =>
    cases ds with
    | nil => simp [clip, scan, group]
    | cons d ds =>
      by_cases done : s.regs.pc = stop
      · simp only [clip_stop c _ _ _ done, scan, group, done, true_or, if_true]
      by_cases space : k < c.cap
      · rw [List.length_cons, clip_next d _ _ done space, scan, group]
        by_cases pending : intervening bounds start s = true
        · unfold intervening at pending
          simp [intervening,pending] at *
        have src := source_eq cur space prog same decoded.1
        have clear : (bounds (s.regs.pc.offset+1) != bounds (start+1)) ≠ true := pending
        simp only [if_neg clear, if_neg (not_or.mpr ⟨done,pending⟩), src]
        cases putResult : put c s k d with
        | none => rfl
        | some pair =>
          obtain ⟨x,t⟩ := pair
          have hit := installed putResult
          have rest : Planned ds := by
            cases ds
            · trivial
            · exact plan.2
          have image : Predecoded m t.regs ds := by rw [hit.regs]; exact decoded.2
          have code : t.regs.pc.segment = 0 := by rw [hit.regs]; exact prog
          have next := ih rest (preserve plan cur hit) code (unchanged same hit) image
          rw [hit.regs] at next
          simp only [Option.map, next]
      · have clipped : clip c stop s.regs k (fuel+1) (d::ds).length = 0 := by
          simp [clip,Nat.sub_eq_zero_of_le (Nat.le_of_not_lt space)]
        have rejected : put c s k d = none := by simp [put,space]
        rw [clipped,scan,group]
        split <;> simp [rejected]

/-- Delayed publication of the accepted prefix. An uncommitted guard
miss has no representation in the new extent or register trace. -/
def publish (c : Cache) (r : Registers) (m : Store) (used : Nat) (ds : List Entry)
    (rows : List Registers) (values : List Value) : Except StepError Output := do
  let mem ← m.writeMany (COperands.writes c.ptr.segment used values)
  let regs : Registers :=
    ⟨CControl.nextPC r rows.length, r.ap + bumps (ds.take rows.length), r.fp⟩
  return ⟨rows, values, ⟨regs, mem⟩⟩

def run (c : Cache) (stop : Address) (bounds : Nat → Nat) (fuel : Nat)
    (ds : List Entry) (used : Nat) (s : State) : Except StepError Output :=
  let n := clip c stop s.regs used fuel ds.length
  let inputs := scan c s.memory bounds s.regs.pc.offset n s.regs ds
  publish c s.regs s.memory used ds inputs.1 inputs.2

theorem publish_eq {c bs p stop barrier fuel ds used s out}
    (sound : Sound c bs p stop barrier fuel ds used s out) :
    publish c s.regs s.memory used ds out.rows out.values = .ok out := by
  simp only [publish, sound.writes, bind, Except.bind, pure, Except.pure,
    ← sound.pc, ← sound.ap, ← sound.fp]

/-- Entry guards, segment ownership, decoded image and the ordinary VM
extent invariants suffice for successful publication. No precondition
asserts that any step, assignment or builtin check will succeed. -/
theorem run_sound {c : Cache} {s : State} {used : Nat} {ds : List Entry}
    {bs : CAssignments.Bindings} (p : ExecutionProfile) (stop : Address)
    (bounds : Nat → Nat) (fuel : Nat) (plan : Planned ds)
    (owners : Owners c bs) (fits : used ≤ c.cap) (cur : Cursor c s used ds)
    (prog : s.regs.pc.segment = 0) (decoded : Predecoded s.memory s.regs ds) :
    ∃ out, run c stop bounds fuel ds used s = .ok out ∧
      Sound c bs p stop (intervening bounds s.regs.pc.offset) fuel ds used s out := by
  have sound := group_sound p stop (intervening bounds s.regs.pc.offset) fuel plan owners fits cur
  refine ⟨_, ?_, sound⟩
  unfold run
  simp only [scan_eq stop bounds s.regs.pc.offset fuel plan cur prog (fun _ _ => rfl) decoded]
  exact publish_eq sound

theorem range_check {c bs p stop barrier fuel ds used s out} {slot : Option Address}
    (cur : Cursor c s used ds) (range : c.mode = .range128)
    (before : RangePrefix c s used)
    (sound : Sound c bs p stop barrier fuel ds used s out)
    (included : ∀ a, slot = some a →
      out.last.memory.read a = some (.relocatable (dest c (used + out.rows.length)))) :
    (Builtin.RangeCheck.binding .standard
      ⟨c.ptr.segment.toNat, used + out.rows.length, c.cap, slot⟩).validate out.last.memory = true :=
  range_valid (Store.valid_of_read cur.pointer).2 sound.cap sound.fresh
    (sound.range range before) included

end CIndirect
