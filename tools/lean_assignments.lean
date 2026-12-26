import CairoVM.Execution.Dispatch

/-!
Guarded assignment shortcuts checked against the strict v4 reference.
The raw op0 read always precedes op1 address formation. No address
disjointness is assumed. Writes must pass the Store's consistency check.
-/
namespace CAssignments
open CairoVM CairoVM.Execution.Base
open CairoVM.Execution.Deduction (resolve inferStone)

private theorem bindOk {α β : Type} {x : Except StepError α} {f : α → Except StepError β}
    {a : α} {b : β} (hx : x = .ok a) (hf : f a = .ok b) : (x >>= f) = .ok b := by
  rw [hx]; exact hf

private theorem resolve_one {m n : Store} {r : Registers} {i : DecodedInstruction}
    {a : Address} {v x y z : Value} (stone : i.opcodeExtension = .stone)
    (written : m.write a v = .ok n)
    (inferred : inferStone m.read r i = .ok ([(a, v)], ⟨z, x, y⟩, some z)) :
    resolve m r i = .ok ⟨n, ⟨z, x, y⟩, some z⟩ := by
  rw [Execution.Deduction.resolve_eq_infer _ _ stone]
  refine bindOk inferred (bindOk (a:=n) ?_ rfl)
  change m.writeMany [(a, v)] = .ok n
  simp [Store.writeMany, written]

theorem resolve_dst {m n : Store} {r : Registers} {i : DecodedInstruction}
    {ad a0 a1 : Address} {x y z : Value}
    (stone : i.opcodeExtension = .stone) (opcode : i.opcode = .assertEq)
    (hd : dstAddress r i = .ok ad) (h0 : op0Address r i = .ok a0)
    (hx : m.read a0 = some x) (h1 : op1Address r i a0 (some x) = .ok a1)
    (hy : m.read a1 = some y) (computed : result i x y = .ok (some z))
    (absent : m.read ad = none) (written : m.write ad z = .ok n) :
    resolve m r i = .ok ⟨n, ⟨z, x, y⟩, some z⟩ := by
  apply resolve_one stone written
  refine bindOk hd ?_
  refine bindOk h0 ?_
  simp only [hx, absent]
  refine bindOk h1 ?_
  simp only [hy]
  refine bindOk (a:=x) rfl ?_
  refine bindOk (a:=y) rfl ?_
  refine bindOk computed ?_
  refine bindOk (a:=z) ?_ rfl
  cases i
  simp only at opcode
  subst_vars
  rfl

theorem resolve_target {m n : Store} {r : Registers} {i : DecodedInstruction}
    {ad a0 a1 : Address} {x y z : Value}
    (stone : i.opcodeExtension = .stone) (opcode : i.opcode = .assertEq)
    (hd : dstAddress r i = .ok ad) (h0 : op0Address r i = .ok a0)
    (hx : m.read a0 = some x) (h1 : op1Address r i a0 (some x) = .ok a1)
    (hy : m.read a1 = some y) (computed : result i x y = .ok (some z))
    (written : m.write ad z = .ok n) :
    resolve m r i = .ok ⟨n, ⟨z, x, y⟩, some z⟩ := by
  cases old : m.read ad with
  | none => exact resolve_dst stone opcode hd h0 hx h1 hy computed old written
  | some w =>
    have eq := Store.write_extends written old
    rw [Store.read_write written, if_pos rfl] at eq
    cases eq
    rw [Store.write_same old] at written
    cases written
    apply Execution.Deduction.resolve_assigned stone _ computed
    simp [readOperands, readCell, hd, h0, hx, h1, hy, old, bind, Except.bind,
          pure, Except.pure]

def advance (r : Registers) (i : DecodedInstruction) : Registers :=
  ⟨{ r.pc with offset := r.pc.offset + i.size },
   if i.apUpdate = .add1 then r.ap + 1 else r.ap, r.fp⟩

theorem linear_step {m n : Store} {r : Registers} {i : DecodedInstruction}
    {x y z : Value} {p : ExecutionProfile}
    (valid : RegistersValid r) (fetched : fetch m r = .ok i)
    (opcode : i.opcode = .assertEq) (linear : i.pcUpdate = .regular)
    (increment : i.apUpdate = .regular ∨ i.apUpdate = .add1)
    (pc : r.pc.offset + i.size < 2^64) (ap : (advance r i).ap < 2^64)
    (resolved : resolve m r i = .ok ⟨n, ⟨z, x, y⟩, some z⟩) :
    Execution.Deduction.step p ⟨r, m⟩ = .ok ⟨advance r i, n⟩ := by
  simp only [Execution.Deduction.step, if_pos valid]
  refine bindOk fetched (bindOk resolved (bindOk (a:=()) ?_ (bindOk (a:=advance r i) ?_ rfl)))
  · exact (assertOpcode_ok_iff ..).mpr (by simp [Asserts, opcode])
  · apply (updateRegisters_ok_iff ..).mpr
    refine ⟨?_, ?_, ?_⟩
    · simp [FpRule, DecodedInstruction.fpUpdate, opcode, advance]
    · rcases increment with hi | hi <;> simp [ApRule, hi, advance] at ap ⊢
      exact ap
    · simp only [PcRule, linear]
      exact ⟨valid.1, pc, rfl⟩

/-- Recover a missing op1 from dst. For an inverse require the forward
equation too, including the validity checks on relocatable arithmetic. -/
theorem resolve_right {m n : Store} {r : Registers} {i : DecodedInstruction}
    {ad a0 a1 : Address} {x y z : Value}
    (stone : i.opcodeExtension = .stone) (opcode : i.opcode = .assertEq)
    (hd : dstAddress r i = .ok ad) (h0 : op0Address r i = .ok a0)
    (hx : m.read a0 = some x) (h1 : op1Address r i a0 (some x) = .ok a1)
    (hy : m.read a1 = none) (hz : m.read ad = some z)
    (inverse : (i.res = .op1 ∧ z = y) ∨ (i.res = .add ∧ z.sub x = .ok y) ∨
      (i.res = .mul ∧ Execution.Deduction.quotient z x = some y))
    (computed : result i x y = .ok (some z)) (written : m.write a1 y = .ok n) :
    resolve m r i = .ok ⟨n, ⟨z, x, y⟩, some z⟩ := by
  apply resolve_one stone written
  refine bindOk hd ?_
  refine bindOk h0 ?_
  simp only [hx, hz]
  refine bindOk h1 ?_
  simp only [hy]
  refine bindOk (a:=x) rfl ?_
  refine bindOk (a:=y) ?_ ?_
  · change ((do
      match ← (Except.ok (match i.opcode, i.res, some z with
        | .assertEq, .op1, d => d
        | .assertEq, .add, some d => (d.sub x).toOption
        | .assertEq, .mul, some d => Execution.Deduction.quotient d x
        | _, _, _ => none)) with
      | some v => pure v
      | none => throw (StepError.missingCell a1)) : Except StepError Value) = .ok y
    rcases inverse with ⟨op, rfl⟩ | ⟨op, sub⟩ | ⟨op, q⟩
    · rw [opcode, op]; rfl
    · rw [opcode, op]; simp [sub, Except.toOption, bind, Except.bind, pure, Except.pure]
    · rw [opcode, op]; simp [q, bind, Except.bind, pure, Except.pure]
  · exact bindOk computed (bindOk (a:=z) rfl rfl)

/-- Both placements are covered, with the left inverse preserving the
typed subtraction error policy of operand deduction. -/
theorem resolve_left {m n : Store} {r : Registers} {i : DecodedInstruction}
    {ad a0 a1 : Address} {x y z : Value}
    (stone : i.opcodeExtension = .stone) (opcode : i.opcode = .assertEq)
    (hd : dstAddress r i = .ok ad) (h0 : op0Address r i = .ok a0)
    (hx : m.read a0 = none) (h1 : op1Address r i a0 none = .ok a1)
    (hy : m.read a1 = some y) (hz : m.read ad = some z)
    (inverse : (i.res = .add ∧ z.sub y = .ok x) ∨
      (i.res = .mul ∧ Execution.Deduction.quotient z y = some x))
    (computed : result i x y = .ok (some z)) (written : m.write a0 x = .ok n) :
    resolve m r i = .ok ⟨n, ⟨z, x, y⟩, some z⟩ := by
  apply resolve_one stone written
  refine bindOk hd ?_
  refine bindOk h0 ?_
  simp only [hx, hz]
  refine bindOk h1 ?_
  simp only [hy]
  refine bindOk (a:=x) ?_ ?_
  · cases i with
    | mk _ _ _ _ _ _ flag _ _ op _ =>
      simp only at opcode
      subst op
      rcases inverse with ⟨add, sub⟩ | ⟨mul, q⟩
      · cases flag <;> simp [DecodedInstruction.res] at add
        · split at add <;> contradiction
        · change ((do
            match ← (checked (z.sub y)).map some with
            | some v => pure v
            | none => throw (StepError.missingCell a0)) : Except StepError Value) = .ok x
          rw [sub]
          rfl
      · cases flag <;> simp [DecodedInstruction.res] at mul
        · split at mul <;> contradiction
        · change ((do
            match ← Except.ok (Execution.Deduction.quotient z y) with
            | some v => pure v
            | none => throw (StepError.missingCell a0)) : Except StepError Value) = .ok x
          rw [q]
          rfl
  · exact bindOk (a:=y) rfl (bindOk computed (bindOk (a:=z) rfl rfl))

private theorem bind_some {α β : Type} (m : Option α) (f : α → Option β) (v : β) :
    (m >>= f) = some v ↔ ∃ x, m = some x ∧ f x = some v := by
  cases m <;> simp

private theorem ok_some {α : Type} (m : Except StepError α) (v : α) :
    m.toOption = some v ↔ m = .ok v := by
  cases m <;> simp [Except.toOption]

def linear (r : Registers) (i : DecodedInstruction) : Prop :=
  RegistersValid r ∧ i.opcodeExtension = .stone ∧ i.opcode = .assertEq ∧
    i.pcUpdate = .regular ∧ (i.apUpdate = .regular ∨ i.apUpdate = .add1) ∧
    r.pc.offset + i.size < 2^64 ∧ (advance r i).ap < 2^64

instance (r : Registers) (i : DecodedInstruction) : Decidable (linear r i) := by
  unfold linear
  infer_instance

/-- Fast forward assignment, including read-only assertions when dst
is present and equal. Undefined arithmetic and all other misses decline. -/
def direct (s : MachineState Store) (i : DecodedInstruction) : Option (MachineState Store) :=
  if linear s.regs i then do
    let ad ← (dstAddress s.regs i).toOption
    let a0 ← (op0Address s.regs i).toOption
    let x ← s.memory.read a0
    let a1 ← (op1Address s.regs i a0 (some x)).toOption
    let y ← s.memory.read a1
    let z ← (← (result i x y).toOption)
    let next ← (s.memory.write ad z).toOption
    return ⟨advance s.regs i, next⟩
  else none

theorem direct_sound {s t : MachineState Store} {i : DecodedInstruction} {p : ExecutionProfile}
    (fetched : fetch s.memory s.regs = .ok i) (ok : direct s i = some t) :
    Execution.Deduction.step p s = .ok t := by
  unfold direct at ok
  split at ok
  next good =>
    obtain ⟨valid, stone, opcode, straight, delta, pc, ap⟩ := good
    simp only [bind_some, ok_some] at ok
    obtain ⟨ad, hd, a0, h0, x, hx, a1, h1, y, hy, res, computed, z, hz, n, written, eq⟩ := ok
    cases hz
    cases eq
    exact linear_step valid fetched opcode straight delta pc ap
      (resolve_target stone opcode hd h0 hx h1 hy computed written)
  next => contradiction

/-- Operand resolution cannot request an externally deduced value if
both inputs are present. Even for an indirect load the raw source exists. -/
theorem direct_ready {s t : MachineState Store} {i : DecodedInstruction}
    (ok : direct s i = some t) :
    linear s.regs i ∧ ∀ a, Execution.Dispatch.indirectOperand s i = some a →
      (s.memory.read a).isSome = true := by
  unfold direct at ok
  split at ok
  next good =>
    simp only [bind_some, ok_some] at ok
    obtain ⟨_, _, a0, h0, x, hx, a1, h1, y, hy, _⟩ := ok
    refine ⟨good, ?_⟩
    intro a found
    by_cases indirect : i.op1Addr = .op0
    · simp [Execution.Dispatch.indirectOperand, indirect, h0, hx, h1,
        Except.toOption, guard] at found
      subst a
      simp [hy]
    · simp [Execution.Dispatch.indirectOperand, guard, indirect] at found; contradiction
  next => contradiction

/-- The old frame-pointer dummy cell is needed even for a copy.
The immediate case additionally requires its exact +1 displacement. -/
theorem copy_at_ap {m n : Store} {r : Registers} {i : DecodedInstruction}
    {src : Address} {dummy y : Value}
    (shape : linear r i) (copy : i.res = .op1) (inc : i.apUpdate = .add1)
    (dst : i.dstRegister = .ap) (dz : i.off0 = 0)
    (base : i.op0Register = .fp) (minus : i.off1 = -1)
    (nonzero : 0 < r.fp) (ready : m.read ⟨1, r.fp - 1⟩ = some dummy)
    (source : Op1At r i dummy src) (input : m.read src = some y)
    (write : m.write r.apAddr y = .ok n) :
    direct ⟨r, m⟩ i =
      some ⟨⟨{r.pc with offset := r.pc.offset + i.size}, r.ap + 1, r.fp⟩, n⟩ := by
  have valid := shape.1
  have hd : dstAddress r i = .ok r.apAddr := by
    rw [dstAddress, dst, offsetAddress_ok_iff]
    change Offset r.apAddr i.off0 r.apAddr
    rw [dz]
    refine ⟨⟨by change -(2^63 : Int) ≤ 1; decide, by change (1 : Int) < 2^63; decide, valid.2.1⟩, ?_, ?_, ?_⟩
    · simp
    · simpa using valid.2.1
    · simp
  have h0 : op0Address r i = .ok ⟨1, r.fp - 1⟩ := by
    rw [op0Address, base, offsetAddress_ok_iff]
    change Offset r.fpAddr i.off1 _
    rw [minus]
    have hfp := valid.2.2
    refine ⟨⟨by change -(2^63 : Int) ≤ 1; decide, by change (1 : Int) < 2^63; decide, hfp⟩, ?_, ?_, ?_⟩
    · simp only [Registers.fpAddr]; omega
    · simp only [Registers.fpAddr]; omega
    · simp only [Registers.fpAddr, Address.mk.injEq]; exact ⟨trivial, by omega⟩
  have h1 : op1Address r i ⟨1, r.fp - 1⟩ (some dummy) = .ok src := by
    cases kind : i.op1Addr <;>
      simp only [op1Address, kind, Op1At, offsetAddress_ok_iff, DecodedInstruction.off2]
        at source ⊢
    · obtain ⟨ptr, rfl, pos⟩ := source
      exact (offsetAddress_ok_iff ..).mpr pos
    · rw [if_pos source.1]; exact (offsetAddress_ok_iff ..).mpr source.2
    · exact source
    · exact source
  simp [direct, shape, hd, h0, ready, h1, input, result, copy, write,
        advance, inc, Except.toOption]

/-- A confirmed indirect pointer and signed offset suffice. This covers
relocatable payloads and a destination equal to either input. -/
theorem indirect_copy {m n : Store} {r : Registers} {i : DecodedInstruction}
    {ad a0 base src : Address} {y : Value}
    (shape : linear r i) (copy : i.res = .op1) (indirect : i.op1Addr = .op0)
    (hd : dstAddress r i = .ok ad) (h0 : op0Address r i = .ok a0)
    (ptr : m.read a0 = some (.relocatable base)) (offset : Offset base i.off2 src)
    (input : m.read src = some y) (write : m.write ad y = .ok n) :
    direct ⟨r,m⟩ i = some ⟨advance r i, n⟩ := by
  have h1 : op1Address r i a0 (some (.relocatable base)) = .ok src := by
    rw [op1Address, indirect]
    exact (offsetAddress_ok_iff ..).mpr offset
  simp [direct, shape, hd, h0, ptr, h1, input, result, copy, write, Except.toOption]

/-- The fast helper only subtracts same-kind values. In particular a
pointer minus a felt is left to the full typed dispatcher. Its only
multiplicative inverse is 0 / x for a nonzero felt x. -/
def recover (op : Res) (dst known : Value) : Option Value :=
  match dst, known with
  | .felt d, .felt k =>
    if op = .add then some (.felt (Felt.sub d k))
    else if op = .mul ∧ d = 0 ∧ k ≠ 0 then some dst else none
  | .relocatable _, .relocatable _ =>
    if op = .add then (dst.sub known).toOption else none
  | _, _ => none

private def inverseWrite (m : Store) (i : DecodedInstruction) (a0 a1 : Address)
    (x y : Option Value) (z : Value) : Option Store :=
  match x, y with
  | none, some y => do
    let val ← recover i.res z y
    (m.write a0 val).toOption
  | some x, none =>
    if i.op1Addr = .imm then none else
    if i.res = .op1 then (m.write a1 z).toOption else do
      let val ← recover i.res z x
      (m.write a1 val).toOption
  | _, _ => none

/-- One missing operand. An indirect inverse is only admissible **after**
registered builtin deduction, which may independently constrain its value.
Never fill a missing immediate by this shortcut. -/
def inverse (s : MachineState Store) (i : DecodedInstruction) : Option (MachineState Store) :=
  if linear s.regs i then do
    let ad ← (dstAddress s.regs i).toOption
    let a0 ← (op0Address s.regs i).toOption
    let a1 ← (op1Address s.regs i a0 (s.memory.read a0)).toOption
    let z ← s.memory.read ad
    let next ← inverseWrite s.memory i a0 a1 (s.memory.read a0) (s.memory.read a1) z
    return ⟨advance s.regs i, next⟩
  else none

private theorem plus_comm (x y : Value) : x.add y = y.add x := by
  cases x with
  | relocatable => cases y <;> rfl
  | felt x =>
    cases y with
    | relocatable => rfl
    | felt y =>
      have eq : Felt.add x y = Felt.add y x := by
        change Felt.toZMod (Felt.add x y) = Felt.toZMod (Felt.add y x)
        rw [Felt.toZMod_add,Felt.toZMod_add,add_comm]
      simp only [Value.add,eq]

private theorem times_comm (x y : Value) : x.mul y = y.mul x := by
  cases x with
  | relocatable => cases y <;> rfl
  | felt x =>
    cases y with
    | relocatable => rfl
    | felt y =>
      have eq : Felt.mul x y = Felt.mul y x := by
        change Felt.toZMod (Felt.mul x y) = Felt.toZMod (Felt.mul y x)
        rw [Felt.toZMod_mul,Felt.toZMod_mul,mul_comm]
      simp only [Value.mul,eq]

theorem recover_iff {op : Res} {z x y : Value} :
    recover op z x = some y ↔
      (op = .add ∧ z.sub x = .ok y ∧
        ((∃ a b, z = .felt a ∧ x = .felt b) ∨
         (∃ a b, z = .relocatable a ∧ x = .relocatable b))) ∨
      (op = .mul ∧ z = .felt 0 ∧ y = .felt 0 ∧ ∃ b, x = .felt b ∧ b ≠ 0) := by
  cases z with
  | felt d =>
    cases x with
    | felt k =>
      cases op <;> by_cases zero : d = 0 <;> by_cases nz : k = 0 <;>
        simp [recover, Value.sub, zero, nz, eq_comm]
    | relocatable => simp [recover]
  | relocatable d =>
    cases x with
    | felt => simp [recover]
    | relocatable k =>
      have opt : ((Value.relocatable d).sub (.relocatable k)).toOption = some y ↔
          (Value.relocatable d).sub (.relocatable k) = .ok y := by
        cases (Value.relocatable d).sub (.relocatable k) <;> simp [Except.toOption]
      by_cases h : op = .add <;> simp [recover,h,opt]

/-- A successful inverse yields exactly the missing operand selected by
the reference deduction, and restores the forward equation in either
order. 0/0 has no outcome even though witnesses for 0·x = 0 exist. -/
theorem recover_sound {i : DecodedInstruction} {z x y : Value}
    (ok : recover i.res z x = some y) :
    ((i.res = .add ∧ z.sub x = .ok y) ∨
      (i.res = .mul ∧ Execution.Deduction.quotient z x = some y)) ∧
    result i y x = .ok (some z) ∧ result i x y = .ok (some z) := by
  rcases recover_iff.mp ok with ⟨add, sub, _⟩ | ⟨mul, rfl, rfl, b, rfl, nz⟩
  · have lhs := Execution.Deduction.subtract_sound sub
    have rhs := (plus_comm x y).trans lhs
    refine ⟨.inl ⟨add,sub⟩,?_⟩
    simp [result, add, lhs, rhs, checked, Except.map, Except.mapError]
  · have zero : Felt.toZMod 0 = 0 := rfl
    have div : Felt.div? 0 b = some 0 :=
      Felt.div?_eq_some_iff.mpr ⟨nz, by rw [zero, zero_div]⟩
    have q : Execution.Deduction.quotient (.felt 0) (.felt b) = some (.felt 0) := by
      simp [Execution.Deduction.quotient,div]
    have lhs := Execution.Deduction.quotient_sound q
    have rhs := (times_comm (.felt b) (.felt 0)).trans lhs
    refine ⟨.inr ⟨mul,q⟩,?_⟩
    simp [result, mul, lhs, rhs, checked, Except.map, Except.mapError]

theorem inverse_sound {s t : MachineState Store} {i : DecodedInstruction} {p : ExecutionProfile}
    (fetched : fetch s.memory s.regs = .ok i) (ok : inverse s i = some t) :
    Execution.Deduction.step p s = .ok t := by
  unfold inverse at ok
  split at ok
  next good =>
    obtain ⟨valid, stone, opcode, straight, delta, pc, ap⟩ := good
    simp only [bind_some, ok_some] at ok
    obtain ⟨ad, hd, a0, h0, a1, h1, z, hz, n, chosen, eq⟩ := ok
    cases eq
    unfold inverseWrite at chosen
    split at chosen
    next y hx hy =>
      rw [hx] at h1
      simp only [bind_some, ok_some] at chosen
      obtain ⟨v,found,write⟩ := chosen
      obtain ⟨inverse,forward,_⟩ := recover_sound found
      exact linear_step valid fetched opcode straight delta pc ap
        (resolve_left stone opcode hd h0 hx h1 hy hz inverse forward write)
    next x hx hy =>
      rw [hx] at h1
      split at chosen
      · contradiction
      split at chosen
      next copy =>
        exact linear_step valid fetched opcode straight delta pc ap
          (resolve_right stone opcode hd h0 hx h1 hy hz (.inl ⟨copy,rfl⟩)
            (by simp [result, copy]) ((ok_some ..).mp chosen))
      next =>
        simp only [bind_some, ok_some] at chosen
        obtain ⟨v,found,write⟩ := chosen
        obtain ⟨inverse,_,forward⟩ := recover_sound found
        exact linear_step valid fetched opcode straight delta pc ap
          (resolve_right stone opcode hd h0 hx h1 hy hz (.inr inverse) forward write)
    next => contradiction
  next => contradiction

abbrev State := MachineState Store
abbrev Bindings := State → List Builtin.Binding

/-- Strict dispatch checks the fetched word, including the dedicated-opcode
restriction. A predecoder may supply `i` if the same fetch is guaranteed. -/
def probe (s : State) : Option State := do
  let i ← (fetch s.memory s.regs).toOption
  if i.classify.isSome then direct s i else none

private theorem probe_ok {s t : State} (ok : probe s = some t) :
    ∃ i, fetch s.memory s.regs = .ok i ∧ i.classify.isSome = true ∧ direct s i = some t := by
  simp only [probe, bind_some, ok_some] at ok
  obtain ⟨i, fetched, h⟩ := ok
  split at h
  next cls => exact ⟨i, fetched, cls, h⟩
  next => contradiction

theorem probe_dispatch {s t : State} {p : ExecutionProfile}
    (ok : probe s = some t) : Execution.Dispatch.step p s = .ok t := by
  obtain ⟨i, fetched, cls, hit⟩ := probe_ok ok
  have shape := (direct_ready hit).1
  rw [Execution.Dispatch.step_eq_handler shape.1 fetched cls, shape.2.1]
  exact direct_sound (p:=p) fetched hit

/-- Even for arbitrary registered builtins the all-inputs-present path
cannot suppress a request for independent deduction. -/
theorem probe_no_request {s t : State} {p : ExecutionProfile} (ok : probe s = some t) :
    Execution.Dispatch.request s p = none := by
  obtain ⟨i, fetched, cls, hit⟩ := probe_ok ok
  obtain ⟨shape, ready⟩ := direct_ready hit
  cases req : Execution.Dispatch.indirectOperand s i with
  | none =>
    simp [Execution.Dispatch.request, Execution.Dispatch.requestFor, shape.1, fetched, cls,
      shape.2.1, ExecutionProfile.supports, req, guard, Except.toOption]
  | some a =>
    have present := ready _ req
    cases read : s.memory.read a with
    | none => simp [read] at present
    | some x =>
      simp [Execution.Dispatch.request, Execution.Dispatch.requestFor, shape.1, fetched, cls,
        shape.2.1, ExecutionProfile.supports, req, read, guard, Except.toOption]

theorem probe_registered {s t : State} {p : ExecutionProfile} {bindings : Bindings}
    (ok : probe s = some t) : Execution.Dispatch.registeredStep bindings p s = .ok t := by
  have empty : Execution.Dispatch.candidate (bindings s) p s = .ok [] := by
    unfold Execution.Dispatch.candidate Execution.Dispatch.candidateFor
    have no := probe_no_request (p:=p) ok
    unfold Execution.Dispatch.request at no
    rw [no]
  exact bindOk empty (bindOk (a:=s) rfl (probe_dispatch ok))

/-- Try a direct assignment, then a single inverse. Caller must have
consulted registered owners before an indirect inverse can be tried. -/
def assign (s : State) : Option State := do
  let i ← (fetch s.memory s.regs).toOption
  if i.classify.isSome then
    match direct s i with
    | some t => some t
    | none => inverse s i
  else none

theorem assign_dispatch {s t : State} {p : ExecutionProfile}
    (ok : assign s = some t) : Execution.Dispatch.step p s = .ok t := by
  simp only [assign, bind_some, ok_some] at ok
  obtain ⟨i, fetched, h⟩ := ok
  split at h
  next cls =>
    cases hit : direct s i with
    | some u =>
      have eq : some u = some t := by simpa only [hit] using h
      cases eq
      apply probe_dispatch
      simp [probe, fetched, cls, hit, Except.toOption]
    | none =>
      have rev : inverse s i = some t := by simpa only [hit] using h
      have shape : linear s.regs i := by
        unfold inverse at rev
        split at rev
        · assumption
        · contradiction
      rw [Execution.Dispatch.step_eq_handler shape.1 fetched cls, shape.2.1]
      exact inverse_sound (p:=p) fetched rev
  next => contradiction

/-- Stage an independently deducible input before assignment. On any
miss, including a conflicting assertion, decline the *whole* proposal. -/
def registered (bindings : Bindings) (p : ExecutionProfile) (s : State) : Option State := do
  let w ← (Execution.Dispatch.candidate (bindings s) p s).toOption
  let prepared ← (Hints.supply s w).toOption
  assign prepared

theorem registered_sound {s t : State} {p : ExecutionProfile} {bindings : Bindings}
    (ok : registered bindings p s = some t) :
    Execution.Dispatch.registeredStep bindings p s = .ok t := by
  simp only [registered, bind_some, ok_some] at ok
  obtain ⟨w, proposal, prepared, supplied, hit⟩ := ok
  exact bindOk proposal (bindOk supplied (assign_dispatch hit))

end CAssignments
