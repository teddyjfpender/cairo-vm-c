import CairoVM.Execution.Dispatch

/-!
Stone control shortcuts selected by plan.c. Start with the actual raw
instruction and immediate cells, prove both decoder and strict v4 gate,
and give exact successor registers and memory. Relative targets use field
addition, including negative displacements. A return preserves the full
saved PC but restores only the saved pointer's offset into FP.

These are the decoded-state obligations for control shortcuts, not a
verification of C layout, allocation, the decoder implementation or hints.
-/
namespace CControl

open CairoVM CairoVM.Execution.Base

def callRel : DecodedInstruction :=
  ⟨32768,32769,32769,.ap,.ap,.imm,.default,.jumpRel,.default,.call,.stone⟩

def ret : DecodedInstruction :=
  ⟨32766,32767,32767,.fp,.fp,.fp,.default,.jump,.default,.ret,.stone⟩

def jumpRel : DecodedInstruction :=
  ⟨32767,32767,32769,.fp,.fp,.imm,.default,.jumpRel,.default,.nop,.stone⟩

def advance : DecodedInstruction :=
  ⟨32767,32767,32769,.fp,.fp,.imm,.default,.regular,.add,.nop,.stone⟩

def branch (reg : Register) (bits : Fin 65536) (inc : Bool) : DecodedInstruction :=
  ⟨bits,32767,32769,reg,.fp,.imm,.default,.jnz,if inc then .add1 else .default,.nop,.stone⟩

structure Plan (i : DecodedInstruction) (kind : StwoInstruction) : Prop where
  valid : i.Valid
  classified : i.classify = some kind
  stone : i.opcodeExtension = .stone
  direct : i.op1Addr ≠ .op0

theorem call_plan : Plan callRel .callRelImm := by
  exact ⟨(Decode.Fields.firstError_eq_none_iff _).mp rfl, rfl, rfl, by decide⟩

theorem ret_plan : Plan ret .ret := by
  exact ⟨(Decode.Fields.firstError_eq_none_iff _).mp rfl, rfl, rfl, by decide⟩

theorem jump_plan : Plan jumpRel .jumpRelImm := by
  exact ⟨(Decode.Fields.firstError_eq_none_iff _).mp rfl, rfl, rfl, by decide⟩

theorem advance_plan : Plan advance .addAp := by
  exact ⟨(Decode.Fields.firstError_eq_none_iff _).mp rfl, rfl, rfl, by decide⟩

private theorem branch_valid (reg : Register) (bits : Fin 65536) (inc : Bool) :
    (branch reg bits inc).Valid := by
  have offsets : (Decode.fieldsOf (branch reg bits inc)).offsetsOK := by
    constructor <;> intro impossible <;> change (0 : Nat) = _ at impossible <;> contradiction
  refine ⟨Or.inr (Or.inl rfl), Or.inr (Or.inr (Or.inr rfl)),
    ⟨?_, fun _ => rfl⟩, Or.inl rfl, ?_, ?_, ?_, ?_, offsets⟩
  · change (0 : Nat) < 3; decide
  · change (0 : Nat) < 4; decide
  · rintro (h | h) <;> change (0 : Nat) = _ at h <;> contradiction
  · intro h; change (0 : Nat) = 3 at h; contradiction
  · cases inc
    · exact ⟨by change (0 : Nat) < 3; decide, fun _ => rfl⟩
    · refine ⟨by change (2 : Nat) < 3; decide, ?_⟩
      intro h; change (0 : Nat) = 1 at h; contradiction

private theorem classify_jnz {i : DecodedInstruction}
    (imm : i.op1Addr = .imm) (plus : i.off2 = 1)
    (dummy : i.op0Register = .fp) (minus : i.off1 = -1)
    (op : i.opcode = .nop) (pc : i.pcUpdate = .jnz)
    (res : i.res = .unconstrained) (stone : i.opcodeExtension = .stone)
    (ap : i.apUpdate = .regular ∨ i.apUpdate = .add1) :
    i.classify = some .jnz := by
  rcases ap with same | inc
  · simp [DecodedInstruction.classify, guard, imm, plus, dummy, minus, op, pc, res, stone, same]
  · simp [DecodedInstruction.classify, guard, imm, plus, dummy, minus, op, pc, res, stone, inc]

private theorem branch_class (reg : Register) (bits : Fin 65536) (inc : Bool) :
    (branch reg bits inc).classify = some .jnz := by
  refine classify_jnz rfl ?_ rfl ?_ rfl rfl rfl rfl ?_
  · change DecodedInstruction.signedOffset 32769 = 1
    decide
  · change DecodedInstruction.signedOffset 32767 = -1
    decide
  · cases inc
    · exact .inl rfl
    · exact .inr rfl

theorem branch_plan (reg : Register) (bits : Fin 65536) (inc : Bool) :
    Plan (branch reg bits inc) .jnz :=
  ⟨branch_valid .., branch_class .., rfl, by simp [branch]⟩

def Encoded (m : Store) (r : Registers) (i : DecodedInstruction) : Prop :=
  ∃ w : CairoVM.Felt, m.read r.pc = some (.felt w) ∧ i.encode = w.val

theorem Plan.fetched {m r i k} (plan : Plan i k) (image : Encoded m r i) :
    fetch m r = .ok i := by
  obtain ⟨w, read, encoded⟩ := image
  have decoded := (decodeInstruction_ok_iff ..).mpr ⟨plan.valid, encoded⟩
  simp [fetch, readCell, read, decoded, bind, Except.bind, Except.mapError]

/-- All modeled control transfers bypass independent builtin deduction
because none uses op0-relative addressing. The registry can be arbitrary. -/
structure Runs (s t : MachineState Store) : Prop where
  ordinary : ∀ p, Execution.Dispatch.step p s = .ok t
  registered : ∀ bs p, Execution.Dispatch.registeredStep bs p s = .ok t

private theorem dispatch {s t : MachineState Store} {i k}
    (plan : Plan i k) (valid : RegistersValid s.regs) (image : Encoded s.memory s.regs i)
    (run : Execution.Deduction.step .base s = .ok t) : Runs s t := by
  have fetched := plan.fetched image
  have cls : i.classify.isSome = true := by simp [plan.classified]
  have ordinary : ∀ p, Execution.Dispatch.step p s = .ok t := by
    intro p
    rw [Execution.Dispatch.step_eq_handler valid fetched cls, plan.stone]
    exact run
  refine ⟨ordinary, ?_⟩
  intro bs p
  have empty : Execution.Dispatch.requestFor .v4 s p = none := by
    simp [Execution.Dispatch.requestFor, Execution.Dispatch.indirectOperand,
      valid, fetched, cls, plan.stone, plan.direct, ExecutionProfile.supports,
      guard, Except.toOption]
    intro a h; change none = some a at h; cases h
  unfold Execution.Dispatch.registeredStep Execution.Dispatch.registeredWith
  simp only [Execution.Dispatch.candidateFor, empty]
  exact ordinary p

private theorem read_only {m r i k} {t : Registers} (plan : Plan i k) (valid : RegistersValid r)
    (image : Encoded m r i) (o : Operands) (res : Option Value)
    (inputs : OperandsIn m r i o) (result : ResultRule i o res) (asserts : Asserts r i o res)
    (fp : FpRule r i o.dst t.fp) (ap : ApRule r i res t.ap) (pc : PcRule r i o res t.pc) :
    Runs ⟨r,m⟩ ⟨t,m⟩ := by
  apply dispatch plan valid image
  apply Execution.Deduction.step_of_assigned
  apply (step_ok_iff ..).mpr
  obtain ⟨w, read, encoded⟩ := image
  exact ⟨valid, rfl, w, i, o, res, read, plan.valid, encoded, plan.stone,
    by rw [plan.stone]; rfl, inputs, result, asserts, fp, ap, pc⟩

def nextPC (r : Registers) (n : Nat) : Address :=
  { r.pc with offset := r.pc.offset + n }

def relative (r : Registers) (delta : CairoVM.Felt) : Address :=
  { r.pc with offset := (Fin.ofNat feltModulus r.pc.offset + delta).val }


/-- The C plan tests whether this canonical target fits a word.
The formula includes backward relative jumps. -/
theorem relative_eq (r : Registers) (delta : CairoVM.Felt) :
    (relative r delta).offset = (Felt.add (Felt.ofNat r.pc.offset) delta).val := by
  have eq : Felt.add (Felt.ofNat r.pc.offset) delta =
      Fin.ofNat feltModulus r.pc.offset + delta := Felt.toZMod_add ..
  rw [eq]
  rfl

/-- The LP64 wrapped index used by the JNZ shortcut. -/
def index (r : Registers) (reg : Register) (bits : Fin 65536) : Address :=
  let a := registerAddress r reg
  {a with offset := (((a.offset : Int) + DecodedInstruction.signedOffset bits) % 2^64).toNat}

/-- Indexing below used catches signed underflow. Both positive overflow
and an out-of-range result are excluded by the low-half checks. -/
theorem index_offset {r : Registers} {reg : Register} {bits : Fin 65536} {used : Nat}
    (low : r.ap < 2^63) (fp : r.fp ≤ used) (capacity : used < 2^63)
    (guarded : (index r reg bits).offset < used) :
    Offset (registerAddress r reg) (DecodedInstruction.signedOffset bits) (index r reg bits) := by
  have lo : (registerAddress r reg).offset < 2^63 := by
    cases reg
    · exact low
    · exact fp.trans_lt capacity
  have valid : (registerAddress r reg).Valid64 := by
    cases reg <;> simp [registerAddress, Registers.fpAddr, Registers.apAddr, Address.Valid64] <;> omega
  obtain ⟨neg,pos⟩ := DecodedInstruction.signedOffset_bounds bits
  dsimp only [index] at guarded ⊢
  refine ⟨valid, ?_, ?_, ?_⟩
  · omega
  · omega
  · have n : 0 ≤ ((registerAddress r reg).offset : Int) + DecodedInstruction.signedOffset bits := by
      omega
    rw [Int.emod_eq_of_lt n (by omega)]

private theorem plus_one {a : Address} (valid : a.Valid64) (fits : a.offset + 1 < 2^64) :
    Offset a 1 {a with offset := a.offset + 1} := by
  have same : ((a.offset : Int) + 1).toNat = a.offset + 1 := by omega
  exact ⟨valid, by omega, by omega, by rw [same]⟩

private theorem minus {r : Registers} (valid : RegistersValid r) {n : Nat} (fits : n ≤ r.fp) :
    Offset r.fpAddr (-(n : Int)) ⟨1,r.fp - n⟩ := by
  have hf := valid.2.2
  have base : r.fpAddr.Valid64 :=
    ⟨by change -(2^63 : Int) ≤ 1; decide, by change (1 : Int) < 2^63; decide, hf⟩
  refine ⟨base, ?_, ?_, ?_⟩ <;> simp [Registers.fpAddr] <;> omega

/-- Both pointers must be present. A possible relocatable payload in a
non-stack segment still contributes just its offset to FP. -/
theorem ret_step {m : Store} {r : Registers} {saved back : Address}
    (valid : RegistersValid r) (image : Encoded m r ret) (fp : 2 ≤ r.fp)
    (old : m.read ⟨1,r.fp-2⟩ = some (.relocatable saved))
    (pc : m.read ⟨1,r.fp-1⟩ = some (.relocatable back)) :
    Runs ⟨r,m⟩ ⟨⟨back,r.ap,saved.offset⟩,m⟩ := by
  refine read_only ret_plan valid image
    ⟨.relocatable saved, .relocatable back, .relocatable back⟩
    (some (.relocatable back)) ?_ rfl trivial rfl rfl rfl
  have top := minus valid (n:=1) (by omega)
  exact ⟨_, _, _, minus valid fp, top, old, pc, top, pc⟩

theorem jump_step {m : Store} {r : Registers} {dummy : Value} {delta : CairoVM.Felt}
    (valid : RegistersValid r) (image : Encoded m r jumpRel)
    (fp : 1 ≤ r.fp) (top : m.read ⟨1,r.fp-1⟩ = some dummy)
    (word : m.read (nextPC r 1) = some (.felt delta))
    (fits : (relative r delta).offset < 2^64) :
    Runs ⟨r,m⟩ ⟨⟨relative r delta,r.ap,r.fp⟩,m⟩ := by
  refine read_only jump_plan valid image ⟨dummy, dummy, .felt delta⟩
    (some (.felt delta)) ?_ rfl trivial rfl rfl ⟨delta,rfl,valid.1,fits,rfl⟩
  have hi := (Store.valid_of_read word).1.2.2
  exact ⟨_, _, _, minus valid fp, minus valid fp, top, top,
    ⟨rfl, plus_one valid.1 hi⟩, word⟩

/-- An AP addition that passes the checked machine-word sum cannot wrap
in the field. The immediate is its canonical field representative. -/
theorem ap_offset {r : Registers} {delta : CairoVM.Felt}
    (valid : RegistersValid r) (fits : r.ap + delta.val < 2^64) :
    FieldOffset r.apAddr delta ⟨1,r.ap + delta.val⟩ := by
  have ha := valid.2.1
  have small : 2^64 < feltModulus := by decide
  have base : r.apAddr.Valid64 :=
    ⟨by change -(2^63 : Int) ≤ 1; decide, by change (1 : Int) < 2^63; decide, ha⟩
  have same : (Fin.ofNat feltModulus r.ap + delta).val = r.ap + delta.val := by
    change (r.ap % feltModulus + delta.val) % feltModulus = _
    rw [Nat.mod_eq_of_lt (ha.trans small), Nat.mod_eq_of_lt (fits.trans small)]
  refine ⟨base, ?_, ?_⟩
  · change (Fin.ofNat feltModulus r.ap + delta).val < 2^64
    rw [same]
    exact fits
  · simp only [Registers.apAddr, same]

theorem advance_step {m : Store} {r : Registers} {dummy : Value} {delta : CairoVM.Felt}
    (valid : RegistersValid r) (image : Encoded m r advance)
    (fp : 1 ≤ r.fp) (top : m.read ⟨1,r.fp-1⟩ = some dummy)
    (word : m.read (nextPC r 1) = some (.felt delta))
    (pc : r.pc.offset + 2 < 2^64) (fits : r.ap + delta.val < 2^64) :
    Runs ⟨r,m⟩ ⟨⟨nextPC r 2,r.ap + delta.val,r.fp⟩,m⟩ := by
  refine read_only advance_plan valid image ⟨dummy, dummy, .felt delta⟩
    (some (.felt delta)) ?_ rfl trivial rfl
    ⟨.felt delta, _, rfl, ap_offset valid fits, rfl⟩ ⟨valid.1,pc,rfl⟩
  exact ⟨_, _, _, minus valid fp, minus valid fp, top, top,
    ⟨rfl, plus_one valid.1 (by omega)⟩, word⟩

/-- The branch checks all four 64-bit limbs. Even a pointer at offset
zero is nonzero. Use the canonical felt representation. -/
def isZero : Value → Bool
  | .relocatable _ => false
  | .felt x => x.val % 2^64 == 0 && x.val / 2^64 % 2^64 == 0 &&
      x.val / 2^128 % 2^64 == 0 && x.val / 2^192 % 2^64 == 0

theorem isZero_iff (v : Value) : isZero v = true ↔ v = .felt 0 := by
  cases v with
  | relocatable => simp [isZero]
  | felt x =>
    have small : x.val < 2^256 := x.isLt.trans (by decide)
    simp only [isZero, Bool.and_eq_true, beq_iff_eq, Value.felt.injEq, Fin.ext_iff]
    change _ ↔ x.val = 0
    omega

def branchAp (r : Registers) (inc : Bool) := if inc then r.ap + 1 else r.ap

theorem branch_step {m : Store} {r : Registers} {dummy cond : Value}
    {delta : CairoVM.Felt} {reg : Register} {bits : Fin 65536} {inc : Bool} {a : Address}
    (valid : RegistersValid r) (image : Encoded m r (branch reg bits inc))
    (fp : 1 ≤ r.fp) (top : m.read ⟨1,r.fp-1⟩ = some dummy)
    (dst : Offset (registerAddress r reg) (DecodedInstruction.signedOffset bits) a)
    (test : m.read a = some cond)
    (word : m.read (nextPC r 1) = some (.felt delta))
    (pc : r.pc.offset + 2 < 2^64) (fits : (relative r delta).offset < 2^64)
    (ap : branchAp r inc < 2^64) :
    Runs ⟨r,m⟩ ⟨⟨if isZero cond then nextPC r 2 else relative r delta,
      branchAp r inc, r.fp⟩,m⟩ := by
  refine read_only (branch_plan reg bits inc) valid image ⟨cond,dummy,.felt delta⟩
    none ?_ rfl trivial rfl ?_ ?_
  · have pos : (branch reg bits inc).off2 = 1 := by
      change DecodedInstruction.signedOffset 32769 = 1
      decide
    refine ⟨a, ⟨1,r.fp-1⟩, nextPC r 1, dst, minus valid fp, test, top, ?_, word⟩
    change (branch reg bits inc).off2 = 1 ∧ Offset r.pc (branch reg bits inc).off2 _
    rw [pos]
    exact ⟨rfl, plus_one valid.1 (by omega)⟩
  · cases inc
    · exact rfl
    · exact ⟨rfl, ap⟩
  · by_cases zero : isZero cond = true
    · rw [if_pos zero]
      exact Or.inl ⟨(isZero_iff _).mp zero, valid.1, pc, rfl⟩
    · rw [if_neg zero]
      exact Or.inr ⟨fun h => zero ((isZero_iff _).mpr h), valid.1, fits, rfl⟩

def frame (r : Registers) : Address := ⟨1,r.ap + 1⟩

def afterCall (r : Registers) (delta : CairoVM.Felt) : Registers :=
  ⟨relative r delta, r.ap + 2, r.ap + 2⟩

private def callArgs (r : Registers) (delta : CairoVM.Felt) : Operands :=
  ⟨.relocatable r.fpAddr, .relocatable (nextPC r 2), .felt delta⟩

private theorem stack {r : Registers} (valid : RegistersValid r) : r.apAddr.Valid64 :=
  ⟨by change -(2^63 : Int) ≤ 1; decide, by change (1 : Int) < 2^63; decide, valid.2.1⟩

private theorem at_ap {r : Registers} (valid : RegistersValid r) :
    Offset r.apAddr 0 r.apAddr := by
  refine ⟨stack valid, ?_, ?_, ?_⟩
  · omega
  · simpa [Registers.apAddr] using valid.2.1
  · simp

/-- The assigned runner checks both saved pointers before changing any register. -/
theorem call_assigned {m : Store} {r : Registers} {delta : CairoVM.Felt}
    (valid : RegistersValid r) (image : Encoded m r callRel)
    (word : m.read (nextPC r 1) = some (.felt delta))
    (pc : r.pc.offset + 2 < 2^64) (fits : (relative r delta).offset < 2^64)
    (ap : r.ap + 2 < 2^64)
    (save : m.read r.apAddr = some (.relocatable r.fpAddr))
    (back : m.read (frame r) = some (.relocatable (nextPC r 2))) :
    Runs ⟨r,m⟩ ⟨afterCall r delta,m⟩ := by
  refine read_only call_plan valid image (callArgs r delta) (some (.felt delta))
    ?_ rfl ⟨_, ⟨valid.1,pc,rfl⟩, rfl, rfl⟩ ⟨rfl,ap⟩ ⟨rfl,ap⟩ ⟨delta,rfl,valid.1,fits,rfl⟩
  have bound : r.apAddr.offset + 1 < 2^64 := by simp [Registers.apAddr]; omega
  exact ⟨_, _, _, at_ap valid, plus_one (stack valid) bound, save, back,
    ⟨rfl, plus_one valid.1 (by omega)⟩, word⟩

private theorem fresh {m : Store} {a : Address} {v : Value}
    (absent : m.read a = none) (key : a.Valid64) (value : v.Valid64) :
    ∃ n, m.write a v = .ok n := by
  unfold Store.write
  rw [dif_pos ⟨key,value⟩, absent]
  exact ⟨_,rfl⟩

private theorem bindOk {α β : Type} {x : Except StepError α} {f : α → Except StepError β}
    {a : α} {b : β} (hx : x = .ok a) (hf : f a = .ok b) : (x >>= f) = .ok b := by
  rw [hx]; exact hf

/-- Both saved words must be absent for this specialization. Deduction
writes op0 first. The final read view below is independent of write order. -/
private theorem infer_call {m : Store} {r : Registers} {delta : CairoVM.Felt}
    (valid : RegistersValid r) (word : m.read (nextPC r 1) = some (.felt delta))
    (pc : r.pc.offset + 2 < 2^64) (ap : r.ap + 2 < 2^64)
    (save : m.read r.apAddr = none) (back : m.read (frame r) = none) :
    Execution.Deduction.inferStone m.read r callRel =
      .ok ([(frame r, .relocatable (nextPC r 2)), (r.apAddr, .relocatable r.fpAddr)],
        callArgs r delta, some (.felt delta)) := by
  have bound : r.apAddr.offset + 1 < 2^64 := by simp [Registers.apAddr]; omega
  have hd : dstAddress r callRel = .ok r.apAddr := (offsetAddress_ok_iff ..).mpr (at_ap valid)
  have h0 : op0Address r callRel = .ok (frame r) :=
    (offsetAddress_ok_iff ..).mpr (plus_one (stack valid) bound)
  have h1 : op1Address r callRel (frame r) none = .ok (nextPC r 1) := by
    change offsetAddress r.pc callRel.offOp1Bits = _
    exact (offsetAddress_ok_iff ..).mpr (plus_one valid.1 (by omega))
  have add : r.pc.addUsize (UInt64.ofNat callRel.size) = .ok (nextPC r 2) :=
    (Address.addUsize_ok_iff ..).mpr ⟨valid.1, pc, rfl⟩
  have retAddr : advancePc r callRel = .ok (nextPC r 2) := by
    simp [advancePc, checked, add, Except.mapError]
  refine bindOk hd (bindOk h0 ?_)
  simp only [save,back]
  refine bindOk h1 ?_
  simp only [word]
  refine bindOk (a:=.relocatable (nextPC r 2)) ?_ ?_
  · change ((do
      match ← (advancePc r callRel).map (fun ret => some (.relocatable ret)) with
      | some v => pure v
      | none => throw (StepError.missingCell (frame r))) : Except StepError Value) = _
    rw [retAddr]
    rfl
  · refine bindOk (a:=.felt delta) rfl ?_
    refine bindOk (a:=some (.felt delta)) rfl ?_
    exact bindOk (a:=.relocatable r.fpAddr) rfl rfl

/-- The live runner's CALL installs exactly two new pointers and updates
both stack registers. No existential assumption on successful writes,
no post-store oracle and no change to any unrelated address. -/
theorem call_writes {m : Store} {r : Registers} {delta : CairoVM.Felt}
    (valid : RegistersValid r) (image : Encoded m r callRel)
    (word : m.read (nextPC r 1) = some (.felt delta))
    (pc : r.pc.offset + 2 < 2^64) (fits : (relative r delta).offset < 2^64)
    (ap : r.ap + 2 < 2^64)
    (save : m.read r.apAddr = none) (back : m.read (frame r) = none) :
    ∃ n, Runs ⟨r,m⟩ ⟨afterCall r delta,n⟩ ∧
      (∀ a, n.read a = if r.apAddr = a then some (.relocatable r.fpAddr)
        else if frame r = a then some (.relocatable (nextPC r 2)) else m.read a) ∧
      m.writeMany [(frame r, .relocatable (nextPC r 2)), (r.apAddr, .relocatable r.fpAddr)] =
        .ok n := by
  have addr : (frame r).Valid64 :=
    ⟨by change -(2^63 : Int) ≤ 1; decide, by change (1 : Int) < 2^63; decide,
      by simp [frame]; omega⟩
  have bv : (Value.relocatable (nextPC r 2)).Valid64 :=
    ⟨valid.1.1, valid.1.2.1, pc⟩
  have sv : (Value.relocatable r.fpAddr).Valid64 :=
    ⟨by change -(2^63 : Int) ≤ 1; decide, by change (1 : Int) < 2^63; decide, valid.2.2⟩
  obtain ⟨mid, savedPC⟩ := fresh back addr bv
  have empty : mid.read r.apAddr = none := by
    rw [Store.read_write savedPC, if_neg _, save]
    simp [Registers.apAddr,frame]
  obtain ⟨n, savedFP⟩ := fresh empty (stack valid) sv
  refine ⟨n, ?_, (fun a => ?_), ?_⟩
  · apply dispatch call_plan valid image
    have resolved : Execution.Deduction.resolve m r callRel =
        .ok ⟨n, callArgs r delta, some (.felt delta)⟩ := by
      rw [Execution.Deduction.resolve_eq_infer _ _ (i:=callRel) rfl]
      refine bindOk (infer_call valid word pc ap save back) (bindOk (a:=n) ?_ rfl)
      simp [Store.writeMany, savedPC, savedFP]
    simp only [Execution.Deduction.step, if_pos valid]
    refine bindOk (call_plan.fetched image)
      (bindOk resolved (bindOk (a:=()) ?_ (bindOk (a:=afterCall r delta) ?_ rfl)))
    · exact (assertOpcode_ok_iff ..).mpr ⟨_, ⟨valid.1,pc,rfl⟩, rfl, rfl⟩
    · exact (updateRegisters_ok_iff ..).mpr
        ⟨⟨rfl,ap⟩, ⟨rfl,ap⟩, ⟨delta,rfl,valid.1,fits,rfl⟩⟩
  · rw [Store.read_write savedFP, Store.read_write savedPC]
  · simp [Store.writeMany,savedPC,savedFP]

theorem call_fresh {m : Store} {r : Registers} {delta : CairoVM.Felt}
    (valid : RegistersValid r) (image : Encoded m r callRel)
    (word : m.read (nextPC r 1) = some (.felt delta))
    (pc : r.pc.offset + 2 < 2^64) (fits : (relative r delta).offset < 2^64)
    (ap : r.ap + 2 < 2^64)
    (save : m.read r.apAddr = none) (back : m.read (frame r) = none) :
    ∃ n, Runs ⟨r,m⟩ ⟨afterCall r delta,n⟩ ∧
      ∀ a, n.read a = if r.apAddr = a then some (.relocatable r.fpAddr)
        else if frame r = a then some (.relocatable (nextPC r 2)) else m.read a := by
  obtain ⟨n,runs,reads,_⟩ := call_writes valid image word pc fits ap save back
  exact ⟨n,runs,reads⟩

end CControl
