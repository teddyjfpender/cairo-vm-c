import formal.spec.Step

/-! Two shortcuts of today's loop (src/class_loop.h), as worked examples of the
block theorem. Copy one of them to add a third.

`append` is the group of appends: [ap] = x, y + z or y * z with ap++, on an
empty cell [ap]. Its instructions come decoded from a plan. pc, ap and the
stack are locals until the loop ends.

`indirect` stores stack cells through one pointer into the free end of another
segment, as the serialised arguments of a syscall are: [[p] + i] = x.

Each needs one lemma, that one iteration is one step (`append_exact`,
`indirect_exact`). The rest is `loop_sound` and `mixed_eq`. -/
namespace Spec.Shortcuts
open Spec.Field Spec.Block Spec.Step

/-- The decoded program. `hinted` marks the places where a hint has to run. -/
structure Program where
  image : Segment
  plan : Nat → Option Instruction
  hinted : Nat → Bool

/-- A plan may only hold what the plain step would decode. -/
def Program.Good (c : Config) (p : Program) : Prop := ∀ pc i, p.plan pc = some i →
  ∃ w, p.image.read pc = some (.num w) ∧ decode w.val = some i ∧ (c.strict → supported i)

/-- The locals: registers and the one segment that the loop fills. -/
structure Locals where
  start : State
  pc : Nat
  ap : Nat
  out : Segment

def look (into : Nat) (x : Locals) : State :=
  {x.start with pc := x.pc, ap := x.ap, mem := x.start.mem.setIfInBounds into x.out}

/-- No hint and no exit at the next instruction. -/
def go (p : Program) (stop : Option (Nat × Nat)) (x : Locals) : Bool :=
  !p.hinted x.pc && stop ≠ some (0, x.pc)

def result (i : Instruction) (a b : Value) : Option Value :=
  match i.result with
  | .op1 => some b
  | .add => (plus a b).toOption
  | .mul => (product a b).toOption

/-! ### Appends to the stack -/

/-- The cell at a register plus an offset, if it is there and has a value. -/
def cell (g : Segment) (at_ : Nat) (by_ : Int) : Option (Nat × Value) :=
  match offset at_ by_ with
  | .ok k => (g.read k).map (k, ·)
  | .error _ => none

def appendLoad (p : Program) (s : State) : Option Locals :=
  match s.mem[1]? with
  | some g => if s.pcSegment = 0 ∧ s.mem[0]? = some p.image ∧ (cell g s.fp (-1)).isSome
      then some ⟨s, s.pc, s.ap, g⟩ else none
  | none => none

def Locals.base (x : Locals) : Register → Nat
  | .ap => x.ap
  | .fp => x.start.fp

def second (p : Program) (x : Locals) (i : Instruction) : Option Value :=
  match i.source with
  | .op0 => none
  | .imm => if i.op1 = 1 then p.image.read (x.pc + 1) else none
  | .fp => (cell x.out x.start.fp i.op1).map (·.2)
  | .ap => (cell x.out x.ap i.op1).map (·.2)

/-- A copy has no use for op0. That its cell [fp - 1] has a value was seen once,
at the start. -/
def value (x : Locals) (i : Instruction) (b : Value) : Option Value :=
  if i.result = .op1 then (if i.op0Reg = .fp ∧ i.op0 = -1 then some b else none)
  else (cell x.out (x.base i.op0Reg) i.op0).bind fun a => result i a.2 b

def append (p : Program) (x : Locals) : Option Locals := do
  let i ← p.plan x.pc
  if i.extension = .none ∧ i.opcode = .assertEq ∧ i.jump = .next ∧ i.bump = .one ∧
      i.dst = 0 ∧ i.dstReg = .ap ∧ x.out.read x.ap = none ∧ x.ap + 1 < 2^64 ∧ x.pc + 2 < 2^64 then
    let b ← second p x i
    let r ← value x i b
    let out ← (x.out.write x.ap r).toOption
    return {x with pc := x.pc + i.size, ap := x.ap + 1, out}
  else none

/-! ### Stores through a pointer -/

/-- The segment behind the pointer, taken from the instruction at pc. -/
def target (p : Program) (s : State) : Option (Nat × Nat × Nat) := do
  let i ← p.plan s.pc
  let g ← s.mem[1]?
  match cell g (s.base i.op0Reg) i.op0 with
  | some (slot, .ptr t o) => return (slot, t, o)
  | _ => none

def indirectLoad (p : Program) (slot t o : Nat) (s : State) : Option Locals :=
  match s.mem[1]?, s.mem[t]? with
  | some g, some out => if s.pcSegment = 0 ∧ s.mem[0]? = some p.image ∧ 1 < t ∧
      g.read slot = some (.ptr t o) then some ⟨s, s.pc, s.ap, out⟩ else none
  | _, _ => none

def indirect (p : Program) (slot o : Nat) (x : Locals) : Option Locals := do
  let i ← p.plan x.pc
  let g ← x.start.mem[1]?
  if i.extension = .none ∧ i.opcode = .assertEq ∧ i.jump = .next ∧ i.bump ≠ .add ∧
      i.result = .op1 ∧ i.source = .op0 ∧ x.ap + 1 < 2^64 ∧ x.pc + 1 < 2^64 then
    let k ← (offset (x.base i.op0Reg) i.op0).toOption
    let to ← (offset o i.op1).toOption
    if k = slot ∧ x.out.read to = none then
      let v ← cell g (x.base i.dstReg) i.dst
      let out ← (x.out.write to v.2).toOption
      return {x with pc := x.pc + 1, ap := if i.bump = .one then x.ap + 1 else x.ap, out}
    else none
  else none

/-! ### Facts about memory -/

theorem ok_of {ε α : Type} {e : Except ε α} {a : α} (h : e.toOption = some a) : e = .ok a := by
  cases e <;> simp_all [Except.toOption]

theorem set_self {m : Memory} {t : Nat} {g : Segment} (e : m[t]? = some g) : m.setIfInBounds t g = m := by
  obtain ⟨lt, rfl⟩ := Array.getElem?_eq_some_iff.mp e
  apply Array.ext
  · simp
  · intro j h1 h2
    rw [Array.getElem_setIfInBounds (by simpa using h1)]; split
    · next e => subst e; rfl
    · rfl

theorem write_same {m : Memory} {t i : Nat} {v : Value} (h : valueAt m t i = some v) : write m t i v = .ok m := by
  unfold valueAt at h
  unfold write
  cases e : m[t]? with
  | none => rw [e] at h; cases h
  | some g =>
    rw [e] at h; dsimp only at h
    have : g.write i v = .ok g := by simp only [Segment.write]; rw [h]; simp
    simp only [this, set_self e]

/-- A write keeps every value that is there. -/
theorem write_keeps {g h : Segment} {i j : Nat} {v w : Value} (e : g.write i v = .ok h) (r : g.read j = some w) :
    h.read j = some w := by
  unfold Segment.write at e
  split at e
  · split at e
    · cases e; exact r
    · cases e
  · next empty =>
    have ne : j ≠ i := fun e => by rw [e, empty] at r; cases r
    have lt : j < g.cells.size := by
      apply Decidable.byContradiction; intro ge
      simp [Segment.read, Array.getD_eq_getD_getElem?, Array.getElem?_eq_none (Nat.le_of_not_lt ge)] at r
    repeat (split at e; · cases e)
    split at e
    · cases e
      simp only [Segment.read, Array.getD_eq_getD_getElem?] at r ⊢
      rwa [Array.getElem?_setIfInBounds_ne (Ne.symm ne)]
    · cases e
      simp only [Segment.read, Array.getD_eq_getD_getElem?] at r ⊢
      rwa [Array.getElem?_push, if_neg (by simp; omega), Array.getElem?_append_left lt]

theorem write_one {m : Memory} {t i : Nat} {v : Value} {g h : Segment} (e : m[t]? = some g)
    (w : g.write i v = .ok h) : write m t i v = .ok (m.setIfInBounds t h) := by
  unfold write; rw [e]; simp only [w]

/-- One step of an assertion that goes on to the next instruction. -/
theorem assert_step {c : Config} {s : State} {i : Instruction} {q : Places} {d a b : Value} {m : Memory}
    (fetched : fetch c s = .ok i) (ext : i.extension = .none) (op : i.opcode = .assertEq)
    (jump : i.jump = .next) (bump : i.bump ≠ .add) (at_ : places s i = .ok q)
    (values : operands s i q = .ok ⟨d, a, b, some d⟩) (stored : store s.mem q ⟨d, a, b, some d⟩ = .ok m)
    (hap : s.ap + 1 < 2^64) (hpc : s.pc + i.size < 2^64) :
    step c s = .ok {s with pc := s.pc + i.size, ap := if i.bump = .one then s.ap + 1 else s.ap, mem := m} := by
  have straight : offset s.pc i.size = .ok (s.pc + i.size) := by
    unfold offset; rw [if_pos (by omega)]; congr 1
  have up : offset s.ap 1 = .ok (s.ap + 1) := by unfold offset; rw [if_pos (by omega)]; congr 1
  have hbump : nextAp s i ⟨d, a, b, some d⟩ = .ok (if i.bump = .one then s.ap + 1 else s.ap) := by
    unfold nextAp; rw [op]
    cases hb : i.bump <;> simp_all
  have hfp : nextFp s i ⟨d, a, b, some d⟩ = .ok s.fp := by unfold nextFp; rw [op]
  have hpc : nextPc s i ⟨d, a, b, some d⟩ = .ok (s.pcSegment, s.pc + i.size) := by
    unfold nextPc; rw [jump, straight]; rfl
  simp only [step, fetched, bind, Except.bind, ext, at_, values, stored, assertions, op, finish, hfp, hbump, hpc]
  simp [pure, Except.pure]

theorem planned {c : Config} {p : Program} (good : p.Good c) {s : State} {i : Instruction}
    (seg : s.pcSegment = 0) (image : s.mem[0]? = some p.image) (h : p.plan s.pc = some i) : fetch c s = .ok i := by
  obtain ⟨w, hw, hd, hs⟩ := good _ _ h
  have : valueAt s.mem s.pcSegment s.pc = some (.num w) := by unfold valueAt; rw [seg, image]; exact hw
  unfold fetch; rw [this]; simp only [hd]
  cases hc : c.strict <;> simp_all

theorem cell_eq {g : Segment} {n k : Nat} {d : Int} {v : Value} (h : cell g n d = some (k, v)) :
    offset n d = .ok k ∧ g.read k = some v := by
  unfold cell at h
  split at h
  · next k' e =>
    simp only [Option.map_eq_some_iff, Prod.mk.injEq] at h
    obtain ⟨_, r, rfl, rfl⟩ := h; exact ⟨e, r⟩
  · cases h

/-! ### One iteration of `append` is one step -/

def AppendInv (p : Program) (x : Locals) : Prop :=
  x.start.pcSegment = 0 ∧ x.start.mem[0]? = some p.image ∧ 1 < x.start.mem.size ∧
    ∃ k v, cell x.out x.start.fp (-1) = some (k, v)

theorem append_exact {c : Config} {p : Program} (good : p.Good c) {x y : Locals} (inv : AppendInv p x)
    (h : append p x = some y) : AppendInv p y ∧ step c (look 1 x) = .ok (look 1 y) := by
  obtain ⟨seg, image, size, kf, vf, frame⟩ := inv
  simp only [append, Option.bind_eq_bind, Option.bind_eq_some_iff] at h
  obtain ⟨i, hi, h⟩ := h
  split at h
  case isFalse => cases h
  next form =>
  obtain ⟨ext, op, jump, bump, hdst, hreg, empty, hap, hpc⟩ := form
  simp only [Option.bind_eq_some_iff, pure, Option.some.injEq] at h
  obtain ⟨b, hb, r, hr, out, hw, rfl⟩ := h
  have hw := ok_of hw
  have stack : (look 1 x).mem[1]? = some x.out := by simp [look, size]
  have zero : (look 1 x).mem[0]? = some p.image := by simp [look, image]
  have seen : ∀ k, valueAt (look 1 x).mem 1 k = x.out.read k := fun k => by unfold valueAt; rw [stack]
  have fetched := planned good (s := look 1 x) seg zero hi
  have hsize : x.pc + i.size < 2^64 := by unfold Instruction.size; split <;> omega
  have dst : offset ((look 1 x).base i.dstReg) i.dst = .ok x.ap := by
    rw [hdst, hreg]; unfold offset State.base look; dsimp only
    rw [if_pos (by omega)]; congr 1
  have ha : ∃ k a, offset ((look 1 x).base i.op0Reg) i.op0 = .ok k ∧ x.out.read k = some a ∧
      compute i a b = .ok (some r) := by
    unfold value at hr
    split at hr
    · next one =>
      by_cases slot : i.op0Reg = .fp ∧ i.op0 = -1
      case neg => rw [if_neg slot] at hr; cases hr
      rw [if_pos slot] at hr; cases hr
      have ⟨o, v⟩ := cell_eq frame
      exact ⟨kf, vf, by rw [slot.1, slot.2]; exact o, v, by simp [compute, jump, one]⟩
    · next one =>
      simp only [Option.bind_eq_some_iff] at hr
      obtain ⟨⟨k, a⟩, hc, hr⟩ := hr
      have ⟨o, v⟩ := cell_eq hc
      refine ⟨k, a, ?_, v, ?_⟩
      · rw [← o]; cases i.op0Reg <;> rfl
      · cases e : i.result with
        | op1 => exact absurd e one
        | add => simp only [result, e] at hr; simp [compute, jump, e, ok_of hr, Except.map]
        | mul => simp only [result, e] at hr; simp [compute, jump, e, ok_of hr, Except.map]
  obtain ⟨k0, a, ho0, hv0, hres⟩ := ha
  have hp : ∃ t k, places (look 1 x) i = .ok ⟨x.ap, k0, t, k⟩ ∧ valueAt (look 1 x).mem t k = some b := by
    unfold places
    simp only [dst, ho0, bind, Except.bind]
    unfold second at hb
    split at hb
    · cases hb
    · next src =>
      split at hb <;> try cases hb
      next one =>
      refine ⟨0, x.pc + 1, ?_, ?_⟩
      · have : offset (look 1 x).pc 1 = .ok (x.pc + 1) := by
          unfold offset look; dsimp only; rw [if_pos (by omega)]; congr 1
        simp [src, one, this, pure, Except.pure]; exact seg
      · unfold valueAt; rw [zero]; exact hb
    · next src =>
      simp only [Option.map_eq_some_iff] at hb
      obtain ⟨⟨k, v⟩, hc, rfl⟩ := hb
      have ⟨o, v⟩ := cell_eq hc
      refine ⟨1, k, ?_, by rw [seen]; exact v⟩
      have : offset (look 1 x).fp i.op1 = .ok k := o
      simp [src, this, pure, Except.pure]
    · next src =>
      simp only [Option.map_eq_some_iff] at hb
      obtain ⟨⟨k, v⟩, hc, rfl⟩ := hb
      have ⟨o, v⟩ := cell_eq hc
      refine ⟨1, k, ?_, by rw [seen]; exact v⟩
      have : offset (look 1 x).ap i.op1 = .ok k := o
      simp [src, this, pure, Except.pure]
  obtain ⟨t, k, hp, hv1⟩ := hp
  have values : operands (look 1 x) i ⟨x.ap, k0, t, k⟩ = .ok ⟨r, a, b, some r⟩ := by
    unfold operands
    simp only [seen, empty, hv0, hv1, known, hres, deduceDst, op, bind, Except.bind, pure, Except.pure]
  have stored : store (look 1 x).mem ⟨x.ap, k0, t, k⟩ ⟨r, a, b, some r⟩ =
      .ok ((look 1 x).mem.setIfInBounds 1 out) := by
    unfold store
    simp only [write_same (by rw [seen]; exact hv0 : valueAt (look 1 x).mem 1 k0 = some a), write_same hv1,
      bind, Except.bind]
    exact write_one stack hw
  refine ⟨⟨seg, image, size, kf, vf, ?_⟩, ?_⟩
  · have ⟨o, v⟩ := cell_eq frame
    simp [cell, o, write_keeps hw v]
  · rw [assert_step fetched ext op jump (by rw [bump]; decide) hp values stored hap hsize]
    simp [look, bump]

/-! ### One iteration of `indirect` is one step -/

def IndirectInv (p : Program) (slot t o : Nat) (x : Locals) : Prop :=
  x.start.pcSegment = 0 ∧ x.start.mem[0]? = some p.image ∧ 1 < t ∧ t < x.start.mem.size ∧
    ∃ g, x.start.mem[1]? = some g ∧ g.read slot = some (.ptr t o)

theorem indirect_exact {c : Config} {p : Program} (good : p.Good c) {slot t o : Nat} {x y : Locals}
    (inv : IndirectInv p slot t o x) (h : indirect p slot o x = some y) :
    IndirectInv p slot t o y ∧ step c (look t x) = .ok (look t y) := by
  obtain ⟨seg, image, ht, size, g, hg, hslot⟩ := inv
  simp only [indirect, Option.bind_eq_bind, Option.bind_eq_some_iff] at h
  obtain ⟨i, hi, g', hg', h⟩ := h
  rw [hg] at hg'; cases hg'
  split at h
  case isFalse => cases h
  next form =>
  obtain ⟨ext, op, jump, bump, hres, src, hap, hpc⟩ := form
  simp only [Option.bind_eq_some_iff] at h
  obtain ⟨k, hk, to, hto, h⟩ := h
  split at h
  case isFalse => cases h
  next same =>
  obtain ⟨rfl, empty⟩ := same
  simp only [Option.bind_eq_some_iff, pure, Option.some.injEq] at h
  obtain ⟨⟨kd, v⟩, hd, out, hw, rfl⟩ := h
  have hw := ok_of hw
  have hto := ok_of hto
  have ⟨od, vd⟩ := cell_eq hd
  have filled : (look t x).mem[t]? = some x.out := by simp [look, size]
  have stack : (look t x).mem[1]? = some g := by
    simp only [look]; rw [Array.getElem?_setIfInBounds_ne (by omega)]; exact hg
  have zero : (look t x).mem[0]? = some p.image := by
    simp only [look]; rw [Array.getElem?_setIfInBounds_ne (by omega)]; exact image
  have seen : ∀ k, valueAt (look t x).mem 1 k = g.read k := fun k => by unfold valueAt; rw [stack]
  have open_ : valueAt (look t x).mem t to = none := by unfold valueAt; rw [filled]; exact empty
  have fetched := planned good (s := look t x) seg zero hi
  have hsize : i.size = 1 := by unfold Instruction.size; rw [src]; rfl
  have ho0 : offset ((look t x).base i.op0Reg) i.op0 = .ok k := by
    rw [← ok_of hk]; cases i.op0Reg <;> rfl
  have hod : offset ((look t x).base i.dstReg) i.dst = .ok kd := by
    rw [← od]; cases i.dstReg <;> rfl
  have hp : places (look t x) i = .ok ⟨kd, k, t, to⟩ := by
    unfold places
    simp [hod, ho0, bind, Except.bind, src, seen, hslot, hto, pure, Except.pure]
  have values : operands (look t x) i ⟨kd, k, t, to⟩ = .ok ⟨v, .ptr t o, v, some v⟩ := by
    unfold operands
    simp only [seen, vd, hslot, open_, known, deduceOp1, op, jump, hres, compute, bind, Except.bind, pure, Except.pure]
  have still : valueAt ((look t x).mem.setIfInBounds t out) 1 kd = some v := by
    unfold valueAt; rw [Array.getElem?_setIfInBounds_ne (by omega), stack]; exact vd
  have stored : store (look t x).mem ⟨kd, k, t, to⟩ ⟨v, .ptr t o, v, some v⟩ =
      .ok ((look t x).mem.setIfInBounds t out) := by
    unfold store
    simp only [write_same (by rw [seen]; exact hslot : valueAt (look t x).mem 1 k = some (.ptr t o)),
      write_one filled hw, bind, Except.bind]
    exact write_same still
  refine ⟨⟨seg, image, ht, size, g, hg, hslot⟩, ?_⟩
  rw [assert_step fetched ext op jump bump hp values stored hap (by rw [hsize]; exact hpc), hsize]
  simp [look]

/-! ### Both are sound, so an engine with both is the plain run -/

/-- Where no hint is marked, the hints do nothing. -/
def Quiet (p : Program) (hints : State → Except (Refusal × State) State) : Prop :=
  ∀ s, s.pcSegment = 0 → p.hinted s.pc = false → hints s = .ok s

theorem go_clear {c : Config} {p : Program} {stop : Option (Nat × Nat)}
    {hints : State → Except (Refusal × State) State} (quiet : Quiet p hints) (t : Nat) (y : Locals)
    (seg : y.start.pcSegment = 0) (h : go p stop y = true) :
    (machine c stop hints).exit (look t y) = false ∧ (machine c stop hints).before (look t y) = .ok (look t y) := by
  simp only [go, Bool.and_eq_true, Bool.not_eq_true', decide_eq_true_eq] at h
  exact ⟨by simp only [machine, look, seg, decide_eq_false_iff_not]; exact fun e => h.2 e.symm,
    quiet _ seg h.1⟩

def appendBlock (p : Program) (stop : Option (Nat × Nat)) : Block State Refusal :=
  loop (appendLoad p) (append p) (go p stop) (look 1)

theorem append_sound {c : Config} {p : Program} (good : p.Good c) (stop : Option (Nat × Nat))
    {hints : State → Except (Refusal × State) State} (quiet : Quiet p hints) :
    Sound (machine c stop hints) id (appendBlock p stop) := by
  refine loop_sound (look 1) (AppendInv p) ?_ ?_ (fun y inv => go_clear quiet 1 y inv.1) (fun _ _ => rfl)
  · intro s x h
    unfold appendLoad at h
    split at h
    · next g hg =>
      split at h <;> cases h
      next ok =>
      obtain ⟨⟨k, v⟩, hf⟩ := Option.isSome_iff_exists.mp ok.2.2
      obtain ⟨lt, rfl⟩ := Array.getElem?_eq_some_iff.mp hg
      exact ⟨⟨ok.1, ok.2.1, lt, k, v, hf⟩, by simp [look, set_self hg]⟩
    · cases h
  · intro x y inv h
    have ⟨i, e⟩ := append_exact good inv h
    exact ⟨i, by simp only [machine, e]⟩

def indirectBlock (p : Program) (stop : Option (Nat × Nat)) : Block State Refusal := fun n s =>
  match target p s with
  | some (slot, t, o) => loop (indirectLoad p slot t o) (indirect p slot o) (go p stop) (look t) n s
  | none => none

theorem indirect_sound {c : Config} {p : Program} (good : p.Good c) (stop : Option (Nat × Nat))
    {hints : State → Except (Refusal × State) State} (quiet : Quiet p hints) :
    Sound (machine c stop hints) id (indirectBlock p stop) := by
  intro n s out h
  unfold indirectBlock at h
  split at h
  case h_2 => cases h
  next slot t o _ =>
  suffices Sound (machine c stop hints) id (loop (indirectLoad p slot t o) (indirect p slot o) (go p stop) (look t))
    from this n s out h
  refine loop_sound (look t) (IndirectInv p slot t o) ?_ ?_ (fun y inv => go_clear quiet t y inv.1) (fun _ _ => rfl)
  · intro s x h
    unfold indirectLoad at h
    split at h
    · next g out hg ho =>
      split at h <;> cases h
      next ok =>
      obtain ⟨lt, rfl⟩ := Array.getElem?_eq_some_iff.mp ho
      exact ⟨⟨ok.1, ok.2.1, ok.2.2.1, lt, g, hg, ok.2.2.2⟩, by simp [look, set_self ho]⟩
    · cases h
  · intro x y inv h
    have ⟨i, e⟩ := indirect_exact good inv h
    exact ⟨i, by simp only [machine, e]⟩

/-- THE EXAMPLE, COMPLETE. An engine that runs hints and single steps as the
machine does, and tries both shortcuts first, gives the plain run: for every
program, limit and exit, with the same error at the same step. -/
theorem engine_eq {c : Config} {p : Program} (good : p.Good c) (stop : Option (Nat × Nat))
    {hints : State → Except (Refusal × State) State} (quiet : Quiet p hints) (n : Nat) (s : State) :
    let m := machine c stop hints
    (Engine.run ⟨m.before, m.exec, either (appendBlock p stop) (indirectBlock p stop)⟩ m.exit n s) = m.run n s := by
  intro m
  have same : ∀ f : State → Except (Refusal × State) State, Same id f f := by
    intro f s; simp only [id]; cases f s <;> rfl
  exact mixed_eq m id ⟨m.before, m.exec, _⟩ (same _) (same _)
    ((append_sound good stop quiet).either (indirect_sound good stop quiet)) n s

end Spec.Shortcuts

#print axioms Spec.Shortcuts.assert_step
#print axioms Spec.Shortcuts.append_exact
#print axioms Spec.Shortcuts.indirect_exact
#print axioms Spec.Shortcuts.append_sound
#print axioms Spec.Shortcuts.indirect_sound
#print axioms Spec.Shortcuts.engine_eq
