import formal.spec.Groups

/-! The class loop as one engine that writes rows (src/class_loop.h, and
`cvm_observe_hinted` in src/touch.c, which runs it with a buffer).

`class_rows_eq` is the theorem to know: for every program, limit, exit and set of
hints, the rows, the state, the number of steps and the error are those of single
steps, whichever shortcuts were taken. A row holds the registers of a step before
it runs. Inside a group they come from the locals of the loop, not from the state,
and that is what `Trace.loop_rows` asks to be the same. -/
namespace Spec.Class
open Spec.Field Spec.Block Spec.Step Spec.Shortcuts Spec.Groups Spec.Trace

/-- Segment and offset of pc, ap, fp. -/
abbrev Row := Nat × Nat × Nat × Nat

def row (s : State) : Row := (s.pcSegment, s.pc, s.ap, s.fp)

/-- The row of an interior step: segment and fp of the start of the group, with
the two registers that the loop keeps in locals. -/
def inner (x : Locals) : Row := (x.start.pcSegment, x.pc, x.ap, x.start.fp)

abbrev RowBlock := Block (Kept State Row) Refusal

/-- Sound next to the machine that logs a row before each instruction. -/
abbrev Exact (c : Config) (stop : Option (Nat × Nat)) (hints : State → Except (Refusal × State) State) (b : RowBlock) : Prop :=
  Sound ((machine c stop hints).traced row) (Kept.seen id) b

section
variable {c : Config} {p : Program} {stop : Option (Nat × Nat)} {hints : State → Except (Refusal × State) State}

/-! ### The loops -/

def appendRows (p : Program) (stop : Option (Nat × Nat)) : RowBlock :=
  Trace.loop (appendLoad p) (append p) (go p stop) (look 1) inner

theorem append_enter {s : State} {x : Locals} (h : appendLoad p s = some x) : AppendInv p x ∧ look 1 x = s := by
  unfold appendLoad at h
  split at h
  · next g hg =>
    split at h <;> cases h
    next ok =>
    obtain ⟨⟨k, v⟩, hf⟩ := Option.isSome_iff_exists.mp ok.2.2
    obtain ⟨lt, rfl⟩ := Array.getElem?_eq_some_iff.mp hg
    exact ⟨⟨ok.1, ok.2.1, lt, k, v, hf⟩, by simp [look, set_self hg]⟩
  · cases h

theorem as_exec {s t : State} (h : step c s = .ok t) : (machine c stop hints).exec s = .ok t := by
  simp only [machine, h]

theorem append_rows (good : p.Good c) (quiet : Quiet p hints) : Exact c stop hints (appendRows p stop) :=
  loop_rows (look 1) (AppendInv p) row (fun _ _ h => append_enter h)
    (fun _ _ inv h => have ⟨i, e⟩ := append_exact good inv h; ⟨i, as_exec e⟩)
    (fun y inv => go_clear quiet 1 y inv.1) (fun _ _ => rfl) (fun _ _ => rfl)

def indirectRows (p : Program) (stop : Option (Nat × Nat)) : RowBlock := fun n s =>
  match target p s.state with
  | some (slot, t, o) => Trace.loop (indirectLoad p slot t o) (indirect p slot o) (go p stop) (look t) inner n s
  | none => none

theorem indirect_rows (good : p.Good c) (quiet : Quiet p hints) : Exact c stop hints (indirectRows p stop) := by
  intro n s out h
  unfold indirectRows at h
  split at h
  case h_2 => cases h
  next slot t o _ =>
  refine loop_rows (m := machine c stop hints) (view := id) (row := inner) (look t) (IndirectInv p slot t o) row ?_
    (fun _ _ inv h => have ⟨i, e⟩ := indirect_exact good inv h; ⟨i, as_exec e⟩)
    (fun y inv => go_clear quiet t y inv.1) (fun _ _ => rfl) (fun _ _ => rfl) n s out h
  intro s x h
  unfold indirectLoad at h
  split at h
  · next g out hg ho =>
    split at h <;> cases h
    next ok =>
    obtain ⟨lt, rfl⟩ := Array.getElem?_eq_some_iff.mp ho
    exact ⟨⟨ok.1, ok.2.1, ok.2.2.1, lt, g, hg, ok.2.2.2⟩, by simp [look, set_self ho]⟩
  · cases h

/-- Appends and subtractions that append, in any order. -/
def groupRows (p : Program) (stop : Option (Nat × Nat)) : RowBlock :=
  Trace.loop (appendLoad p) (group p) (go p stop) (look 1) inner

theorem group_rows (good : p.Good c) (quiet : Quiet p hints) : Exact c stop hints (groupRows p stop) :=
  loop_rows (look 1) (AppendInv p) row (fun _ _ h => append_enter h)
    (fun _ _ inv h => have ⟨i, e⟩ := group_exact good inv h; ⟨i, as_exec e⟩)
    (fun y inv => go_clear quiet 1 y inv.1) (fun _ _ => rfl) (fun _ _ => rfl)

def loadRows (p : Program) (stop : Option (Nat × Nat)) : RowBlock := fun n s =>
  match target p s.state with
  | some (slot, t, o) => Trace.loop (loadStart p slot t o) (load p slot t o) (go p stop) (look 1) inner n s
  | none => none

theorem load_rows (good : p.Good c) (quiet : Quiet p hints) : Exact c stop hints (loadRows p stop) := by
  intro n s out h
  unfold loadRows at h
  split at h
  case h_2 => cases h
  next slot t o _ =>
  refine loop_rows (m := machine c stop hints) (view := id) (row := inner) (look 1) (LoadInv p slot t o) row ?_
    (fun _ _ inv h => have ⟨i, e⟩ := load_exact good inv h; ⟨i, as_exec e⟩)
    (fun y inv => go_clear quiet 1 y inv.1) (fun _ _ => rfl) (fun _ _ => rfl) n s out h
  intro s x h
  unfold loadStart at h
  split at h
  · next g hg =>
    split at h <;> cases h
    next ok =>
    obtain ⟨lt, rfl⟩ := Array.getElem?_eq_some_iff.mp hg
    exact ⟨⟨ok.1.1, ok.1.2, lt, ok.2.1, ok.2.2⟩, by simp [look, set_self hg]⟩
  · cases h

/-- What a repeated instruction reads each time: its second operand, seen once. -/
def snapshot (p : Program) (s : State) : Option (Instruction × Value) := do
  let i ← p.plan s.pc
  let x ← appendLoad p s
  let b ← second p x i
  return (i, b)

def copyRows (p : Program) (stop : Option (Nat × Nat)) : RowBlock := fun n s =>
  match snapshot p s.state with
  | some (i, b) =>
    Trace.loop (fun s => (appendLoad p s).filter fun x => Copies i ∧ second p x i = some b)
      (copy p i b) (go p stop) (look 1) inner n s
  | none => none

theorem copy_rows (good : p.Good c) (quiet : Quiet p hints) : Exact c stop hints (copyRows p stop) := by
  intro n s out h
  unfold copyRows at h
  split at h
  case h_2 => cases h
  next i b _ =>
  refine loop_rows (m := machine c stop hints) (view := id) (row := inner) (look 1) (CopyInv p i b) row ?_ ?_
    (fun y inv => go_clear quiet 1 y inv.1.1) (fun _ _ => rfl) (fun _ _ => rfl) n s out h
  · intro s x h
    simp only [Option.filter_eq_some_iff, decide_eq_true_eq] at h
    have ⟨i, e⟩ := append_enter h.1
    exact ⟨⟨i, h.2.1, fun _ => h.2.2⟩, e⟩
  · intro x y inv h
    have ⟨a, held⟩ := copy_append inv h
    have ⟨i, e⟩ := append_exact good inv.1 a
    exact ⟨⟨i, inv.2.1, held⟩, as_exec e⟩

/-- C fills in the rows of a repeated copy after the copies, from the first row:
row j has pc + j * width and ap + j. -/
theorem copy_slots {i : Instruction} {b : Value} {n k at_ : Nat} {x y : Locals} {before after : Buffer Row}
    (h : Trace.chain (copy p i b) (go p stop) inner n x at_ before = some (k, y, after)) (j : Nat) (lt : j < k) :
    after (at_+j) = (x.start.pcSegment, x.pc + j * i.size, x.ap + j, x.start.fp) := by
  refine chain_slots (fun x j => ((x.start.pcSegment, x.pc + j * i.size, x.ap + j, x.start.fp) : Row))
    ?_ ?_ n x at_ before k y after h j lt
  · intro x; simp [inner]
  · intro x y j h
    unfold copy at h
    split at h
    · simp only [Option.map_eq_some_iff] at h
      obtain ⟨_, _, rfl⟩ := h
      simp only [Prod.mk.injEq, true_and, and_true]
      exact ⟨by rw [Nat.add_mul]; omega, by omega⟩
    · cases h

/-- `Value` as a word, for sums that are kept in one. -/
def asWord : Value → Option Nat
  | .num n => if n.val < 2^64 then some n.val else none
  | .ptr .. => none

theorem as_word {v : Value} {n : Nat} (h : asWord v = some n) : v = word n := by
  unfold asWord at h
  split at h
  · split at h <;> cases h
    next m _ => exact congrArg Value.num (Fin.ext (Nat.mod_eq_of_lt m.isLt).symm)
  · cases h

def sumRows (p : Program) (stop : Option (Nat × Nat)) : RowBlock := fun n s =>
  match (snapshot p s.state).bind fun (i, b) => (asWord b).map (i, ·) with
  | some (i, w) =>
    Trace.loop (fun s => do
        let x ← appendLoad p s
        let last ← (before_ x).bind asWord
        if Sums i ∧ second p x i = some (word w) then some (x, last) else none)
      (sum p i w) (fun x => go p stop x.1) (fun x => look 1 x.1) (fun x => inner x.1) n s
  | none => none

theorem sum_rows (good : p.Good c) (quiet : Quiet p hints) : Exact c stop hints (sumRows p stop) := by
  intro n s out h
  unfold sumRows at h
  split at h
  case h_2 => cases h
  next i w _ =>
  refine loop_rows (m := machine c stop hints) (view := id) (row := fun x : Locals × Nat => inner x.1)
    (fun x => look 1 x.1) (SumInv p i w) row ?_ ?_
    (fun y inv => go_clear quiet 1 y.1 inv.1.1) (fun _ _ => rfl) (fun _ _ => rfl) n s out h
  · intro s x h
    simp only [Option.bind_eq_bind, Option.bind_eq_some_iff] at h
    obtain ⟨y, hy, last, ⟨v, hv, hl⟩, h⟩ := h
    split at h <;> cases h
    next ok =>
    have ⟨i, e⟩ := append_enter hy
    exact ⟨⟨i, ok.1, fun _ => ok.2, by rw [hv, as_word hl]⟩, e⟩
  · intro x y inv h
    have ⟨a, held, last⟩ := sum_append inv h
    have ⟨i, e⟩ := append_exact good inv.1 a
    exact ⟨⟨i, inv.2.1, held, last⟩, as_exec e⟩

/-! ### One instruction at a time -/

def single (f : State → Option State) : RowBlock := Trace.loop some f (fun _ => false) id row

theorem single_rows {f : State → Option State} (exact : ∀ s t, f s = some t → step c s = .ok t) :
    Exact c stop hints (single f) :=
  loop_rows (look := id) (inv := fun _ => True) row (fun _ _ h => by cases h; exact ⟨trivial, rfl⟩)
    (fun s t _ h => ⟨trivial, as_exec (exact s t h)⟩) (fun _ _ h => by cases h) (fun _ _ => rfl) (fun _ _ => rfl)

/-- Calls, returns, jumps, advances and assertions. -/
def one (p : Program) (s : State) : Option State :=
  (call p s).or ((ret p s).or ((branch p s).or ((advance p s).or ((jump p s).or (equation p s)))))

theorem one_exact (good : p.Good c) (s t : State) (h : one p s = some t) : step c s = .ok t := by
  simp only [one, Option.or_eq_some_iff] at h
  rcases h with h | ⟨_, h | ⟨_, h | ⟨_, h | ⟨_, h | ⟨_, h⟩⟩⟩⟩⟩
  · exact call_exact good h
  · exact ret_exact good h
  · exact branch_exact good h
  · exact advance_exact good h
  · exact jump_exact good h
  · exact equation_exact good h

/-! ### Instructions that follow each other at once

A call and the return that it leads to, returns that land on returns, and an
adjustment with the jump behind it. C takes them without a return to the head of
its loop, and only if the next one has no hint, is no exit and has a step left. -/

def follows (p : Program) (stop : Option (Nat × Nat)) (s : State) : Bool :=
  s.pcSegment = 0 && !p.hinted s.pc && stop ≠ some (0, s.pc)

def oneAfterAnother (p : Program) (stop : Option (Nat × Nat)) : RowBlock :=
  Trace.loop some (one p) (follows p stop) id row

/-- ANY CHAIN OF SINGLE FORMS IS THAT OF THE PLAIN RUN, rows included. Every pair
of `run_class` is a chain that ends earlier, which `Block.mixed_eq` allows. -/
theorem chain_rows (good : p.Good c) (quiet : Quiet p hints) : Exact c stop hints (oneAfterAnother p stop) := by
  refine loop_rows (look := id) (inv := fun _ => True) row (fun _ _ h => by cases h; exact ⟨trivial, rfl⟩)
    (fun s t _ h => ⟨trivial, as_exec (one_exact good s t h)⟩) ?_ (fun _ _ => rfl) (fun _ _ => rfl)
  intro s _ h
  simp only [follows, Bool.and_eq_true, Bool.not_eq_true', decide_eq_true_eq] at h
  obtain ⟨⟨seg, hint⟩, halt⟩ := h
  exact ⟨by simp only [machine, id, seg, decide_eq_false_iff_not]; exact fun e => halt e.symm,
    quiet s seg hint⟩

/-! ### All of them -/

/-- After a group C goes on with the next instruction at once, if there is no
hint and no exit. -/
def next (p : Program) (stop : Option (Nat × Nat)) (s : Kept State Row) : Bool :=
  s.state.pcSegment = 0 && !p.hinted s.state.pc && stop ≠ some (0, s.state.pc)

/-- An answer that is too short to be worth it is not taken. -/
def atLeast (k : Nat) (b : RowBlock) : RowBlock := fun n s => (b n s).filter fun o => k ≤ o.done

theorem least_rows {b : RowBlock} (h : Exact c stop hints b) (k : Nat) : Exact c stop hints (atLeast k b) := by
  intro n s o e
  exact h n s o (Option.filter_eq_some_iff.mp e).1

theorem least_inside {b : RowBlock} (h : Inside b) (k : Nat) : Inside (atLeast k b) := by
  intro n s o e
  exact h n s o (Option.filter_eq_some_iff.mp e).1

/-- What C does with an instruction that is no append: a row of loads or stores
through one pointer, or single instructions one after another. It comes here from
the head of the loop and also straight after a group of appends. -/
def others (p : Program) (stop : Option (Nat × Nat)) : RowBlock :=
  either (loadRows p stop) (either (indirectRows p stop) (oneAfterAnother p stop))

def classBlock (p : Program) (stop : Option (Nat × Nat)) : RowBlock :=
  either (atLeast 4 (copyRows p stop)) (either (andThen (groupRows p stop) (others p stop) (next p stop)) (others p stop))

theorem class_rows (good : p.Good c) (quiet : Quiet p hints) : Exact c stop hints (classBlock p stop) := by
  have rest : Exact c stop hints (others p stop) :=
    (load_rows good quiet).either ((indirect_rows good quiet).either (chain_rows good quiet))
  refine (least_rows (copy_rows good quiet) 4).either (((group_rows good quiet).andThen rest _ ?_).either rest)
  intro s h
  simp only [next, Bool.and_eq_true, Bool.not_eq_true', decide_eq_true_eq] at h
  obtain ⟨⟨seg, hint⟩, halt⟩ := h
  refine ⟨?_, ?_⟩
  · simp only [Machine.traced, machine, Kept.seen, id, seg, decide_eq_false_iff_not]; exact fun e => halt e.symm
  · have := quiet s.state seg hint
    simp only [Machine.traced, machine, Kept.seen, id, this]

/-- NO SHORTCUT WRITES PAST THE ROOM. If the loop has n+1 steps left, the slots
that it may touch are the n+1 next ones, also when one shortcut follows another. -/
theorem class_inside (p : Program) (stop : Option (Nat × Nat)) : Inside (classBlock p stop) := by
  have rest : Inside (others p stop) := by
    refine Inside.either ?_ (Inside.either ?_ loop_inside)
    · intro n s o h
      unfold loadRows at h
      split at h
      · exact loop_inside n s o h
      · cases h
    · intro n s o h
      unfold indirectRows at h
      split at h
      · exact loop_inside n s o h
      · cases h
  refine (least_inside ?_ 4).either ((Inside.andThen loop_inside rest _).either rest)
  intro n s o h
  unfold copyRows at h
  split at h
  · exact loop_inside n s o h
  · cases h

end

/-- The engine. Its own steps and hints are those of the machine. -/
def engine (m : Machine State Refusal) (block : RowBlock) : Engine (Kept State Row) Refusal :=
  recorded ⟨m.before, m.exec, fun _ _ => none⟩ row block

theorem itself (f : State → Except (Refusal × State) State) : Same id f f := by
  intro s; simp only [id]; cases f s <;> rfl

/-- THE CLASS LOOP WITH ROWS IS THE PLAIN RUN WITH ROWS. -/
theorem class_rows_eq {c : Config} {p : Program} (good : p.Good c) (stop : Option (Nat × Nat))
    {hints : State → Except (Refusal × State) State} (quiet : Quiet p hints) (n : Nat) (s : State) (b : Buffer Row) :
    let m := machine c stop hints
    ((engine m (classBlock p stop)).run (fun x => m.exit x.state) n ⟨s, b, 0⟩).view (Kept.seen id) =
      (m.traced row).run n (s, #[]) := by
  intro m
  exact rows_eq m id ⟨m.before, m.exec, fun _ _ => none⟩ row row _ (fun _ => rfl) (itself _) (itself _)
    (class_rows good quiet) n s b

/-! ### A plan, and the run that the oracle makes -/

/-- The plan made from the image, and no hints. -/
def planOf (c : Config) (image : Segment) : Program where
  image := image
  plan pc := match image.read pc with
    | some (.num w) => (decode w.val).filter fun i => !c.strict || supported i
    | _ => none
  hinted _ := false

theorem plan_good (c : Config) (image : Segment) : (planOf c image).Good c := by
  intro pc i h
  simp only [planOf] at h
  split at h
  · next w hw =>
    simp only [Option.filter_eq_some_iff, Bool.or_eq_true, Bool.not_eq_true'] at h
    exact ⟨w, hw, h.1, fun s => h.2.resolve_left (by simp [s])⟩
  · cases h

/-- Also keeps how many steps each answer of the block had, and 1 for a step that
no shortcut took. -/
def notedEngine (c : Config) (stop : Option (Nat × Nat)) (image : Segment) : Engine (Kept State Row × Array Nat) Refusal :=
  let m := machine c stop
  let f := engine m (classBlock (planOf c image) stop)
  let lift (g : Kept State Row → Except (Refusal × Kept State Row) (Kept State Row)) :=
    fun x : Kept State Row × Array Nat => match g x.1 with
      | .error (e, t) => .error (e, t, x.2)
      | .ok t => .ok (t, x.2)
  ⟨lift f.before, fun x => (lift f.exec x).map fun y => (y.1, y.2.push 1), noted f.block⟩

def grouped (c : Config) (stop : Option (Nat × Nat)) (n : Nat) (s : State) : Outcome (Kept State Row × Array Nat) Refusal :=
  (notedEngine c stop (s.mem.getD 0 ⟨#[], 0, false⟩)).run
    (fun x => some (x.1.state.pcSegment, x.1.state.pc) = stop) n (⟨s, fun _ => (0, 0, 0, 0), 0⟩, #[])

/-- What the oracle computes with groups is what it computes without. -/
theorem grouped_eq (c : Config) (stop : Option (Nat × Nat)) (n : Nat) (s : State) :
    (grouped c stop n s).view (fun x => Kept.seen id x.1) = ((machine c stop).traced row).run n (s, #[]) := by
  have quiet : Quiet (planOf c (s.mem.getD 0 ⟨#[], 0, false⟩)) .ok := fun _ _ _ => rfl
  refine mixed_eq ((machine c stop).traced row) (fun x : Kept State Row × Array Nat => Kept.seen id x.1)
    (notedEngine c stop (s.mem.getD 0 ⟨#[], 0, false⟩)) ?_ ?_ (noted_sound (class_rows (plan_good c _) quiet)) n _
  · intro x
    have := prepare_same (m := machine c stop) (itself _) row x.1
    simp only [notedEngine, engine, recorded]
    rw [this]
    cases prepare (machine c stop).before x.1 <;> rfl
  · intro x
    have := execute_same (m := machine c stop) (itself _) row row (fun _ => rfl) x.1
    simp only [notedEngine, engine, recorded]
    rw [this]
    cases execute (machine c stop).exec row x.1 <;> rfl

end Spec.Class

#print axioms Spec.Class.append_rows
#print axioms Spec.Class.indirect_rows
#print axioms Spec.Class.group_rows
#print axioms Spec.Class.load_rows
#print axioms Spec.Class.copy_rows
#print axioms Spec.Class.copy_slots
#print axioms Spec.Class.sum_rows
#print axioms Spec.Class.single_rows
#print axioms Spec.Class.one_exact
#print axioms Spec.Class.chain_rows
#print axioms Spec.Class.least_rows
#print axioms Spec.Class.class_rows
#print axioms Spec.Class.class_inside
#print axioms Spec.Class.class_rows_eq
#print axioms Spec.Class.plan_good
#print axioms Spec.Class.grouped_eq
