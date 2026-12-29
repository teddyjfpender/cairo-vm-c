import formal.spec.Shortcuts
import formal.spec.Trace

/-! The other shortcuts of the shared fast loop (src/class_loop.h) and the
fallback driver (`drive` in src/cpu.c), and the rows of all of them.

Every shortcut here is a function that answers with the next state or declines.
Its lemma `.._exact` says that an answer is one step of the definition. The loops
of `Shortcuts` and those below then deliver the rows of single steps, by
`Trace.loop_rows`. `class_rows_eq` at the end puts all of them into one engine.

| Here | In C |
| --- | --- |
| `append`, `solve`, and `group` of both | the append group: OP_AP, OP_FP, OP_CONSTANT, OP_ARITH, OP_BUMP, OP_SOLVE. `cvm_append` for one step on a fresh cell |
| `append` again and again | repeated arithmetic in `cvm_append`, including [ap] = [ap-1] * [ap-2] |
| `copy` | repeated copies via `cvm_repeat` in `cvm_append` |
| `sum` | repeated word additions via `cvm_progression` in `cvm_append` |
| `indirect`, `load` | `indirect_run`, both directions |
| `equation` | `cvm_equation_with`, `cvm_equation_rest`, `cvm_append` on a cell that has its value, `cvm_indirect` except for builtins |
| `call`, `ret`, `jump`, `branch`, `advance` | `cvm_call`, `cvm_ret`, `cvm_jump`, `cvm_branch`, `cvm_advance` |
| `compareBranch` | `cvm_compare_branch`, a comparison hint joined with the jump behind it |

OP_REPEAT in the shared loop selects copies or arithmetic within a hint-free span.
The budget and stop address bound the span. Only completed steps give trace rows.

This file omits `cvm_blake_run`, `cvm_indirect` and `indirect_run` on
a segment of a builtin other than the range check, code that the compiler for
modules made (`module->dispatch`), the replay of assigned memory (`assigned_run`),
and how hints compute their values. How C computes with words is not here either:
the definitions compute in the field. -/
namespace Spec.Groups
open Spec.Field Spec.Block Spec.Step Spec.Shortcuts

/-! ### Facts about memory -/

theorem write_reads {g h : Segment} {i : Nat} {v : Value} (e : g.write i v = .ok h) : h.read i = some v := by
  unfold Segment.write at e
  split at e
  · next old r =>
    split at e
    · next same => cases e; rw [r, same]
    · cases e
  · repeat (split at e; · cases e)
    split at e
    · next lt =>
      cases e
      simp [Segment.read, Array.getD_eq_getD_getElem?, lt]
    · next ge =>
      cases e
      simp only [Segment.read, Array.getD_eq_getD_getElem?]
      rw [Array.getElem?_push, if_pos (by simp; omega)]; rfl

/-- A write leaves every value that is there, in all segments. -/
theorem memory_keeps {m n : Memory} {t i u k : Nat} {v w : Value} (e : write m t i w = .ok n)
    (r : valueAt m u k = some v) : valueAt n u k = some v := by
  unfold write at e
  split at e
  · cases e
  · next g hg =>
    split at e
    · next h hw =>
      cases e
      unfold valueAt at r ⊢
      by_cases same : t = u
      · subst same
        rw [hg] at r
        have lt := (Array.getElem?_eq_some_iff.mp hg).1
        simp only [Array.getElem?_setIfInBounds_self_of_lt lt]
        exact write_keeps hw r
      · rw [Array.getElem?_setIfInBounds_ne same]; exact r
    · cases e

theorem memory_reads {m n : Memory} {t i : Nat} {w : Value} (e : write m t i w = .ok n) :
    valueAt n t i = some w := by
  unfold write at e
  split at e
  · cases e
  · next g hg =>
    split at e
    · next h hw =>
      cases e
      have lt := (Array.getElem?_eq_some_iff.mp hg).1
      simp only [valueAt, Array.getElem?_setIfInBounds_self_of_lt lt]
      exact write_reads hw
    · cases e

/-! ### Assertions -/

/-- The operand that is missing in d = x + b or d = x * b, for the kinds that C
solves itself. An offset is a word in C. -/
def inverse (r : Result) (d b : Value) : Option Value :=
  match r, d, b with
  | .add, .num x, .num y => some (.num (x - y))
  | .add, .ptr s o, .ptr t u =>
    if s = t ∧ o < 2^64 then some (.num (Fin.ofNat P o - Fin.ofNat P u)) else none
  | .mul, .num x, .num y => (divide x y).map .num
  | _, _, _ => none

theorem sub_add (x y : Fp) : x - y + y = x := by grind
theorem add_sub (x y : Fp) : y + (x - y) = x := by grind
theorem mul_swap (x y : Fp) : x * y = y * x := by grind

theorem back_again {o u : Nat} (h : o < 2^64) : move u (Fin.ofNat P o - Fin.ofNat P u) = .ok o := by
  have e := add_sub (Fin.ofNat P o) (Fin.ofNat P u)
  have v : (Fin.ofNat P o).val = o := Nat.mod_eq_of_lt (Nat.lt_trans h (by decide))
  unfold move
  simp only [e, v, if_pos h]

theorem inverse_left {i : Instruction} {s : State} {d b r : Value} (op : i.opcode = .assertEq) (jump : i.jump = .next)
    (h : inverse i.result d b = some r) :
    deduceOp0 s i (some d) (some b) = .ok r ∧ compute i r b = .ok (some d) := by
  unfold deduceOp0 compute
  unfold inverse at h
  split at h
  · next x y e =>
    cases h; rw [op, jump, e]
    exact ⟨rfl, congrArg (fun z => Except.ok (some (Value.num z))) (sub_add x y)⟩
  · next e =>
    split at h <;> cases h
    next ok =>
    obtain ⟨rfl, lt⟩ := ok
    rw [op, jump, e]
    exact ⟨if_pos rfl, by simp only [plus, back_again lt, Except.map]⟩
  · next e =>
    simp only [Option.map_eq_some_iff] at h
    obtain ⟨q, hq, rfl⟩ := h
    rw [op, jump, e]
    exact ⟨by simp only [quotient, hq], congrArg (fun z => Except.ok (some (Value.num z))) (divide_iff.mp hq).2⟩
  · cases h

theorem inverse_right {i : Instruction} {d a r : Value} (op : i.opcode = .assertEq) (jump : i.jump = .next)
    (h : inverse i.result d a = some r) :
    deduceOp1 i (some d) a = .ok r ∧ compute i a r = .ok (some d) := by
  unfold deduceOp1 compute
  unfold inverse at h
  split at h
  · next x y e =>
    cases h; rw [op, jump, e]
    exact ⟨rfl, congrArg (fun z => Except.ok (some (Value.num z))) (add_sub x y)⟩
  · next e =>
    split at h <;> cases h
    next ok =>
    obtain ⟨rfl, lt⟩ := ok
    rw [op, jump, e]
    exact ⟨by simp only [minus, if_true], by simp only [plus, back_again lt, Except.map]⟩
  · next x y e =>
    simp only [Option.map_eq_some_iff] at h
    obtain ⟨q, hq, rfl⟩ := h
    rw [op, jump, e]
    exact ⟨by simp only [quotient, hq], congrArg (fun z => Except.ok (some (Value.num z)))
      ((mul_swap y q).trans (divide_iff.mp hq).2)⟩
  · cases h

theorem result_compute {i : Instruction} {a b r : Value} (jump : i.jump = .next) (h : result i a b = some r) :
    compute i a b = .ok (some r) := by
  unfold result at h
  unfold compute
  rw [jump]
  cases e : i.result <;> simp only [e] at h ⊢
  · cases h; rfl
  · rw [ok_of h]; rfl
  · rw [ok_of h]; rfl

/-- What an assertion with at most one empty cell has to write. The inner `none`
says that all three are there and agree. -/
def missing (i : Instruction) (q : Places) (a b d : Option Value) : Option (Option (Nat × Nat × Value)) :=
  match a, b, d with
  | some a, some b, some d => if result i a b = some d then some none else none
  | some a, some b, none => (result i a b).map fun r => some (1, q.dst, r)
  | none, some b, some d => (inverse i.result d b).map fun r => some (1, q.op0, r)
  | some a, none, some d =>
    if q.op1Segment = 0 then none
    else (if i.result = .op1 then some d else inverse i.result d a).map fun r => some (q.op1Segment, q.op1, r)
  | _, _, _ => none

def mend (m : Memory) : Option (Nat × Nat × Value) → Option Memory
  | none => some m
  | some (t, k, v) => (write m t k v).toOption

/-- Where the plan holds: in the program that it was made from. -/
def Ready (p : Program) (s : State) : Prop := s.pcSegment = 0 ∧ s.mem[0]? = some p.image

instance (p : Program) (s : State) : Decidable (Ready p s) := by unfold Ready; infer_instance

def equation (p : Program) (s : State) : Option State := do
  let i ← p.plan s.pc
  if Ready p s ∧ i.extension = .none ∧ i.opcode = .assertEq ∧ i.jump = .next ∧ i.bump ≠ .add ∧
      s.ap + 1 < 2^64 ∧ s.pc + 2 < 2^64 then
    let q ← (places s i).toOption
    let w ← missing i q (valueAt s.mem 1 q.op0) (valueAt s.mem q.op1Segment q.op1) (valueAt s.mem 1 q.dst)
    let mem ← mend s.mem w
    return {s with pc := s.pc + i.size, ap := if i.bump = .one then s.ap + 1 else s.ap, mem}
  else none

theorem equation_exact {c : Config} {p : Program} (good : p.Good c) {s t : State}
    (h : equation p s = some t) : step c s = .ok t := by
  simp only [equation, Option.bind_eq_bind, Option.bind_eq_some_iff] at h
  obtain ⟨i, hi, h⟩ := h
  split at h
  case isFalse => cases h
  next form =>
  obtain ⟨⟨seg, image⟩, ext, op, jump, bump, hap, hpc⟩ := form
  simp only [Option.bind_eq_some_iff, pure, Option.some.injEq] at h
  obtain ⟨q, hq, w, hw, mem, hm, rfl⟩ := h
  have fetched := planned good seg image hi
  have hsize : s.pc + i.size < 2^64 := by unfold Instruction.size; split <;> omega
  suffices ∃ a b d, operands s i q = .ok ⟨d, a, b, some d⟩ ∧ store s.mem q ⟨d, a, b, some d⟩ = .ok mem by
    obtain ⟨a, b, d, values, stored⟩ := this
    exact assert_step fetched ext op jump bump (ok_of hq) values stored hap hsize
  unfold missing at hw
  split at hw
  · next a b d ha hb hd =>
    split at hw <;> cases hw
    next same =>
    cases hm
    refine ⟨a, b, d, ?_, ?_⟩
    · simp only [operands, ha, hb, hd, known, result_compute jump same, bind, Except.bind, pure, Except.pure]
    · simp only [store, write_same ha, write_same hb, write_same hd, bind, Except.bind]
  · next a b ha hb hd =>
    simp only [Option.map_eq_some_iff] at hw
    obtain ⟨r, hr, rfl⟩ := hw
    refine ⟨a, b, r, ?_, ?_⟩
    · simp only [operands, ha, hb, hd, known, result_compute jump hr, deduceDst, op, bind, Except.bind, pure, Except.pure]
    · simp only [store, write_same ha, write_same hb, bind, Except.bind]
      exact ok_of hm
  · next b d ha hb hd =>
    simp only [Option.map_eq_some_iff] at hw
    obtain ⟨r, hr, rfl⟩ := hw
    have ⟨e, f⟩ := inverse_left (s := s) op jump hr
    have hm := ok_of hm
    refine ⟨r, b, d, ?_, ?_⟩
    · simp only [operands, ha, hb, hd, known, e, f, bind, Except.bind, pure, Except.pure]
    · simp only [store, hm, write_same (memory_keeps hm hb), write_same (memory_keeps hm hd), bind, Except.bind]
  · next a d ha hb hd =>
    split at hw
    · cases hw
    simp only [Option.map_eq_some_iff] at hw
    obtain ⟨r, hr, rfl⟩ := hw
    have hm := ok_of hm
    have ⟨e, f⟩ : deduceOp1 i (some d) a = .ok r ∧ compute i a r = .ok (some d) := by
      split at hr
      · next one => cases hr; simp [deduceOp1, compute, op, jump, one]
      · exact inverse_right op jump hr
    refine ⟨a, r, d, ?_, ?_⟩
    · simp only [operands, ha, hb, hd, known, e, f, bind, Except.bind, pure, Except.pure]
    · simp only [store, write_same ha, hm, write_same (memory_keeps hm hd), bind, Except.bind]
  · cases hw

/-! ### Groups on the stack

The locals are those of `append`: pc, ap and the stack. -/

theorem look_ready {p : Program} {x : Locals} {into : Nat} (ne : into ≠ 0) (seg : x.start.pcSegment = 0)
    (image : x.start.mem[0]? = some p.image) : Ready p (look into x) :=
  ⟨seg, by simp only [look]; rw [Array.getElem?_setIfInBounds_ne ne]; exact image⟩

theorem look_stack {x : Locals} (size : 1 < x.start.mem.size) : (look 1 x).mem[1]? = some x.out := by
  simp [look, size]

theorem look_cell {x : Locals} (size : 1 < x.start.mem.size) (k : Nat) :
    valueAt (look 1 x).mem 1 k = x.out.read k := by unfold valueAt; rw [look_stack size]

/-- Storing in the stack of the locals is storing in the memory they stand for. -/
theorem look_write {x : Locals} (size : 1 < x.start.mem.size) {k : Nat} {v : Value} {g : Segment}
    (h : x.out.write k v = .ok g) : write (look 1 x).mem 1 k v = .ok (x.start.mem.setIfInBounds 1 g) := by
  rw [write_one (look_stack size) h]; simp [look]

theorem base_look (x : Locals) (into : Nat) (r : Register) : (look into x).base r = x.base r := by cases r <;> rfl

/-- Where `second` found its value. -/
theorem second_place {p : Program} {x : Locals} {i : Instruction} {b : Value} (seg : x.start.pcSegment = 0)
    (image : x.start.mem[0]? = some p.image) (size : 1 < x.start.mem.size) (hpc : x.pc + 2 < 2^64)
    (hb : second p x i = some b) {kd k0 : Nat} (hd : offset (x.base i.dstReg) i.dst = .ok kd)
    (h0 : offset (x.base i.op0Reg) i.op0 = .ok k0) :
    ∃ t k, places (look 1 x) i = .ok ⟨kd, k0, t, k⟩ ∧ valueAt (look 1 x).mem t k = some b := by
  unfold places
  simp only [base_look, hd, h0, bind, Except.bind]
  unfold second at hb
  split at hb
  · cases hb
  · next src =>
    split at hb
    case isFalse => cases hb
    next one =>
    refine ⟨0, x.pc + 1, ?_, ?_⟩
    · have : offset (look 1 x).pc 1 = .ok (x.pc + 1) := by
        unfold offset look; dsimp only; rw [if_pos (by omega)]; congr 1
      simp [src, one, this, pure, Except.pure]; exact seg
    · unfold valueAt; rw [(look_ready (by decide) seg image).2]; exact hb
  · next src =>
    simp only [Option.map_eq_some_iff] at hb
    obtain ⟨⟨k, v⟩, hc, rfl⟩ := hb
    have ⟨o, v⟩ := cell_eq hc
    refine ⟨1, k, ?_, by rw [look_cell size]; exact v⟩
    have : offset (look 1 x).fp i.op1 = .ok k := o
    simp [src, this, pure, Except.pure]
  · next src =>
    simp only [Option.map_eq_some_iff] at hb
    obtain ⟨⟨k, v⟩, hc, rfl⟩ := hb
    have ⟨o, v⟩ := cell_eq hc
    refine ⟨1, k, ?_, by rw [look_cell size]; exact v⟩
    have : offset (look 1 x).ap i.op1 = .ok k := o
    simp [src, this, pure, Except.pure]

/-- [dst] = [ap] + x with ap++, where [ap] is still empty: a subtraction that
appends its result. -/
def solve (p : Program) (x : Locals) : Option Locals := do
  let i ← p.plan x.pc
  if i.extension = .none ∧ i.opcode = .assertEq ∧ i.jump = .next ∧ i.bump = .one ∧ i.result = .add ∧
      i.op0 = 0 ∧ i.op0Reg = .ap ∧ x.out.read x.ap = none ∧ x.ap + 1 < 2^64 ∧ x.pc + 2 < 2^64 then
    let d ← cell x.out (x.base i.dstReg) i.dst
    let b ← second p x i
    let r ← inverse .add d.2 b
    let out ← (x.out.write x.ap r).toOption
    return {x with pc := x.pc + i.size, ap := x.ap + 1, out}
  else none

theorem solve_exact {c : Config} {p : Program} (good : p.Good c) {x y : Locals} (inv : AppendInv p x)
    (h : solve p x = some y) : AppendInv p y ∧ step c (look 1 x) = .ok (look 1 y) := by
  obtain ⟨seg, image, size, kf, vf, frame⟩ := inv
  simp only [solve, Option.bind_eq_bind, Option.bind_eq_some_iff] at h
  obtain ⟨i, hi, h⟩ := h
  split at h
  case isFalse => cases h
  next form =>
  obtain ⟨ext, op, jump, bump, res, ho, hreg, empty, hap, hpc⟩ := form
  simp only [Option.bind_eq_some_iff, pure, Option.some.injEq] at h
  obtain ⟨⟨kd, d⟩, hd, b, hb, r, hr, out, hw, rfl⟩ := h
  have hw := ok_of hw
  have ⟨od, vd⟩ := cell_eq hd
  have o0 : offset (x.base i.op0Reg) i.op0 = .ok x.ap := by
    rw [ho, hreg]; unfold offset Locals.base; dsimp only
    rw [if_pos (by omega)]; congr 1
  obtain ⟨t, k, hp, hv⟩ := second_place seg image size hpc hb od o0
  refine ⟨⟨seg, image, size, kf, vf, ?_⟩, equation_exact good ?_⟩
  · have ⟨o, v⟩ := cell_eq frame
    simp [cell, o, write_keeps hw v]
  · have ready := look_ready (into := 1) (by decide) seg image
    have hi' : p.plan (look 1 x).pc = some i := hi
    have a1 : (look 1 x).ap + 1 < 2^64 := hap
    have a2 : (look 1 x).pc + 2 < 2^64 := hpc
    simp only [equation, hi', Option.bind_eq_bind, Option.bind_some, ready, ext, op, jump, bump, a1, a2,
      ne_eq, reduceCtorEq, not_false_eq_true, and_self, if_true, hp, Except.toOption, look_cell size, empty, hv, vd,
      missing, res, hr, Option.map_some, mend, look_write size hw, pure]
    simp [look]

/-- One instruction of the append group, whichever of the two forms it has. -/
def group (p : Program) (x : Locals) : Option Locals := (append p x).or (solve p x)

theorem group_exact {c : Config} {p : Program} (good : p.Good c) {x y : Locals} (inv : AppendInv p x)
    (h : group p x = some y) : AppendInv p y ∧ step c (look 1 x) = .ok (look 1 y) := by
  unfold group at h
  cases e : append p x with
  | some z => rw [e] at h; cases h; exact append_exact good inv e
  | none => rw [e] at h; exact solve_exact good inv h

/-! ### Prepared stack runs

The byte at a run entry certifies a length and, for mixed runs, an
upper bound on backward displacements. These lemmas separate bounds
from content. An in-range cell can still be empty. Only the prefix
whose inputs really resolved is covered by `prepared_exact`. -/

theorem prepared_bounds {fp used ap cap depth back i n pc here halt : Nat}
    (frame : fp ≤ used) (fresh : used ≤ ap) (enough : ap + n ≤ cap)
    (deep : depth ≤ fp) (pos : 0 < back) (bounded : back ≤ depth)
    (inside : i < n) (width : pc ≤ here ∧ here ≤ pc + 2*i)
    (stop : halt < pc ∨ pc + 2*n ≤ halt) :
    back ≤ fp ∧ fp - back < ap + i ∧ back ≤ ap + i ∧
    ap + i - back < ap + i ∧ ap + i < cap ∧ here ≠ halt := by
  omega

/-- The disjoint seed can be copied in bulk. After that, every source
    is precisely a destination that has already committed. -/
theorem move_interval {src ap n i : Nat} (earlier : src < ap) (inside : i < n) :
    ap + i < ap + n ∧ src + min n (ap - src) ≤ ap ∧
    (i < ap - src → src + i < ap) ∧
    (ap - src ≤ i → i - (ap - src) < i ∧ src + i = ap + (i - (ap - src))) := by
  omega

/-- The next memcpy consumes at most the written prefix. Its end stays
    within the budgeted destination and each iteration makes progress. -/
theorem move_chunk {i n : Nat} (seed : 0 < i) (more : i < n) :
    0 < min (n-i) i ∧ min (n-i) i ≤ i ∧ i + min (n-i) i ≤ n := by
  omega

def prepared (p : Program) : Nat → Locals → Option Locals
  | 0, x => some x
  | n+1, x => (append p x).bind (prepared p n)

def cpuPrefix (c : Config) : Nat → State → Option State
  | 0, s => some s
  | n+1, s => (step c s).toOption.bind (cpuPrefix c n)

/-- At any successful cut in an unhinted append sequence, publishing
    the local state gives exactly the memory and registers of CPU steps.
    The C decoder, tag selection and meter marks are tested separately. -/
theorem prepared_exact {c : Config} {p : Program} (good : p.Good c)
    {n : Nat} {x y : Locals} (inv : AppendInv p x) (h : prepared p n x = some y) :
    AppendInv p y ∧ cpuPrefix c n (look 1 x) = some (look 1 y) := by
  induction n generalizing x with
  | zero =>
    change some x = some y at h
    cases h
    exact ⟨inv, rfl⟩
  | succ n ih =>
    simp only [prepared, Option.bind_eq_some_iff] at h
    obtain ⟨z, hz, tail⟩ := h
    obtain ⟨valid, cpu⟩ := append_exact good inv hz
    rw [cpuPrefix, cpu]
    exact ih valid tail

/-! ### Loads through a pointer

[dst] = [[p] + i] for a row of i. The other segment does not change. A cell of
the stack that has the value already is compared. -/

def load (p : Program) (slot t o : Nat) (x : Locals) : Option Locals := do
  let i ← p.plan x.pc
  if i.extension = .none ∧ i.opcode = .assertEq ∧ i.jump = .next ∧ i.bump ≠ .add ∧
      i.result = .op1 ∧ i.source = .op0 ∧ x.ap + 1 < 2^64 ∧ x.pc + 2 < 2^64 then
    let k ← (offset (x.base i.op0Reg) i.op0).toOption
    let from_ ← (offset o i.op1).toOption
    let kd ← (offset (x.base i.dstReg) i.dst).toOption
    if k = slot then
      let v ← valueAt x.start.mem t from_
      let out ← (x.out.write kd v).toOption
      return {x with pc := x.pc + 1, ap := if i.bump = .one then x.ap + 1 else x.ap, out}
    else none
  else none

def loadStart (p : Program) (slot t o : Nat) (s : State) : Option Locals :=
  match s.mem[1]? with
  | some g => if Ready p s ∧ t ≠ 1 ∧ g.read slot = some (.ptr t o) then some ⟨s, s.pc, s.ap, g⟩ else none
  | none => none

def LoadInv (p : Program) (slot t o : Nat) (x : Locals) : Prop :=
  x.start.pcSegment = 0 ∧ x.start.mem[0]? = some p.image ∧ 1 < x.start.mem.size ∧ t ≠ 1 ∧
    x.out.read slot = some (.ptr t o)

theorem load_exact {c : Config} {p : Program} (good : p.Good c) {slot t o : Nat} {x y : Locals}
    (inv : LoadInv p slot t o x) (h : load p slot t o x = some y) :
    LoadInv p slot t o y ∧ step c (look 1 x) = .ok (look 1 y) := by
  obtain ⟨seg, image, size, ht, hslot⟩ := inv
  simp only [load, Option.bind_eq_bind, Option.bind_eq_some_iff] at h
  obtain ⟨i, hi, h⟩ := h
  split at h
  case isFalse => cases h
  next form =>
  obtain ⟨ext, op, jump, bump, res, src, hap, hpc⟩ := form
  simp only [Option.bind_eq_some_iff] at h
  obtain ⟨k, hk, to, hto, kd, hkd, h⟩ := h
  split at h
  case isFalse => cases h
  next same =>
  subst same
  simp only [Option.bind_eq_some_iff, pure, Option.some.injEq] at h
  obtain ⟨v, hv, out, hw, rfl⟩ := h
  have hw := ok_of hw
  have hp : places (look 1 x) i = .ok ⟨kd, k, t, to⟩ := by
    unfold places
    simp only [base_look, ok_of hk, ok_of hto, ok_of hkd, bind, Except.bind, src, look_cell size, hslot, pure, Except.pure]
  have hv' : valueAt (look 1 x).mem t to = some v := by
    unfold valueAt look; dsimp only
    rw [Array.getElem?_setIfInBounds_ne (Ne.symm ht)]; exact hv
  refine ⟨⟨seg, image, size, ht, write_keeps hw hslot⟩, equation_exact good ?_⟩
  have ready := look_ready (into := 1) (by decide) seg image
  have hi' : p.plan (look 1 x).pc = some i := hi
  have a1 : (look 1 x).ap + 1 < 2^64 := hap
  have a2 : (look 1 x).pc + 2 < 2^64 := hpc
  have hsize : i.size = 1 := by unfold Instruction.size; rw [src]; rfl
  simp only [equation, hi', Option.bind_eq_bind, Option.bind_some, ready, ext, op, jump, bump, a1, a2,
    ne_eq, not_false_eq_true, and_self, if_true, hp, Except.toOption, look_cell size, hslot, hv', pure, hsize]
  cases hd : x.out.read kd with
  | none =>
    simp only [missing, result, res, Option.map_some, Option.bind_some, mend, look_write size hw, Except.toOption]
    simp [look]
  | some d =>
    unfold Segment.write at hw
    rw [hd] at hw; dsimp only at hw
    split at hw <;> cases hw
    next e => subst e; simp [missing, result, res, mend, look]

/-! ### The same instruction again

`copy` writes a value that was read once, before the first of the copies. `sum`
adds the same word to the sum before it, and keeps that sum in a local. -/

/-- The value of the last append is where the next instruction finds it. -/
def before_ (x : Locals) : Option Value := (cell x.out x.ap (-1)).map (·.2)

theorem before_append {x : Locals} {v : Value} {out : Segment} (hap : x.ap + 1 < 2^64)
    (hw : x.out.write x.ap v = .ok out) (pc : Nat) :
    cell out (x.ap + 1) (-1) = some (x.ap, v) ∧ before_ {x with pc := pc, ap := x.ap + 1, out} = some v := by
  have o : offset (x.ap + 1) (-1) = .ok x.ap := by
    unfold offset; rw [if_pos (by omega)]; congr 1; omega
  have : cell out (x.ap + 1) (-1) = some (x.ap, v) := by simp [cell, o, write_reads hw]
  exact ⟨this, by simp [before_, this]⟩

/-- `i` is a copy of an immediate, of a cell at fp, or of the cell before ap. -/
def Copies (i : Instruction) : Prop :=
  i.extension = .none ∧ i.opcode = .assertEq ∧ i.jump = .next ∧ i.bump = .one ∧ i.dst = 0 ∧ i.dstReg = .ap ∧
    i.result = .op1 ∧ i.op0Reg = .fp ∧ i.op0 = -1 ∧
    (i.source = .imm ∧ i.op1 = 1 ∨ i.source = .fp ∨ i.source = .ap ∧ i.op1 = -1)

instance (i : Instruction) : Decidable (Copies i) := by unfold Copies; infer_instance

/-- The span of the plan: the same words again, with the same immediate. -/
def again (p : Program) (i : Instruction) (b : Value) (pc : Nat) : Bool :=
  p.plan pc = some i && (i.source ≠ .imm || p.image.read (pc+1) = some b)

def copy (p : Program) (i : Instruction) (b : Value) (x : Locals) : Option Locals :=
  if again p i b x.pc ∧ x.out.read x.ap = none ∧ x.ap + 1 < 2^64 ∧ x.pc + 2 < 2^64 then
    (x.out.write x.ap b).toOption.map fun out => {x with pc := x.pc + i.size, ap := x.ap + 1, out}
  else none

def CopyInv (p : Program) (i : Instruction) (b : Value) (x : Locals) : Prop :=
  AppendInv p x ∧ Copies i ∧ (i.source ≠ .imm → second p x i = some b)

/-- A copy from the snapshot is an ordinary append. -/
theorem copy_append {p : Program} {i : Instruction} {b : Value} {x y : Locals} (inv : CopyInv p i b x)
    (h : copy p i b x = some y) : append p x = some y ∧ (i.source ≠ .imm → second p y i = some b) := by
  obtain ⟨_, ⟨ext, op, jump, bump, dst, dreg, res, oreg, op0, src⟩, held⟩ := inv
  unfold copy at h
  split at h
  case isFalse => cases h
  next ok =>
  obtain ⟨span, empty, hap, hpc⟩ := ok
  simp only [again, Bool.and_eq_true, decide_eq_true_eq, Bool.or_eq_true] at span
  simp only [Option.map_eq_some_iff] at h
  obtain ⟨out, hw, rfl⟩ := h
  have hb : second p x i = some b := by
    by_cases e : i.source = .imm
    · have one : i.op1 = 1 := by rcases src with s | s | s <;> simp_all
      unfold second; rw [e]; simp only [one, if_true]
      rcases span.2 with n | n
      · exact absurd e (by simpa using n)
      · exact n
    · exact held e
  constructor
  · simp only [append, span.1, Option.bind_eq_bind, Option.bind_some, ext, op, jump, bump, dst, dreg, empty, hap, hpc,
      and_self, if_true, hb, value, res, oreg, op0, hw, pure]
  · intro ne
    have hw := ok_of hw
    rcases src with s | s | s
    · exact absurd s.1 ne
    · have := held ne
      unfold second at this ⊢; rw [s] at this ⊢
      simp only [Option.map_eq_some_iff] at this ⊢
      obtain ⟨⟨k, v⟩, hc, rfl⟩ := this
      have ⟨o, v⟩ := cell_eq hc
      exact ⟨_, by simp only [cell, o, write_keeps hw v, Option.map_some], rfl⟩
    · unfold second; rw [s.1, s.2]; exact (before_append hap hw (x.pc + i.size)).2

/-- `i` adds an immediate or a cell at fp to the cell before ap. -/
def Sums (i : Instruction) : Prop :=
  i.extension = .none ∧ i.opcode = .assertEq ∧ i.jump = .next ∧ i.bump = .one ∧ i.dst = 0 ∧ i.dstReg = .ap ∧
    i.result = .add ∧ i.op0Reg = .ap ∧ i.op0 = -1 ∧ (i.source = .imm ∧ i.op1 = 1 ∨ i.source = .fp)

instance (i : Instruction) : Decidable (Sums i) := by unfold Sums; infer_instance

def word (n : Nat) : Value := .num (Fin.ofNat P n)

/-- `w` is added each time, `x.2` is the last sum. It stops before a sum that
needs more than one word. This sum is made in the field, so `sum_append` would
hold without that guard. `word_sum` says why C, which adds words, needs it. -/
def sum (p : Program) (i : Instruction) (w : Nat) (x : Locals × Nat) : Option (Locals × Nat) :=
  if again p i (word w) x.1.pc ∧ x.1.out.read x.1.ap = none ∧ x.1.ap + 1 < 2^64 ∧ x.1.pc + 2 < 2^64 ∧
      x.2 + w < 2^64 then
    (x.1.out.write x.1.ap (word (x.2 + w))).toOption.map fun out =>
      ({x.1 with pc := x.1.pc + i.size, ap := x.1.ap + 1, out}, x.2 + w)
  else none

/-- C adds two words and stops if the result is smaller than the first. This is
exactly the guard of `sum`, and up to there the word is the sum in the field. -/
theorem word_sum (x w : BitVec 64) :
    (¬ x + w < x ↔ x.toNat + w.toNat < 2^64) ∧
      (¬ x + w < x → plus (word x.toNat) (word w.toNat) = .ok (word (x + w).toNat)) := by
  have hx := x.isLt
  have hw := w.isLt
  have guard : ¬ x + w < x ↔ x.toNat + w.toNat < 2^64 := by
    rw [BitVec.lt_def, BitVec.toNat_add]; omega
  refine ⟨guard, fun h => ?_⟩
  rw [BitVec.toNat_add, Nat.mod_eq_of_lt (guard.mp h)]
  unfold plus word
  exact congrArg (fun z => Except.ok (Value.num z)) (Fin.ext (by simp [Fin.ofNat, Fin.add_def]))

def SumInv (p : Program) (i : Instruction) (w : Nat) (x : Locals × Nat) : Prop :=
  AppendInv p x.1 ∧ Sums i ∧ (i.source ≠ .imm → second p x.1 i = some (word w)) ∧ before_ x.1 = some (word x.2)

theorem sum_append {p : Program} {i : Instruction} {w : Nat} {x y : Locals × Nat} (inv : SumInv p i w x)
    (h : sum p i w x = some y) : append p x.1 = some y.1 ∧
      (i.source ≠ .imm → second p y.1 i = some (word w)) ∧ before_ y.1 = some (word y.2) := by
  obtain ⟨_, ⟨ext, op, jump, bump, dst, dreg, res, oreg, op0, src⟩, held, last⟩ := inv
  unfold sum at h
  split at h
  case isFalse => cases h
  next ok =>
  obtain ⟨span, empty, hap, hpc, fits⟩ := ok
  simp only [again, Bool.and_eq_true, decide_eq_true_eq, Bool.or_eq_true] at span
  simp only [Option.map_eq_some_iff] at h
  obtain ⟨out, hw, rfl⟩ := h
  have hb : second p x.1 i = some (word w) := by
    by_cases e : i.source = .imm
    · have one : i.op1 = 1 := by rcases src with s | s <;> simp_all
      unfold second; rw [e]; simp only [one, if_true]
      rcases span.2 with n | n
      · exact absurd e (by simpa using n)
      · exact n
    · exact held e
  have added : plus (word x.2) (word w) = .ok (word (x.2 + w)) := by
    unfold plus word
    exact congrArg (fun z => Except.ok (Value.num z)) (Fin.ext (by simp [Fin.ofNat, Fin.add_def]))
  obtain ⟨⟨k, a⟩, hc, ha⟩ := Option.map_eq_some_iff.mp last
  simp only at ha; subst ha
  refine ⟨?_, ?_, (before_append hap (ok_of hw) (x.1.pc + i.size)).2⟩
  · simp only [append, span.1, Option.bind_eq_bind, Option.bind_some, ext, op, jump, bump, dst, dreg, empty, hap, hpc,
      and_self, if_true, hb, value, res, oreg, op0, reduceCtorEq, if_false, Locals.base, hc, result, added,
      Except.toOption, pure]
    simp only [Except.toOption] at hw
    rw [hw]; rfl
  · intro ne
    have hw := ok_of hw
    rcases src with s | s
    · exact absurd s.1 ne
    · have := held ne
      unfold second at this ⊢; rw [s] at this ⊢
      simp only [Option.map_eq_some_iff] at this ⊢
      obtain ⟨⟨k, v⟩, hc, e⟩ := this
      have ⟨o, v⟩ := cell_eq hc
      exact ⟨_, by simp only [cell, o, write_keeps hw v, Option.map_some], e⟩

/-! ### Calls, returns and jumps -/

/-- The parts of a step, one after another. -/
theorem step_parts {c : Config} {s t : State} {i : Instruction} {q : Places} {o : Operands} {m : Memory}
    (fetched : fetch c s = .ok i) (ext : i.extension = .none) (at_ : places s i = .ok q)
    (values : operands s i q = .ok o) (stored : store s.mem q o = .ok m)
    (fine : assertions s i o = .ok ()) (next : finish s i o m = .ok t) : step c s = .ok t := by
  simp only [step, fetched, bind, Except.bind, ext, at_, values, stored, fine, next]
  simp [pure, Except.pure]

/-- A step whose three operands have their values writes nothing. -/
theorem known_step {c : Config} {s t : State} {i : Instruction} {q : Places} {a b d : Value} {res : Option Value}
    (fetched : fetch c s = .ok i) (ext : i.extension = .none) (at_ : places s i = .ok q)
    (ha : valueAt s.mem 1 q.op0 = some a) (hb : valueAt s.mem q.op1Segment q.op1 = some b)
    (hd : valueAt s.mem 1 q.dst = some d) (hr : compute i a b = .ok res)
    (fine : assertions s i ⟨d, a, b, res⟩ = .ok ()) (next : finish s i ⟨d, a, b, res⟩ s.mem = .ok t) :
    step c s = .ok t := by
  have values : operands s i q = .ok ⟨d, a, b, res⟩ := by
    simp only [operands, ha, hb, hd, known, hr, bind, Except.bind, pure, Except.pure]
  have stored : store s.mem q ⟨d, a, b, res⟩ = .ok s.mem := by
    simp only [store, write_same ha, write_same hb, write_same hd, bind, Except.bind]
  exact step_parts fetched ext at_ values stored fine next

/-- An operand that a form does not use is written as [fp - 1]. -/
def Unused (r : Register) (o : Int) : Prop := r = .fp ∧ o = -1

instance (r : Register) (o : Int) : Decidable (Unused r o) := by unfold Unused; infer_instance

/-- Jumps by an immediate, and ap += immediate. Each has the cell [fp - 1]. -/
def Direct (p : Program) (s : State) (i : Instruction) : Prop :=
  Ready p s ∧ i.extension = .none ∧ i.opcode = .nop ∧ i.source = .imm ∧ i.op1 = 1 ∧ i.result = .op1 ∧
    Unused i.op0Reg i.op0 ∧ s.pc + 2 < 2^64

instance (p : Program) (s : State) (i : Instruction) : Decidable (Direct p s i) := by unfold Direct; infer_instance

theorem places_imm {s : State} {i : Instruction} {kd k0 k1 : Nat} (src : i.source = .imm) (one : i.op1 = 1)
    (hd : offset (s.base i.dstReg) i.dst = .ok kd) (h0 : offset (s.base i.op0Reg) i.op0 = .ok k0)
    (h1 : offset s.pc 1 = .ok k1) : places s i = .ok ⟨kd, k0, s.pcSegment, k1⟩ := by
  unfold places
  simp [hd, h0, src, one, h1, bind, Except.bind, pure, Except.pure]

theorem direct_places {p : Program} {s : State} {i : Instruction} {g : Segment} {kf kd : Nat} {vf b : Value}
    (form : Direct p s i) (hg : s.mem[1]? = some g) (frame : cell g s.fp (-1) = some (kf, vf))
    (hb : p.image.read (s.pc+1) = some b) (hd : offset (s.base i.dstReg) i.dst = .ok kd) :
    places s i = .ok ⟨kd, kf, 0, s.pc+1⟩ ∧ valueAt s.mem 1 kf = some vf ∧ valueAt s.mem 0 (s.pc+1) = some b := by
  obtain ⟨⟨seg, image⟩, ext, op, src, one, res, ⟨r0, o0⟩, hpc⟩ := form
  have ⟨o, v⟩ := cell_eq frame
  have next : offset s.pc 1 = .ok (s.pc + 1) := by unfold offset; rw [if_pos (by omega)]; congr 1
  refine ⟨?_, by unfold valueAt; rw [hg]; exact v, by unfold valueAt; rw [image]; exact hb⟩
  have o' : offset (s.base i.op0Reg) i.op0 = .ok kf := by rw [r0, o0]; exact o
  rw [places_imm src one hd o' next, seg]

theorem straight {s : State} {i : Instruction} (src : i.source = .imm) (hpc : s.pc + 2 < 2^64) :
    offset s.pc i.size = .ok (s.pc + 2) := by
  unfold Instruction.size offset; rw [if_pos src, if_pos (by omega)]; congr 1

def jump (p : Program) (s : State) : Option State := do
  let i ← p.plan s.pc
  let g ← s.mem[1]?
  if Direct p s i ∧ i.jump = .rel ∧ i.bump = .none ∧ Unused i.dstReg i.dst then
    let _ ← cell g s.fp (-1)
    match p.image.read (s.pc+1) with
    | some (.num n) => (move s.pc n).toOption.map fun to => {s with pc := to}
    | _ => none
  else none

theorem jump_exact {c : Config} {p : Program} (good : p.Good c) {s t : State} (h : jump p s = some t) :
    step c s = .ok t := by
  simp only [jump, Option.bind_eq_bind, Option.bind_eq_some_iff] at h
  obtain ⟨i, hi, g, hg, h⟩ := h
  split at h
  case isFalse => cases h
  next form =>
  obtain ⟨form, jmp, bump, rd, od⟩ := form
  simp only [Option.bind_eq_some_iff] at h
  obtain ⟨⟨kf, vf⟩, frame, h⟩ := h
  split at h
  case h_2 => cases h
  next n hb =>
  simp only [Option.map_eq_some_iff] at h
  obtain ⟨to, hto, rfl⟩ := h
  have ⟨hp, ha, hv⟩ := direct_places (kd := kf) form hg frame hb (by rw [rd, od]; exact (cell_eq frame).1)
  obtain ⟨⟨seg, image⟩, ext, op, src, one, res, _, hpc⟩ := form
  refine known_step (planned good seg image hi) ext hp ha hv ha
    (res := some (.num n)) (by simp only [compute, jmp, res]) (by simp only [assertions, op]) ?_
  simp only [finish, nextFp, op, nextAp, bump, nextPc, jmp, ok_of hto, Except.map, bind, Except.bind, pure, Except.pure]

def branch (p : Program) (s : State) : Option State := do
  let i ← p.plan s.pc
  let g ← s.mem[1]?
  if Direct p s i ∧ i.jump = .jnz ∧ i.bump ≠ .add ∧ s.ap + 1 < 2^64 then
    let _ ← cell g s.fp (-1)
    let d ← cell g (s.base i.dstReg) i.dst
    match p.image.read (s.pc+1) with
    | some (.num n) => (move s.pc n).toOption.map fun to =>
      {s with pc := if d.2 = .num 0 then s.pc + 2 else to, ap := if i.bump = .one then s.ap + 1 else s.ap}
    | _ => none
  else none

theorem one_up {s : State} (hap : s.ap + 1 < 2^64) : offset s.ap 1 = .ok (s.ap + 1) := by
  unfold offset; rw [if_pos (by omega)]; exact congrArg Except.ok (by omega)

theorem branch_exact {c : Config} {p : Program} (good : p.Good c) {s t : State} (h : branch p s = some t) :
    step c s = .ok t := by
  simp only [branch, Option.bind_eq_bind, Option.bind_eq_some_iff] at h
  obtain ⟨i, hi, g, hg, h⟩ := h
  split at h
  case isFalse => cases h
  next form =>
  obtain ⟨form, jmp, bump, hap⟩ := form
  simp only [Option.bind_eq_some_iff] at h
  obtain ⟨⟨kf, vf⟩, frame, ⟨kd, d⟩, hd, h⟩ := h
  split at h
  case h_2 => cases h
  next n hb =>
  simp only [Option.map_eq_some_iff] at h
  obtain ⟨to, hto, rfl⟩ := h
  have ⟨od, vd⟩ := cell_eq hd
  have ⟨hp, ha, hv⟩ := direct_places form hg frame hb od
  obtain ⟨⟨seg, image⟩, ext, op, src, one, res, _, hpc⟩ := form
  refine known_step (planned good seg image hi) ext hp ha hv (by unfold valueAt; rw [hg]; exact vd)
    (res := none) (by simp only [compute, jmp]) (by simp only [assertions, op]) ?_
  have hbump : nextAp s i ⟨d, vf, .num n, none⟩ = .ok (if i.bump = .one then s.ap + 1 else s.ap) := by
    unfold nextAp; rw [op]
    cases e : i.bump <;> simp_all [one_up hap]
  have hnext : nextPc s i ⟨d, vf, .num n, none⟩ = .ok (s.pcSegment, if d = .num 0 then s.pc + 2 else to) := by
    unfold nextPc; rw [jmp]; dsimp only
    split
    · rw [straight src hpc]; rfl
    · rw [ok_of hto]; rfl
  simp only [finish, nextFp, op, hbump, hnext, bind, Except.bind, pure, Except.pure]

def advance (p : Program) (s : State) : Option State := do
  let i ← p.plan s.pc
  let g ← s.mem[1]?
  if Direct p s i ∧ i.jump = .next ∧ i.bump = .add ∧ Unused i.dstReg i.dst then
    let _ ← cell g s.fp (-1)
    match p.image.read (s.pc+1) with
    | some (.num n) => if s.ap + n.val < 2^64 then some {s with pc := s.pc + 2, ap := s.ap + n.val} else none
    | _ => none
  else none

/-- A sum of words that fits is the sum in the field. -/
theorem move_word {k : Nat} {n : Fp} (h : k + n.val < 2^64) : move k n = .ok (k + n.val) := by
  have big : (2:Nat)^64 < P := by decide
  have e : (Fin.ofNat P k + n).val = k + n.val := by
    rw [Fin.val_add]
    have : (Fin.ofNat P k).val = k := Nat.mod_eq_of_lt (by omega)
    rw [this]; exact Nat.mod_eq_of_lt (by omega)
  unfold move
  simp only [e, if_pos h]

theorem advance_exact {c : Config} {p : Program} (good : p.Good c) {s t : State} (h : advance p s = some t) :
    step c s = .ok t := by
  simp only [advance, Option.bind_eq_bind, Option.bind_eq_some_iff] at h
  obtain ⟨i, hi, g, hg, h⟩ := h
  split at h
  case isFalse => cases h
  next form =>
  obtain ⟨form, jmp, bump, rd, od⟩ := form
  simp only [Option.bind_eq_some_iff] at h
  obtain ⟨⟨kf, vf⟩, frame, h⟩ := h
  split at h
  case h_2 => cases h
  next n hb =>
  split at h <;> cases h
  next fits =>
  have ⟨hp, ha, hv⟩ := direct_places (kd := kf) form hg frame hb (by rw [rd, od]; exact (cell_eq frame).1)
  obtain ⟨⟨seg, image⟩, ext, op, src, one, res, _, hpc⟩ := form
  refine known_step (planned good seg image hi) ext hp ha hv ha
    (res := some (.num n)) (by simp only [compute, jmp, res]) (by simp only [assertions, op]) ?_
  have hbump : nextAp s i ⟨vf, vf, .num n, some (.num n)⟩ = .ok (s.ap + n.val) := by
    unfold nextAp; rw [op, bump]; exact move_word fits
  have hnext : nextPc s i ⟨vf, vf, .num n, some (.num n)⟩ = .ok (s.pcSegment, s.pc + 2) := by
    unfold nextPc; rw [jmp]; dsimp only; rw [straight src hpc]; rfl
  simp only [finish, nextFp, op, hbump, hnext, bind, Except.bind, pure, Except.pure]

/-- [fp - 1] has the address to go to and [fp - 2] the frame of the caller. -/
def ret (p : Program) (s : State) : Option State := do
  let i ← p.plan s.pc
  let g ← s.mem[1]?
  if Ready p s ∧ i.extension = .none ∧ i.opcode = .ret ∧ i.jump = .abs ∧ i.bump = .none ∧ i.result = .op1 ∧
      i.source = .fp ∧ i.op1 = -1 ∧ i.dstReg = .fp ∧ i.dst = -2 ∧ Unused i.op0Reg i.op0 then
    match cell g s.fp (-1), cell g s.fp (-2) with
    | some (_, .ptr t o), some (_, .ptr _ f) => some {s with pcSegment := t, pc := o, fp := f}
    | _, _ => none
  else none

theorem ret_exact {c : Config} {p : Program} (good : p.Good c) {s t : State} (h : ret p s = some t) :
    step c s = .ok t := by
  simp only [ret, Option.bind_eq_bind, Option.bind_eq_some_iff] at h
  obtain ⟨i, hi, g, hg, h⟩ := h
  split at h
  case isFalse => cases h
  next form =>
  obtain ⟨⟨seg, image⟩, ext, op, jmp, bump, res, src, o1, rd, od, r0, o0⟩ := form
  split at h
  case h_2 => cases h
  next k1 t' o k2 u f h1 h2 =>
  cases h
  have ⟨p1, v1⟩ := cell_eq h1
  have ⟨p2, v2⟩ := cell_eq h2
  have seen : ∀ k, valueAt s.mem 1 k = g.read k := fun k => by unfold valueAt; rw [hg]
  have hp : places s i = .ok ⟨k2, k1, 1, k1⟩ := by
    unfold places
    rw [src, rd, od, r0, o0, o1]
    simp only [State.base, p1, p2, bind, Except.bind, pure, Except.pure]
  refine known_step (planned good seg image hi) ext hp (by rw [seen]; exact v1) (by rw [seen]; exact v1)
    (by rw [seen]; exact v2) (res := some (.ptr t' o)) (by simp only [compute, jmp, res])
    (by simp only [assertions, op]) ?_
  simp only [finish, nextFp, op, nextAp, bump, nextPc, jmp, bind, Except.bind, pure, Except.pure]

/-- The frame of a call: the caller's fp, then the address to return to, after
the last cell in use. -/
def framed (g : Segment) (ap fp back : Nat) : Segment :=
  {g with cells := g.cells ++ Array.replicate (ap - g.cells.size) none ++ #[some (.ptr 1 fp), some (.ptr 0 back)]}

theorem read_past {g : Segment} {k : Nat} (h : g.cells.size ≤ k) : g.read k = none := by
  simp [Segment.read, Array.getD_eq_getD_getElem?, Array.getElem?_eq_none h]

/-- The definition writes the second cell first. The segment is the same. -/
theorem frame_writes {g : Segment} {ap fp back : Nat} (plain : g.range = false) (fresh : g.cells.size ≤ ap)
    (room : ap + 2 ≤ g.cap) :
    ∃ h, g.write (ap+1) (.ptr 0 back) = .ok h ∧ h.write ap (.ptr 1 fp) = .ok (framed g ap fp back) := by
  refine ⟨{g with cells := (g.cells ++ Array.replicate (ap+1 - g.cells.size) none).push (some (.ptr 0 back))}, ?_, ?_⟩
  · unfold Segment.write
    rw [read_past (by omega)]
    simp only [Segment.accepts, plain, Bool.not_false, Bool.true_or, Bool.not_true, Bool.false_eq_true, if_false]
    rw [if_neg (by omega), if_neg (by omega)]
  · have size : (g.cells ++ Array.replicate (ap+1 - g.cells.size) none).size = ap+1 := by simp; omega
    have hole : Segment.read ({g with cells :=
        (g.cells ++ Array.replicate (ap+1 - g.cells.size) none).push (some (.ptr 0 back))} : Segment) ap = none := by
      simp only [Segment.read, Array.getD_eq_getD_getElem?]
      rw [Array.getElem?_push, if_neg (by omega), Array.getElem?_append_right fresh, Array.getElem?_replicate]
      split <;> rfl
    unfold Segment.write
    rw [hole]
    simp only [Segment.accepts, plain, Bool.not_false, Bool.true_or, Bool.not_true, Bool.false_eq_true, if_false,
      Array.size_push, size]
    rw [if_neg (by omega), if_pos (by omega)]
    unfold framed
    rw [plain]
    congr 2
    apply Array.ext_getElem?
    intro j
    rw [Array.getElem?_setIfInBounds]
    simp only [Array.size_push, size, Array.getElem?_push, Array.getElem?_append, Array.size_append,
      Array.size_replicate, Array.getElem?_replicate]
    by_cases a : j < g.cells.size
    · rw [if_neg (by omega), if_neg (by omega), if_pos a, if_pos (by omega), if_pos a]
    · by_cases b : j < ap
      · rw [if_neg (by omega), if_neg (by omega), if_neg a, if_pos (by omega), if_pos (by omega), if_neg a, if_pos (by omega)]
      · rw [if_neg (show ¬ j < g.cells.size + (ap - g.cells.size) by omega)]
        by_cases c : j = ap
        · subst c
          rw [if_pos rfl, if_pos (by omega), show j - (g.cells.size + (j - g.cells.size)) = 0 by omega]; rfl
        · rw [if_neg (by omega)]
          by_cases d : j = ap + 1
          · rw [if_pos d, show j - (g.cells.size + (ap - g.cells.size)) = 1 by omega]; rfl
          · rw [if_neg d, if_neg a, if_neg (by omega), Array.getElem?_eq_none (by simp; omega)]

theorem call_asserts {s : State} {i : Instruction} {o : Operands} {a : Value} (op : i.opcode = .call)
    (h : back s i = .ok a) (h0 : o.op0 = a) (h2 : o.dst = .ptr 1 s.fp) : assertions s i o = .ok () := by
  unfold assertions
  rw [op, h]
  exact if_pos ⟨h0, h2⟩

def call (p : Program) (s : State) : Option State := do
  let i ← p.plan s.pc
  let g ← s.mem[1]?
  if Ready p s ∧ i.extension = .none ∧ i.opcode = .call ∧ i.jump = .rel ∧ i.bump = .none ∧ i.result = .op1 ∧
      i.source = .imm ∧ i.op1 = 1 ∧ i.dst = 0 ∧ i.op0 = 1 ∧ i.dstReg = .ap ∧ i.op0Reg = .ap ∧
      g.range = false ∧ g.cells.size ≤ s.ap ∧ s.ap + 2 ≤ g.cap ∧ s.ap + 2 < 2^64 ∧ s.pc + 2 < 2^64 then
    match p.image.read (s.pc+1) with
    | some (.num n) => (move s.pc n).toOption.map fun to =>
      {s with pc := to, ap := s.ap + 2, fp := s.ap + 2,
              mem := s.mem.setIfInBounds 1 (framed g s.ap s.fp (s.pc + 2))}
    | _ => none
  else none

theorem call_exact {c : Config} {p : Program} (good : p.Good c) {s t : State} (h : call p s = some t) :
    step c s = .ok t := by
  simp only [call, Option.bind_eq_bind, Option.bind_eq_some_iff] at h
  obtain ⟨i, hi, g, hg, h⟩ := h
  split at h
  case isFalse => cases h
  next form =>
  obtain ⟨⟨seg, image⟩, ext, op, jmp, bump, res, src, o1, od, o0, rd, r0, plain, fresh, room, hap, hpc⟩ := form
  split at h
  case h_2 => cases h
  next n hb =>
  simp only [Option.map_eq_some_iff] at h
  obtain ⟨to, hto, rfl⟩ := h
  have seen : ∀ k, valueAt s.mem 1 k = g.read k := fun k => by unfold valueAt; rw [hg]
  have next : offset s.pc 1 = .ok (s.pc + 1) := by unfold offset; rw [if_pos (by omega)]; exact congrArg Except.ok (by omega)
  have p0 : offset s.ap 0 = .ok s.ap := by unfold offset; rw [if_pos (by omega)]; exact congrArg Except.ok (by omega)
  have p1 : offset s.ap 1 = .ok (s.ap + 1) := one_up (by omega)
  have p2 : offset s.ap 2 = .ok (s.ap + 2) := by unfold offset; rw [if_pos (by omega)]; exact congrArg Except.ok (by omega)
  have hp : places s i = .ok ⟨s.ap, s.ap + 1, 0, s.pc + 1⟩ := by
    rw [places_imm src o1 (by rw [rd, od]; exact p0) (by rw [r0, o0]; exact p1) next, seg]
  have hv : valueAt s.mem 0 (s.pc + 1) = some (.num n) := by unfold valueAt; rw [image]; exact hb
  have hback : back s i = .ok (.ptr 0 (s.pc + 2)) := by unfold back; rw [straight src hpc, seg]; rfl
  have values : operands s i ⟨s.ap, s.ap + 1, 0, s.pc + 1⟩ =
      .ok ⟨.ptr 1 s.fp, .ptr 0 (s.pc + 2), .num n, some (.num n)⟩ := by
    have a : ∀ d b, deduceOp0 s i d b = .ok (.ptr 0 (s.pc + 2)) := by
      intro d b; unfold deduceOp0; rw [op]; exact hback
    have d : ∀ r, deduceDst s i r = .ok (.ptr 1 s.fp) := by intro r; unfold deduceDst; rw [op]
    have r : compute i (.ptr 0 (s.pc + 2)) (.num n) = .ok (some (.num n)) := by unfold compute; rw [jmp, res]
    unfold operands
    simp only [seen, read_past fresh, read_past (show g.cells.size ≤ s.ap + 1 by omega), hv, known, a, d, r,
      bind, Except.bind, pure, Except.pure]
  obtain ⟨h, w1, w2⟩ := frame_writes (fp := s.fp) (back := s.pc + 2) plain fresh room
  have m1 := write_one hg w1
  have lt := (Array.getElem?_eq_some_iff.mp hg).1
  have m2 := write_one (m := s.mem.setIfInBounds 1 h) (t := 1) (g := h) (by simp [lt]) w2
  have stored : store s.mem ⟨s.ap, s.ap + 1, 0, s.pc + 1⟩ ⟨.ptr 1 s.fp, .ptr 0 (s.pc + 2), .num n, some (.num n)⟩ =
      .ok (s.mem.setIfInBounds 1 (framed g s.ap s.fp (s.pc + 2))) := by
    simp only [store, m1, write_same (memory_keeps m1 hv), m2, bind, Except.bind]
    simp
  have fine : assertions s i ⟨.ptr 1 s.fp, .ptr 0 (s.pc + 2), .num n, some (.num n)⟩ = .ok () :=
    call_asserts op hback rfl rfl
  have hnext : nextPc s i ⟨.ptr 1 s.fp, .ptr 0 (s.pc + 2), .num n, some (.num n)⟩ = .ok (s.pcSegment, to) := by
    unfold nextPc; rw [jmp]; dsimp only; rw [ok_of hto]; rfl
  have hfp : nextFp s i ⟨.ptr 1 s.fp, .ptr 0 (s.pc + 2), .num n, some (.num n)⟩ = .ok (s.ap + 2) := by
    unfold nextFp; rw [op]; exact p2
  have hbump : nextAp s i ⟨.ptr 1 s.fp, .ptr 0 (s.pc + 2), .num n, some (.num n)⟩ = .ok (s.ap + 2) := by
    unfold nextAp; rw [op, bump]; exact p2
  refine step_parts (planned good seg image hi) ext hp values stored fine ?_
  unfold finish
  rw [hfp, hbump, hnext]; rfl

/-! ### A comparison hint and the jump on its result

C takes both at once. It writes the bit for later reads, and jumps on the bit
that it holds. `take` is what the hint found. -/

def bit (take : Bool) : Value := if take then .num 1 else .num 0

def compareBranch (p : Program) (take : Bool) (s : State) : Option State := do
  let i ← p.plan s.pc
  let g ← s.mem[1]?
  if Direct p s i ∧ i.jump = .jnz ∧ i.bump ≠ .add ∧ s.ap + 1 < 2^64 then
    let _ ← cell g s.fp (-1)
    let k ← (offset (s.base i.dstReg) i.dst).toOption
    let out ← (g.write k (bit take)).toOption
    match p.image.read (s.pc+1) with
    | some (.num n) => (move s.pc n).toOption.map fun to =>
      {s with pc := if take then to else s.pc + 2, ap := if i.bump = .one then s.ap + 1 else s.ap,
              mem := s.mem.setIfInBounds 1 out}
    | _ => none
  else none

/-- The answer is that of the jump, after a hint that wrote the bit and nothing else. -/
theorem compare_branch_exact {c : Config} {p : Program} (good : p.Good c) {take : Bool} {s t : State}
    (h : compareBranch p take s = some t) : ∃ i k m, p.plan s.pc = some i ∧
      offset (s.base i.dstReg) i.dst = .ok k ∧ write s.mem 1 k (bit take) = .ok m ∧
      step c {s with mem := m} = .ok t := by
  simp only [compareBranch, Option.bind_eq_bind, Option.bind_eq_some_iff] at h
  obtain ⟨i, hi, g, hg, h⟩ := h
  split at h
  case isFalse => cases h
  next form =>
  simp only [Option.bind_eq_some_iff] at h
  obtain ⟨⟨kf, vf⟩, frame, k, hk, out, hw, h⟩ := h
  split at h
  case h_2 => cases h
  next n hb =>
  simp only [Option.map_eq_some_iff] at h
  obtain ⟨to, hto, rfl⟩ := h
  have hk := ok_of hk
  have hw := ok_of hw
  refine ⟨i, k, _, hi, hk, write_one hg hw, branch_exact good ?_⟩
  obtain ⟨⟨⟨seg, image⟩, rest⟩, more⟩ := form
  have direct : Direct p {s with mem := s.mem.setIfInBounds 1 out} i :=
    ⟨⟨seg, by dsimp only; rw [Array.getElem?_setIfInBounds_ne (by decide)]; exact image⟩, rest⟩
  have lt := (Array.getElem?_eq_some_iff.mp hg).1
  have stack : (s.mem.setIfInBounds 1 out)[1]? = some out := by simp [lt]
  have ⟨o, v⟩ := cell_eq frame
  have frame' : cell out s.fp (-1) = some (kf, vf) := by simp [cell, o, write_keeps hw v]
  have place : State.base {s with mem := s.mem.setIfInBounds 1 out} i.dstReg = s.base i.dstReg := by
    cases i.dstReg <;> rfl
  have found : cell out (s.base i.dstReg) i.dst = some (k, bit take) := by simp [cell, hk, write_reads hw]
  have zero : (bit take = .num 0) = (take = false) := by
    have ne : (1 : Fp) ≠ 0 := by decide
    cases take <;> simp [bit, ne]
  simp only [branch, hi, Option.bind_eq_bind, Option.bind_some, stack, direct, more.1, more.2.1, more.2.2, ne_eq,
    not_false_eq_true, and_self, if_true, frame', place,
    found, hb, ok_of hto, Except.toOption, Option.map_some, zero]
  cases take <;> rfl

/-- So the joined pair is one step of the run, hint included. -/
theorem compare_branch_run {c : Config} {p : Program} (good : p.Good c) {take : Bool} {s t : State}
    {stop : Option (Nat × Nat)} {hints : State → Except (Refusal × State) State}
    (h : compareBranch p take s = some t) (open_ : (machine c stop hints).exit s = false)
    (hint : ∀ i k m, p.plan s.pc = some i → offset (s.base i.dstReg) i.dst = .ok k →
      write s.mem 1 k (bit take) = .ok m → hints s = .ok {s with mem := m}) (n : Nat) :
    (machine c stop hints).run (n+1) s = ((machine c stop hints).run n t).add 1 := by
  obtain ⟨i, k, m, a, b, w, e⟩ := compare_branch_exact good h
  have before : (machine c stop hints).before s = .ok {s with mem := m} := hint i k m a b w
  have exec : (machine c stop hints).exec {s with mem := m} = .ok t := by simp only [machine, e]
  simp only [Machine.run, open_, before, Machine.then, exec, Bool.false_eq_true, if_false]

end Spec.Groups

#print axioms Spec.Groups.write_reads
#print axioms Spec.Groups.memory_keeps
#print axioms Spec.Groups.equation_exact
#print axioms Spec.Groups.solve_exact
#print axioms Spec.Groups.group_exact
#print axioms Spec.Groups.prepared_bounds
#print axioms Spec.Groups.move_interval
#print axioms Spec.Groups.move_chunk
#print axioms Spec.Groups.prepared_exact
#print axioms Spec.Groups.load_exact
#print axioms Spec.Groups.copy_append
#print axioms Spec.Groups.word_sum
#print axioms Spec.Groups.sum_append
#print axioms Spec.Groups.jump_exact
#print axioms Spec.Groups.branch_exact
#print axioms Spec.Groups.advance_exact
#print axioms Spec.Groups.ret_exact
#print axioms Spec.Groups.call_exact
#print axioms Spec.Groups.compare_branch_exact
#print axioms Spec.Groups.compare_branch_run
