import lean_control
import lean_assignments
import lean_chunks

/-!
A checked version of the untraced plan loop in src/cpu.c. A table may
start at any PC, including an entry into the middle of a block. It can
contain stale rows. Each accepted row is linked to the actual encoded
instruction. Copies can use previous outputs and share the frame guard.
A hint, a stop, an invalid source or a non-append ends the mixed batch.
-/
namespace CPlan
open CairoVM CairoVM.Execution.Base CChunks
open CControl (Encoded index nextPC)

inductive Source where
  | constant
  | stack (reg : Register) (bits : Fin 65536)

def Source.mode : Source → Op1Addr
  | .constant => .imm
  | .stack .ap _ => .ap
  | .stack .fp _ => .fp

def Source.bits : Source → Fin 65536
  | .constant => 32769
  | .stack _ b => b

def copy (src : Source) : DecodedInstruction :=
  ⟨32768,32767,src.bits,.ap,.fp,src.mode,.default,.regular,.add1,.assertEq,.stone⟩

def kind : Source → StwoInstruction
  | .constant => .assertEqImm
  | .stack _ _ => .assertEq

private theorem copy_valid (src : Source) : (copy src).Valid := by
  have off : (Decode.fieldsOf (copy src)).offsetsOK := by
    constructor
    · intro bad; change (4 : Nat) = 1 at bad; contradiction
    · intro bad; change (4 : Nat) = 2 at bad; contradiction
  refine ⟨?_, Or.inl rfl, ⟨?_, fun _ => rfl⟩, Or.inr (Or.inr (Or.inr rfl)),
    ?_, ?_, ?_, ?_, off⟩
  · cases src with
    | constant => exact Or.inr (Or.inl rfl)
    | stack reg _ =>
      cases reg
      · exact Or.inr (Or.inr (Or.inr rfl))
      · exact Or.inr (Or.inr (Or.inl rfl))
  · change (0 : Nat) < 3; decide
  · change (0 : Nat) < 4; decide
  · rintro (h | h) <;> change (0 : Nat) = _ at h <;> contradiction
  · intro h; change (0 : Nat) = 3 at h; contradiction
  · refine ⟨by change (2 : Nat) < 3; decide, ?_⟩
    intro h; change (4 : Nat) = 1 at h; contradiction

private theorem copy_class (src : Source) : (copy src).classify = some (kind src) := by
  have dummy : (copy src).off1 = -1 := by
    change DecodedInstruction.signedOffset 32767 = -1
    decide
  have op0 : (copy src).op0Register = .fp := rfl
  have ap : (copy src).apUpdate = .add1 := rfl
  have pc : (copy src).pcUpdate = .regular := rfl
  have opcode : (copy src).opcode = .assertEq := rfl
  have stone : (copy src).opcodeExtension = .stone := rfl
  have copyRes : (copy src).res = .op1 := rfl
  rw [DecodedInstruction.classify]
  simp only [dummy, op0, ap, pc, opcode, stone, copyRes]
  cases src with
  | constant =>
    have imm : (copy .constant).off2 = 1 := by
      change DecodedInstruction.signedOffset 32769 = 1
      decide
    rw [imm]
    rfl
  | stack reg bits => cases reg <;> rfl

theorem copy_plan (src : Source) : CControl.Plan (copy src) (kind src) := by
  refine ⟨copy_valid src, copy_class src, rfl, ?_⟩
  cases src with
  | constant => simp [copy, Source.mode]
  | stack reg _ => cases reg <;> simp [copy, Source.mode]

def Source.addr (r : Registers) : Source → Address
  | .constant => nextPC r 1
  | .stack reg bits => index r reg bits

def Source.inBounds (r : Registers) : Source → Bool
  | .constant => true
  | .stack reg bits => decide ((index r reg bits).offset < r.ap)

private theorem input {r : Registers} {src : Source} (valid : RegistersValid r)
    (fp : r.fp ≤ r.ap) (lo : r.ap < 2^63)
    (pc : r.pc.offset + (copy src).size < 2^64)
    (guarded : src.inBounds r = true) (dummy : Value) :
    Op1At r (copy src) dummy (src.addr r) := by
  cases src with
  | constant =>
    change r.pc.offset + 2 < 2^64 at pc
    change DecodedInstruction.signedOffset 32769 = 1 ∧
      Offset r.pc (DecodedInstruction.signedOffset 32769) (nextPC r 1)
    have one : DecodedInstruction.signedOffset 32769 = 1 := by decide
    rw [one]
    have same : ((r.pc.offset : Int) + 1).toNat = r.pc.offset + 1 := by omega
    exact ⟨rfl, valid.1, by omega, by omega, by rw [same]; rfl⟩
  | stack reg bits =>
    have small : (index r reg bits).offset < r.ap := of_decide_eq_true guarded
    have hit := CControl.index_offset lo fp lo small
    cases reg <;> exact hit

def image (s : State) (i : DecodedInstruction) : Bool :=
  match s.memory.read s.regs.pc with
  | some (.felt w) => i.encode == w.val
  | _ => false

theorem encoded {s : State} {i : DecodedInstruction} (ok : image s i = true) :
    Encoded s.memory s.regs i := by
  unfold image at ok
  split at ok
  next w read => exact ⟨w, read, eq_of_beq ok⟩
  next => contradiction

/-- A batch shares this guard. Its preservation justifies hoisting it even
when the next source is a newly appended value. -/
def Ready (s : State) : Prop :=
  RegistersValid s.regs ∧ 0 < s.regs.fp ∧ s.regs.fp ≤ s.regs.ap ∧
  (s.memory.read ⟨1,s.regs.fp-1⟩).isSome = true

instance (s : State) : Decidable (Ready s) := by unfold Ready; infer_instance

def afterCopy (r : Registers) (src : Source) : Registers :=
  ⟨nextPC r (copy src).size,r.ap+1,r.fp⟩

/-- A decoded row is usable if its word matches and the source is in the
committed prefix (or is the exact immediate). A conflicting assignment
cannot change the old state. -/
def appendCell (cap : Nat) (s : State) (src : Source) : Option State :=
  if s.regs.ap < cap ∧ s.regs.pc.offset + (copy src).size < 2^64 ∧
      image s (copy src) = true ∧ src.inBounds s.regs = true then
    match s.memory.read (src.addr s.regs) with
    | none => none
    | some v =>
      match s.memory.write s.regs.apAddr v with
      | .error _ => none
      | .ok n => some ⟨afterCopy s.regs src,n⟩
  else none

theorem append_edge {s t : State} {cap : Nat} {src : Source}
    (small : cap < 2^63) (ready : Ready s) (hit : appendCell cap s src = some t) :
    CAssignments.probe s = some t ∧ Ready t ∧ t.regs = afterCopy s.regs src ∧
      ∃ v, s.memory.read (src.addr s.regs) = some v ∧
        ∀ k, t.memory.read k = if s.regs.apAddr = k then some v else s.memory.read k := by
  unfold appendCell at hit
  split at hit
  next accepted =>
    obtain ⟨ap, pc, cached, guarded⟩ := accepted
    split at hit
    · contradiction
    next v read =>
      split at hit
      · contradiction
      next n write =>
        cases hit
        obtain ⟨valid, nonzero, fp, present⟩ := ready
        have low := ap.trans small
        have next : s.regs.ap + 1 < 2^64 := by omega
        have plan := copy_plan src
        obtain ⟨dummy, top⟩ := Option.isSome_iff_exists.mp present
        have shape : CAssignments.linear s.regs (copy src) :=
          ⟨valid, rfl, rfl, rfl, .inr rfl, pc, next⟩
        have direct := CAssignments.copy_at_ap shape rfl rfl rfl
          (by change DecodedInstruction.signedOffset 32768 = 0; decide) rfl
          (by change DecodedInstruction.signedOffset 32767 = -1; decide)
          nonzero top (input valid fp low pc guarded dummy) read write
        have away : s.regs.apAddr ≠ ⟨1,s.regs.fp - 1⟩ := by
          simp [Registers.apAddr]
          omega
        refine ⟨?_, ?_, rfl, v, read, Store.read_write write⟩
        · simp [CAssignments.probe, plan.fetched (encoded cached), Except.toOption,
            plan.classified]
          exact direct
        · refine ⟨⟨⟨valid.1.1, valid.1.2.1, pc⟩,next,valid.2.2⟩,
            nonzero, fp.trans (Nat.le_succ _), ?_⟩
          change (n.read ⟨1,s.regs.fp - 1⟩).isSome = true
          rw [Store.read_write write, if_neg away]
          exact present
  next => contradiction

/-- The store invariant behind AP ≥ used. No accepted copy can leave
a stale value beyond the new stack prefix. -/
def Fresh (s : State) : Prop :=
  ∀ i, s.regs.ap ≤ i → s.memory.read ⟨1,i⟩ = none

theorem append_fresh {s t : State} {cap : Nat} {src : Source}
    (small : cap < 2^63) (ready : Ready s) (fresh : Fresh s)
    (hit : appendCell cap s src = some t) :
    s.memory.read s.regs.apAddr = none ∧
    (t.memory.read s.regs.apAddr).isSome = true ∧ Fresh t := by
  obtain ⟨_, _, regs, _, _, changed⟩ := append_edge small ready hit
  refine ⟨fresh _ (Nat.le_refl _), ?_, ?_⟩
  · rw [changed, if_pos rfl]; rfl
  · intro i hi
    rw [regs] at hi
    change s.regs.ap + 1 ≤ i at hi
    have away : s.regs.apAddr ≠ ⟨1,i⟩ := by
      simp [Registers.apAddr]
      omega
    rw [changed, if_neg away]
    exact fresh _ (by omega)

structure Branch where
  reg : Register
  bits : Fin 65536
  inc : Bool
  target : Nat

def Branch.insn (b : Branch) := CControl.branch b.reg b.bits b.inc

/-- Recompute the cached target with canonical field addition. The C plan
may cache this equality for the lifetime of its immutable image. -/
def jumpIf (used : Nat) (s : State) (b : Branch) : Option State :=
  let r := s.regs
  let a := index r b.reg b.bits
  if RegistersValid r ∧ 0 < r.fp ∧ r.fp ≤ used ∧ used < 2^63 ∧
      r.ap < 2^63 ∧ r.pc.offset + 2 < 2^64 ∧ a.offset < used ∧
      image s b.insn = true ∧ (s.memory.read ⟨1,r.fp-1⟩).isSome = true then
    match s.memory.read a, s.memory.read (nextPC r 1) with
    | some cond, some (.felt delta) =>
      if b.target = (Felt.add (Felt.ofNat r.pc.offset) delta).val ∧ b.target < 2^64 then
        let pc := if CControl.isZero cond then nextPC r 2 else { r.pc with offset := b.target }
        some ⟨⟨pc, CControl.branchAp r b.inc, r.fp⟩,s.memory⟩
      else none
    | _, _ => none
  else none

theorem branch_edge {s t : State} {used : Nat} {b : Branch}
    (hit : jumpIf used s b = some t) : CControl.Runs s t := by
  unfold jumpIf at hit
  dsimp only at hit
  split at hit
  next guards =>
    obtain ⟨valid, nonzero, fp, cap, low, width, bound, cached, frame⟩ := guards
    obtain ⟨dummy, top⟩ := Option.isSome_iff_exists.mp frame
    split at hit
    next cond delta test word =>
      split at hit
      next q =>
        obtain ⟨target, fits⟩ := q
        rw [← CControl.relative_eq] at target
        rw [target] at fits hit
        cases hit
        have ap : CControl.branchAp s.regs b.inc < 2^64 := by
          unfold CControl.branchAp
          split <;> omega
        exact CControl.branch_step (reg:=b.reg) (bits:=b.bits) (inc:=b.inc)
          valid (encoded cached) nonzero top (CControl.index_offset low fp cap bound)
          test word width fits ap
      next => contradiction
    next => contradiction
  next => contradiction

/-- The table carries the rows of interest. All other instructions use the
ordinary path, as do invalid entries and successful guarded hints. -/
inductive Op where
  | copy (src : Source)
  | arithmetic
  | branch (b : Branch)
  | other

structure Table where
  cap : Nat
  small : cap < 2^63
  used : State → Nat
  count : Nat
  bounds : Nat → Nat
  row : Nat → Op

def blocked (q : Table) (s : State) : Bool :=
  let pc := s.regs.pc
  decide (pc.segment ≠ 0 ∨ pc.offset ≥ q.count ∨ q.bounds pc.offset ≠ q.bounds (pc.offset+1))

/-- OP_BUMP and OP_ARITH are both forward assignments to a fresh AP
slot. Use typed addition or multiplication as the specification of
their result helpers. The pointer path may decline earlier in C. -/
def arithmetic (q : Table) (s : State) : Option State :=
  match fetch s.memory s.regs with
  | .error _ => none
  | .ok i =>
    if s.regs.ap < q.cap ∧ s.regs.pc.offset + i.size ≤ q.count ∧
        i.classify.isSome = true ∧ i.opcode = .assertEq ∧
        i.dstRegister = .ap ∧ i.off0 = 0 ∧ i.apUpdate = .add1 ∧
        (i.res = .add ∨ i.res = .mul) then CAssignments.direct s i
    else none

private theorem direct_write {s t : State} {i : DecodedInstruction}
    (valid : RegistersValid s.regs) (dst : i.dstRegister = .ap) (off : i.off0 = 0)
    (hit : CAssignments.direct s i = some t) :
    t.regs = CAssignments.advance s.regs i ∧
      ∃ v, s.memory.write s.regs.apAddr v = .ok t.memory := by
  have bind_some {α β : Type} (x : Option α) (f : α → Option β) (v : β) :
      (x >>= f) = some v ↔ ∃ y, x = some y ∧ f y = some v := by
    cases x <;> simp
  have ok_some {α : Type} (x : Except StepError α) (v : α) :
      x.toOption = some v ↔ x = .ok v := by
    cases x <;> simp [Except.toOption]
  have addr : dstAddress s.regs i = .ok s.regs.apAddr := by
    rw [dstAddress, dst, offsetAddress_ok_iff]
    change Offset s.regs.apAddr i.off0 _
    rw [off]
    have base : s.regs.apAddr.Valid64 :=
      ⟨by change -(2^63 : Int) ≤ 1; decide, by change (1 : Int) < 2^63; decide, valid.2.1⟩
    refine ⟨base, ?_, ?_, ?_⟩
    · omega
    · simpa [Registers.apAddr] using valid.2.1
    · simp
  unfold CAssignments.direct at hit
  split at hit
  · simp only [bind_some, ok_some] at hit
    obtain ⟨ad, hd, _, _, _, _, _, _, _, _, _, _, z, _, _, write, eq⟩ := hit
    cases eq
    rw [addr] at hd
    cases hd
    exact ⟨rfl, z, write⟩
  · contradiction

theorem arithmetic_edge {q : Table} {s t : State} (ready : Ready s)
    (hit : arithmetic q s = some t) :
    CAssignments.probe s = some t ∧ Ready t ∧ t.regs.ap = s.regs.ap + 1 ∧
      (Fresh s → Fresh t) := by
  unfold arithmetic at hit
  split at hit
  · contradiction
  next i fetched =>
    split at hit
    next guard =>
      obtain ⟨_, _, cls, _, dst, off, inc, _⟩ := guard
      have probe : CAssignments.probe s = some t := by
        simp [CAssignments.probe, fetched, cls, Except.toOption]
        exact hit
      obtain ⟨extend, _, edge⟩ := Execution.Dispatch.step_base_sound
        (CAssignments.probe_dispatch probe)
      obtain ⟨regs, _, write⟩ := direct_write ready.1 dst off hit
      have fp : t.regs.fp = s.regs.fp := by rw [regs]; rfl
      have ap : t.regs.ap = s.regs.ap + 1 := by rw [regs]; simp [CAssignments.advance, inc]
      obtain ⟨_, pos, le, present⟩ := ready
      obtain ⟨v, old⟩ := Option.isSome_iff_exists.mp present
      refine ⟨probe, ⟨transition_registers_valid edge, ?_, ?_, ?_⟩, ap, ?_⟩
      · rw [fp]; exact pos
      · rw [fp,ap]; exact le.trans (Nat.le_succ _)
      · rw [fp, extend old]; rfl
      · intro fresh j beyond
        rw [ap] at beyond
        have away : s.regs.apAddr ≠ ⟨1,j⟩ := by
          simp [Registers.apAddr]
          omega
        rw [Store.read_write write, if_neg away]
        exact fresh _ (by omega)
    next => contradiction

def appendStep (q : Table) (s : State) : Option State :=
  match q.row s.regs.pc.offset with
  | .copy src =>
    if s.regs.pc.offset + (copy src).size ≤ q.count then appendCell q.cap s src else none
  | .arithmetic => arithmetic q s
  | _ => none

private theorem appendStep_edge {q : Table} {s t : State} (ready : Ready s)
    (hit : appendStep q s = some t) :
    CAssignments.probe s = some t ∧ Ready t ∧ t.regs.ap = s.regs.ap + 1 ∧
      (Fresh s → Fresh t) := by
  unfold appendStep at hit
  split at hit
  · split at hit
    · obtain ⟨probe, frame, regs, _⟩ := append_edge q.small ready hit
      exact ⟨probe, frame, by rw [regs]; rfl, fun fresh =>
        (append_fresh q.small ready fresh hit).2.2⟩
    · contradiction
  · exact arithmetic_edge ready hit
  · contradiction

def branchStep (q : Table) (s : State) : Option State :=
  match q.row s.regs.pc.offset with
  | .branch b =>
    if s.regs.pc.offset + 2 ≤ q.count then jumpIf (q.used s) s b else none
  | _ => none

/-- The entry guard is evaluated once for an append batch. The budget cut
uses a subtraction first, avoiding the overflowing sum AP + budget. -/
def run (q : Table) (stop : Address) (fuel : Nat) (s : State) : Batch :=
  match q.row s.regs.pc.offset with
  | .branch _ => collect (branchStep q) stop (blocked q) (min fuel 1) s
  | _ =>
    if Ready s ∧ s.regs.fp ≤ q.used s ∧ q.used s ≤ s.regs.ap then
      collect (appendStep q) stop (blocked q) (min fuel (q.cap - s.regs.ap)) s
    else ⟨[],s⟩

theorem blocked_empty {q : Table} {s : State} {stop : Address}
    (cut : s.regs.pc = stop ∨ blocked q s = true) (fuel : Nat) :
    run q stop fuel s = ⟨[],s⟩ := by
  have zero (probe : Probe) (n : Nat) :
      collect probe stop (blocked q) n s = ⟨[],s⟩ := by
    cases n
    · rfl
    · rw [collect, if_pos cut]
  unfold run
  split
  · exact zero ..
  · split
    · exact zero ..
    · rfl

/-- Preserve entry invariants for an arbitrary-length dependent mixed append run.
Bounds and the complete prefix use the same initial and terminal stores. -/
theorem appends {q : Table} {s : State} (bs : CAssignments.Bindings)
    (p : ExecutionProfile) (stop : Address) (n : Nat) (ready : Ready s) :
    let b := collect (appendStep q) stop (blocked q) n s
    b.rows.length ≤ n ∧ Ready b.last ∧ b.last.regs.ap = s.regs.ap + b.rows.length ∧
    (Fresh s → Fresh b.last) ∧
    Segment (Execution.Dispatch.registeredStep bs p) stop (blocked q) s b.rows b.last := by
  induction n generalizing s with
  | zero => exact ⟨Nat.le_refl _, ready, rfl, id, .done⟩
  | succ n ih =>
    by_cases done : s.regs.pc = stop ∨ blocked q s = true
    · simp only [collect, if_pos done]
      exact ⟨Nat.zero_le _, ready, rfl, id, .done⟩
    obtain ⟨live, clear⟩ := not_or.mp done
    cases eq : appendStep q s with
    | none =>
      simp only [collect, if_neg done, eq]
      exact ⟨Nat.zero_le _, ready, rfl, id, .done⟩
    | some t =>
      obtain ⟨edge, next, regs, first⟩ := appendStep_edge ready eq
      obtain ⟨len, final, count, tail, seg⟩ := ih next
      simp only [collect, if_neg done, eq, List.length_cons]
      refine ⟨Nat.succ_le_succ len, final, ?_, fun h => tail (first h), .next live (Bool.eq_false_iff.mpr clear)
        (CAssignments.probe_registered edge) seg⟩
      rw [count, regs]
      omega

theorem run_valid (q : Table) (bs : CAssignments.Bindings)
    (p : ExecutionProfile) (stop : Address) :
    Valid (run q stop) (Execution.Dispatch.registeredStep bs p) stop (blocked q) := by
  intro n s
  unfold run
  split
  · have good : Refines (branchStep q) (Execution.Dispatch.registeredStep bs p) (blocked q) := by
      intro input output _ hit
      unfold branchStep at hit
      split at hit
      · split at hit
        · exact (branch_edge hit).registered bs p
        · contradiction
      · contradiction
    obtain ⟨len, seg⟩ := collect_valid (target:=stop) good (min n 1) s
    exact ⟨len.trans (Nat.min_le_left ..), seg⟩
  · split
    next guard =>
      obtain ⟨len, _, _, _, seg⟩ := appends (q:=q) bs p stop (min n (q.cap - s.regs.ap)) guard.1
      exact ⟨len.trans (Nat.min_le_left ..), seg⟩
    next => exact ⟨Nat.zero_le _, .done⟩

/-- A boundary may run any callback and scalar step, including a failure.
The scheduler attempts that original tick exactly once when reached.
The result includes every pre-step row, terminal registers, memory and
the exact stop, exhaustion or failure reason. -/
theorem run_eq (q : Table) (bs : CAssignments.Bindings) (p : ExecutionProfile)
    (stop : Address) (tick : Tick)
    (clear : ∀ s, blocked q s = false → tick s = Execution.Dispatch.registeredStep bs p s)
    (fuel : Nat) (s : State) :
    hybrid (run q stop) tick stop fuel fuel s = scalar tick stop fuel s :=
  hybrid_eq ((run_valid q bs p stop).lift clear) fuel fuel (Nat.le_refl _) s

theorem first_error {s t : State} {rows : List Registers} {err : StepError}
    (q : Table) (bs : CAssignments.Bindings) (p : ExecutionProfile)
    (stop : Address) (tick : Tick)
    (clear : ∀ s, blocked q s = false → tick s = Execution.Dispatch.registeredStep bs p s)
    (seg : Segment tick stop (blocked q) s rows t)
    (live : t.regs.pc ≠ stop) (bad : tick t = .error err) {fuel : Nat}
    (fits : rows.length < fuel) :
    hybrid (run q stop) tick stop fuel fuel s = ⟨rows,t,.failed err⟩ := by
  rw [run_eq q bs p stop tick clear, scalar_prefix seg fits.le]
  cases h : fuel - rows.length with
  | zero => omega
  | succ n => simp [scalar, live, bad, prepend]

end CPlan
