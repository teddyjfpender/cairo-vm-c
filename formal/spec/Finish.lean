import formal.spec.Class

/-! The end of a proof run: the end step, the padding, the unused cells and the
final addresses.

A proof run stops before the end loop, `jmp rel 0`. That jump runs once, which is
the last row that the STWO path takes. The padded path repeats this row until the
number of steps is a power of two and every unused cell has a place. Both are
prefixes of one endless run (`padded_run`, `unpadded_prefix`).

Sources: docs/programs.md, cairo-vm 4.0.0. The unused cells and the room of the
layouts `plain` and `small` are counted as cairo-vm 4.0.0 counts them. That a
prover accepts the result is not said here. -/
namespace Spec.Finish
open Spec.Field Spec.Block Spec.Step Spec.Class

variable {σ ε : Type}

/-! ### The end loop -/

/-- The word of `jmp rel <immediate>`. A 0 follows it. -/
def endWord : Fp := 0x010780017fff7fff

def endJump : Instruction :=
  ⟨-1, -1, 1, .fp, .fp, .imm, .op1, .rel, .none, .nop, .none⟩

theorem end_decodes : decode endWord.val = some endJump ∧ supported endJump = true := by decide

/-- pc is at the end loop, and [fp - 1] has a value, as in every canonical run. -/
def AtEnd (s : State) : Prop :=
  valueAt s.mem s.pcSegment s.pc = some (.num endWord) ∧ valueAt s.mem s.pcSegment (s.pc+1) = some (.num 0) ∧
    0 < s.fp ∧ (valueAt s.mem 1 (s.fp-1)).isSome ∧ s.pc + 1 < 2^64 ∧ s.fp < 2^64

instance (s : State) : Decidable (AtEnd s) := by unfold AtEnd; infer_instance

theorem end_step (c : Config) {s : State} (h : AtEnd s) : step c s = .ok s := by
  obtain ⟨code, zero, hfp, frame, hpc, lt⟩ := h
  obtain ⟨v, hv⟩ := Option.isSome_iff_exists.mp frame
  have fetched : fetch c s = .ok endJump := by
    unfold fetch; rw [code]; dsimp only
    rw [end_decodes.1]; dsimp only
    rw [end_decodes.2]; simp
  have down : offset s.fp (-1) = .ok (s.fp - 1) := by
    unfold offset; rw [if_pos (by omega)]; exact congrArg Except.ok (by omega)
  have next : offset s.pc 1 = .ok (s.pc + 1) := by
    unfold offset; rw [if_pos (by omega)]; exact congrArg Except.ok (by omega)
  have still : move s.pc 0 = .ok s.pc := by
    have := Groups.move_word (k := s.pc) (n := 0) (by simp; omega)
    simpa using this
  refine Groups.known_step (i := endJump) (res := some (.num 0)) fetched rfl
    (Groups.places_imm rfl rfl down down next) hv zero hv rfl rfl ?_
  unfold finish
  have a : nextFp s endJump ⟨v, v, .num 0, some (.num 0)⟩ = .ok s.fp := rfl
  have b : nextAp s endJump ⟨v, v, .num 0, some (.num 0)⟩ = .ok s.ap := rfl
  have d : nextPc s endJump ⟨v, v, .num 0, some (.num 0)⟩ = .ok (s.pcSegment, s.pc) := by
    show (move s.pc 0).map (s.pcSegment, ·) = _
    rw [still]; rfl
  rw [a, b, d]; rfl

/-! ### Going on after the end -/

/-- A state that steps to itself gives the same row for ever. -/
theorem still {ρ : Type} (m : Machine σ ε) (seen : σ → ρ) {s : σ} (open_ : m.exit s = false)
    (before : m.before s = .ok s) (exec : m.exec s = .ok s) (n : Nat) : ∀ log,
    (m.traced seen).run n (s, log) = ⟨n, (s, log ++ Array.replicate n (seen s)), none⟩ := by
  induction n with
  | zero => intro log; simp [Machine.run]
  | succ n ih =>
    intro log
    have h := ih (log.push (seen s))
    simp only [Machine.run, Machine.traced, open_, before, exec, Machine.then, Bool.false_eq_true, if_false] at h ⊢
    rw [h]
    simp only [Outcome.add, Nat.add_comm 1 n]
    congr 2
    simp [Array.replicate_succ']

/-- A run that ended at an exit goes on in the same way if that exit is taken away. -/
theorem without_exit {m o : Machine σ ε} (before : o.before = m.before) (exec : o.exec = m.exec)
    (open_ : ∀ s, o.exit s = false) (n : Nat) : ∀ s, (m.run n s).error = none →
    o.run (m.run n s).done s = ⟨(m.run n s).done, (m.run n s).state, none⟩ := by
  induction n with
  | zero => intro s _; rfl
  | succ n ih =>
    intro s
    simp only [Machine.run]
    split
    · intro _; rfl
    · cases hb : m.before s with
      | error p => intro h; simp at h
      | ok t =>
        simp only [Machine.then]
        cases he : m.exec t with
        | error p => intro h; simp at h
        | ok u =>
          intro h
          simp only [Outcome.add] at h ⊢
          rw [Nat.add_comm 1, Machine.run, open_, before, hb]
          simp only [Bool.false_eq_true, if_false, Machine.then, exec, he, ih u h, Outcome.add, Nat.add_comm 1]

/-- The rows up to the end, then the row of the end loop up to `steps` rows. -/
def padded (rows : Array Row) (last : Row) (steps : Nat) : Array Row :=
  rows ++ Array.replicate (steps - rows.size) last

/-- The rows up to the end and the one of the end step: what the STWO path takes. -/
def unpadded (rows : Array Row) (last : Row) : Array Row := rows.push last

/-- THE PADDED TRACE IS THE TRACE OF A LONGER RUN. When a run stopped before the
end loop, the padded rows are those of single steps without that stop, for every
number of steps that is at least as large. The state does not change any more. -/
theorem padded_run (c : Config) (finish : Nat × Nat) (n : Nat) (s : State) {k : Nat} {t : State} {rows : Array Row}
    (run : ((machine c (some finish)).traced row).run n (s, #[]) = ⟨k, (t, rows), none⟩) (ended : AtEnd t)
    (steps : Nat) (enough : k ≤ steps) :
    ((machine c none).traced row).run steps (s, #[]) = ⟨steps, (t, padded rows (row t) steps), none⟩ := by
  have size : rows.size = k := by
    have := (traced_run (machine c (some finish)) row n s #[])
    rw [run] at this
    have a : k = ((machine c (some finish)).run n s).done := by rw [← this.1]; rfl
    simpa [← a] using this.2
  have free := without_exit (m := (machine c (some finish)).traced row) (o := (machine c none).traced row)
    rfl rfl (fun _ => rfl) n (s, #[]) (by rw [run])
  rw [run] at free
  have rest := still (machine c none) row (s := t) rfl rfl (by simp only [machine, end_step c ended]) (steps - k) rows
  rw [show steps = k + (steps - k) by omega, run_split, free]
  simp only [Option.isSome_none, Bool.false_eq_true, if_false, rest, Outcome.add, padded, size]
  rw [show k + (steps - k) - k = steps - k by omega]

/-- The unpadded trace is the beginning of every padded one. -/
theorem unpadded_prefix (rows : Array Row) (last : Row) {steps : Nat} (h : rows.size < steps) :
    ∃ more, padded rows last steps = unpadded rows last ++ Array.replicate more last := by
  refine ⟨steps - rows.size - 1, ?_⟩
  unfold padded unpadded
  rw [show steps - rows.size = (steps - rows.size - 1) + 1 by omega, Array.replicate_succ']
  apply Array.ext'
  simp

/-- Padding changes no row and repeats only the last one. -/
theorem padded_get (rows : Array Row) (last : Row) (steps j : Nat) (h : j < steps) :
    (padded rows last steps)[j]? = if j < rows.size then rows[j]? else some last := by
  unfold padded
  rw [Array.getElem?_append]
  split
  · rfl
  · rw [Array.getElem?_replicate, if_pos (by omega)]

/-! ### How many steps -/

/-- Double the number of steps until the run fits and `enough` says yes. -/
def double (enough : Nat → Bool) (used limit : Nat) : Nat → Nat → Option Nat
  | 0, _ => none
  | fuel+1, steps =>
    if used < steps ∧ enough steps then some steps
    else if limit < 2*steps then none
    else double enough used limit fuel (2*steps)

/-- The answer is the smallest power of two that fits, and within the limit. -/
theorem double_least {enough : Nat → Bool} {used limit : Nat} (fuel : Nat) : ∀ start n, start ≤ limit →
    double enough used limit fuel start = some n →
    n ≤ limit ∧ used < n ∧ enough n ∧ ∃ k, n = start * 2^k ∧
      ∀ j, j < k → ¬(used < start * 2^j ∧ enough (start * 2^j)) := by
  induction fuel with
  | zero => intro _ _ _ h; cases h
  | succ fuel ih =>
    intro start n le h
    simp only [double] at h
    split at h
    · next ok => cases h; exact ⟨le, ok.1, ok.2, 0, by simp, fun j lt => absurd lt (by omega)⟩
    · next bad =>
      split at h
      · cases h
      · obtain ⟨a, b, d, k, e, least⟩ := ih (2*start) n (by omega) h
        have shift : ∀ j, 2 * start * 2^j = start * 2^(j+1) := by intro j; rw [Nat.pow_succ]; grind
        refine ⟨a, b, d, k+1, by rw [e, shift], fun j lt => ?_⟩
        cases j with
        | zero => simpa using bad
        | succ j => rw [← shift]; exact least j (by omega)

/-! ### Cells in use -/

/-- The three operand cells of the step that a row stands for. Memory is written
once, so they can be worked out from the memory at the end (`places_later`). A
Blake2s step uses more cells: [ap], its state, its message and its output. They
are not listed here, so `proof` refuses a run with such a step. -/
def cells (c : Config) (m : Memory) (r : Row) : List (Nat × Nat) :=
  let s : State := ⟨r.1, r.2.1, r.2.2.1, r.2.2.2, m⟩
  match fetch c s with
  | .ok i => match places s i with
    | .ok q => [(1, q.dst), (1, q.op0), (q.op1Segment, q.op1)]
    | .error _ => []
  | .error _ => []

def accessed (c : Config) (m : Memory) (rows : Array Row) : List (Nat × Nat) := rows.toList.flatMap (cells c m)

/-- Every value of m is in n. -/
def Later (m n : Memory) : Prop := ∀ t k v, valueAt m t k = some v → valueAt n t k = some v

theorem places_later {m n : Memory} (h : Later m n) (c : Config) (r : Row) {i : Instruction} {q : Places}
    (hi : fetch c ⟨r.1, r.2.1, r.2.2.1, r.2.2.2, m⟩ = .ok i)
    (hq : places ⟨r.1, r.2.1, r.2.2.1, r.2.2.2, m⟩ i = .ok q) :
    cells c n r = [(1, q.dst), (1, q.op0), (q.op1Segment, q.op1)] := by
  have f : fetch c ⟨r.1, r.2.1, r.2.2.1, r.2.2.2, n⟩ = .ok i := by
    unfold fetch at hi ⊢; dsimp only at hi ⊢
    cases hv : valueAt m r.1 r.2.1 with
    | none => rw [hv] at hi; cases hi
    | some v => rw [hv] at hi; rw [h _ _ _ hv]; exact hi
  have p : places ⟨r.1, r.2.1, r.2.2.1, r.2.2.2, n⟩ i = .ok q := by
    unfold places at hq ⊢
    have base : ∀ x, State.base ⟨r.1, r.2.1, r.2.2.1, r.2.2.2, n⟩ x = State.base ⟨r.1, r.2.1, r.2.2.1, r.2.2.2, m⟩ x := by
      intro x; cases x <;> rfl
    rw [base, base]
    cases hd : offset (State.base ⟨r.1, r.2.1, r.2.2.1, r.2.2.2, m⟩ i.dstReg) i.dst with
    | error e => rw [hd] at hq; cases hq
    | ok d =>
      cases h0 : offset (State.base ⟨r.1, r.2.1, r.2.2.1, r.2.2.2, m⟩ i.op0Reg) i.op0 with
      | error e => rw [hd, h0] at hq; cases hq
      | ok a =>
        rw [hd, h0] at hq
        simp only [bind, Except.bind] at hq ⊢
        cases src : i.source with
        | op0 =>
          simp only [src] at hq ⊢
          cases hv : valueAt m 1 a with
          | none => rw [hv] at hq; cases hq
          | some v => rw [hv] at hq; rw [h _ _ _ hv]; exact hq
        | imm => simp only [src] at hq ⊢; exact hq
        | fp => simp only [src] at hq ⊢; exact hq
        | ap => simp only [src] at hq ⊢; exact hq
  unfold cells
  simp only [f, p]

theorem writes_later {m n : Memory} {t i : Nat} {v : Value} (h : write m t i v = .ok n) : Later m n :=
  fun _ _ _ r => Groups.memory_keeps h r

theorem Later.trans {a b d : Memory} (h : Later a b) (g : Later b d) : Later a d := fun t k v r => g t k v (h t k v r)

theorem fold_later (l : List Nat) (t : Nat) (at_ : Nat → Nat) (value : Nat → Value) : ∀ m n : Memory,
    l.foldlM (fun mem k => write mem t (at_ k) (value k)) m = .ok n → Later m n := by
  induction l with
  | nil => intro m n h; cases h; exact fun _ _ _ r => r
  | cons k l ih =>
    intro m n h
    simp only [List.foldlM_cons, bind, Except.bind] at h
    split at h
    · cases h
    · next hw => exact (writes_later hw).trans (ih _ _ h)

theorem finish_memory {s t : State} {i : Instruction} {o : Operands} {m : Memory} (h : finish s i o m = .ok t) :
    t.mem = m := by
  simp only [finish, bind, Except.bind] at h
  split at h; · cases h
  split at h; · cases h
  split at h; · cases h
  cases h; rfl

theorem store_later {m n : Memory} {q : Places} {o : Operands} (h : store m q o = .ok n) : Later m n := by
  simp only [store, bind, Except.bind] at h
  split at h; · cases h
  next a =>
  split at h; · cases h
  next b => exact ((writes_later a).trans (writes_later b)).trans (writes_later h)

theorem bind_ok {ε α β : Type} {e : Except ε α} {f : α → Except ε β} {b : β} (h : e.bind f = .ok b) :
    ∃ a, e = .ok a ∧ f a = .ok b := by
  cases e with
  | error x => cases h
  | ok a => exact ⟨a, rfl, h⟩

theorem blake_later {s : State} {o : Operands} {last : Bool} {n : Memory} (h : blake s o last = .ok n) :
    Later s.mem n := by
  unfold blake at h
  obtain ⟨_, _, h⟩ := bind_ok h
  obtain ⟨_, _, h⟩ := bind_ok h
  obtain ⟨_, _, h⟩ := bind_ok h
  split at h
  · cases h
  · cases h
  · obtain ⟨_, _, h⟩ := bind_ok h
    exact fold_later _ _ _ _ _ _ h

/-- A step keeps every value of the memory. -/
theorem step_later {c : Config} {s t : State} (h : step c s = .ok t) : Later s.mem t.mem := by
  unfold step at h
  cases hf : fetch c s with
  | error e => rw [hf] at h; cases h
  | ok i =>
    rw [hf] at h
    by_cases ext : i.extension = .qm31 ∨ (i.extension ≠ .none ∧ !c.blake)
    · simp only [bind, Except.bind, if_pos ext] at h; cases h
    cases hp : places s i with
    | error e => simp only [bind, Except.bind, if_neg ext, hp, pure, Except.pure] at h; cases h
    | ok q =>
      cases ho : operands s i q with
      | error e => simp only [bind, Except.bind, if_neg ext, hp, ho, pure, Except.pure] at h; cases h
      | ok o =>
        simp only [bind, Except.bind, if_neg ext, hp, ho, pure, Except.pure] at h
        by_cases plain : i.extension = .none
        · simp only [if_pos plain] at h
          split at h; · cases h
          next m hm =>
          split at h; · cases h
          rw [finish_memory h]; exact store_later hm
        · simp only [if_neg plain] at h
          split at h; · cases h
          next m hm =>
          split at h; · cases h
          rw [finish_memory h]; exact blake_later hm

theorem step_reads {c : Config} {s t : State} (h : step c s = .ok t) :
    ∃ i q, fetch c s = .ok i ∧ places s i = .ok q := by
  unfold step at h
  cases hf : fetch c s with
  | error e => rw [hf] at h; cases h
  | ok i =>
    rw [hf] at h
    by_cases ext : i.extension = .qm31 ∨ (i.extension ≠ .none ∧ !c.blake)
    · simp only [bind, Except.bind, if_pos ext] at h; cases h
    cases hp : places s i with
    | error e => simp only [bind, Except.bind, if_neg ext, hp, pure, Except.pure] at h; cases h
    | ok q => exact ⟨i, q, rfl, hp⟩

theorem run_later (c : Config) (stop : Option (Nat × Nat)) (n : Nat) : ∀ s,
    Later s.mem ((machine c stop).run n s).state.mem := by
  induction n with
  | zero => intro s _ _ _ r; exact r
  | succ n ih =>
    intro s
    simp only [Machine.run, machine]
    split
    · exact fun _ _ _ r => r
    · simp only [Machine.then]
      cases h : step c s with
      | error e => exact fun _ _ _ r => r
      | ok t => exact (step_later h).trans (ih t)

/-- THE CELLS CAN BE COUNTED AFTERWARDS. For row j of a run without hints, the
memory at the end gives the same three cells as the memory before step j. -/
theorem cells_final (c : Config) (stop : Option (Nat × Nat)) (n : Nat) (s : State) (j : Nat)
    (h : j < ((machine c stop).run n s).done) :
    let u := ((machine c stop).run j s).state
    (((machine c stop).traced row).run n (s, #[])).state.2[j]? = some (row u) ∧
      ∃ i q, fetch c u = .ok i ∧ places u i = .ok q ∧
        cells c ((machine c stop).run n s).state.mem (row u) = [(1, q.dst), (1, q.op0), (q.op1Segment, q.op1)] := by
  intro u
  obtain ⟨t, ht, hr⟩ := Trace.row_at (machine c stop) row n s j h
  cases ht
  refine ⟨hr, ?_⟩
  have low : ∀ n s, ((machine c stop).run n s).done ≤ n := by
    intro n
    induction n with
    | zero => intro s; exact Nat.le_refl 0
    | succ n ih =>
      intro s
      simp only [Machine.run, machine]
      split
      · exact Nat.zero_le _
      · simp only [Machine.then]
        cases step c s with
        | error e => exact Nat.zero_le _
        | ok t => have := ih t; simp only [Outcome.add, machine] at this ⊢; omega
  have hj : j ≤ n := by have := low n s; omega
  have cut := run_split (machine c stop) j (n-j) s
  rw [show j + (n-j) = n by omega] at cut
  split at cut
  · rw [cut] at h; have := low j s; omega
  · have hd := low j s
    rw [cut] at h ⊢
    have later : Later u.mem ((machine c stop).run (n-j) u).state.mem := run_later c stop (n-j) u
    have more : 0 < ((machine c stop).run (n-j) u).done := by
      simp only [Outcome.add] at h
      exact Nat.pos_of_ne_zero fun z => by
        have : ((machine c stop).run (n-j) ((machine c stop).run j s).state).done = 0 := z
        omega
    have stepped : ∃ v, step c u = .ok v := by
      cases e : n - j with
      | zero => rw [e] at more; exact absurd more (by simp [Machine.run])
      | succ k =>
        rw [e] at more
        simp only [Machine.run, machine] at more
        split at more
        · exact absurd more (by simp)
        · simp only [Machine.then] at more
          cases hs : step c u with
          | error e => rw [hs] at more; exact absurd more (by simp)
          | ok v => exact ⟨v, rfl⟩
    obtain ⟨v, hv⟩ := stepped
    obtain ⟨i, q, hi, hq⟩ := step_reads hv
    exact ⟨i, q, hi, hq, places_later later c (row u) hi hq⟩

/-- Whether a row is that of an instruction with an extension. -/
def extended (c : Config) (m : Memory) (r : Row) : Bool :=
  match fetch c ⟨r.1, r.2.1, r.2.2.1, r.2.2.2, m⟩ with
  | .ok i => i.extension ≠ .none
  | .error _ => false

/-- Cells below the sizes that no step used. A segment that no step used at all
has none. Segment 0 is the program and always counts as used. -/
def holes (sizes : List Nat) (used : List (Nat × Nat)) : Nat :=
  ((List.range sizes.length).map fun t =>
    if t = 0 || used.all (fun a => a.1 ≠ t) then 0
    else (List.range (sizes.getD t 0)).countP fun k => !used.contains (t, k)).sum

/-- Only the set of cells matters. -/
theorem holes_congr {sizes : List Nat} {a b : List (Nat × Nat)} (h : ∀ x, x ∈ a ↔ x ∈ b) : holes sizes a = holes sizes b := by
  have all : ∀ t : Nat, (a.all fun x => x.1 ≠ t) = (b.all fun x => x.1 ≠ t) := by
    intro t; rw [Bool.eq_iff_iff]; simp only [List.all_eq_true]
    exact ⟨fun f x hx => f x ((h x).mpr hx), fun f x hx => f x ((h x).mp hx)⟩
  have has : ∀ x, a.contains x = b.contains x := by
    intro x; rw [Bool.eq_iff_iff]; simp only [List.contains_iff_mem, h x]
  unfold holes
  simp only [all, has]

/-- Padding uses no other cells than the end step does. -/
theorem padding_holes (c : Config) (m : Memory) (sizes : List Nat) (rows : Array Row) (last : Row) {steps : Nat}
    (h : rows.size < steps) : holes sizes (accessed c m (padded rows last steps)) =
      holes sizes (accessed c m (unpadded rows last)) := by
  obtain ⟨more, e⟩ := unpadded_prefix rows last h
  refine holes_congr fun x => ?_
  rw [e]
  simp only [accessed, unpadded, List.mem_flatMap, Array.toList_append, Array.toList_push, Array.toList_replicate,
    List.mem_append, List.mem_singleton, List.mem_replicate]
  constructor
  · rintro ⟨r, (hr | ⟨_, rfl⟩), hx⟩
    · exact ⟨r, hr, hx⟩
    · exact ⟨r, .inr rfl, hx⟩
  · rintro ⟨r, hr, hx⟩
    exact ⟨r, .inl hr, hx⟩

/-! ### Final addresses -/

/-- Segments stand one after another from address 1. -/
def base (sizes : List Nat) (t : Nat) : Nat := 1 + (sizes.take t).sum

theorem base_next {sizes : List Nat} {t : Nat} (h : t < sizes.length) :
    base sizes (t+1) = base sizes t + sizes[t] := by
  unfold base; rw [List.take_succ_eq_append_getElem h]
  simp [-List.take_append_getElem]; omega

theorem base_mono (sizes : List Nat) {t u : Nat} (h : t ≤ u) : base sizes t ≤ base sizes u := by
  unfold base
  obtain ⟨d, rfl⟩ := Nat.exists_eq_add_of_le h
  rw [List.take_add]; simp

/-- RELOCATION KEEPS CELLS APART. Two cells inside their segments with the same
final address are the same cell. -/
theorem apart {sizes : List Nat} {t u i j : Nat} (ht : t < sizes.length) (hu : u < sizes.length)
    (hi : i < sizes[t]) (hj : j < sizes[u]) (e : base sizes t + i = base sizes u + j) : t = u ∧ i = j := by
  have order : ∀ {t u i j : Nat} (ht : t < sizes.length), i < sizes[t] → t < u → base sizes t + i < base sizes u + j := by
    intro t u i j ht hi lt
    have := base_next ht
    have := base_mono sizes (show t+1 ≤ u from lt)
    omega
  rcases Nat.lt_trichotomy t u with lt | rfl | lt
  · have := order (j := j) ht hi lt; omega
  · exact ⟨rfl, by omega⟩
  · have := order (j := i) hu hj lt; omega

/-- Final addresses run from 1 to the number of cells. -/
theorem in_range {sizes : List Nat} {t i : Nat} (ht : t < sizes.length) (hi : i < sizes[t]) :
    1 ≤ base sizes t + i ∧ base sizes t + i ≤ sizes.sum := by
  have a := base_next ht
  have b := base_mono sizes (show t+1 ≤ sizes.length from ht)
  have d : base sizes sizes.length = 1 + sizes.sum := by unfold base; rw [List.take_length]
  have : 1 ≤ base sizes t := by unfold base; omega
  omega

/-- A pointer becomes the number of the cell it points to. -/
def final (sizes : List Nat) : Value → Nat
  | .num n => n.val
  | .ptr t o => base sizes t + o

/-- ap, fp and pc of a row, in the order of the trace file. -/
def finalRow (sizes : List Nat) (r : Row) : Nat × Nat × Nat :=
  (base sizes 1 + r.2.2.1, base sizes 1 + r.2.2.2, base sizes r.1 + r.2.1)

/-- The cells that have a value, with their final addresses. -/
def finalMemory (sizes : List Nat) (m : Memory) : List (Nat × Nat) :=
  (List.range m.size).flatMap fun t =>
    (List.range (sizes.getD t 0)).filterMap fun k => (valueAt m t k).map fun v => (base sizes t + k, final sizes v)

/-! ### The two layouts -/

/-- The smallest and the largest offset of all instructions, each plus 2^15. -/
def span (c : Config) (m : Memory) (rows : Array Row) : Nat × Nat :=
  rows.foldl (init := (65535, 0)) fun (low, high) r =>
    match fetch c ⟨r.1, r.2.1, r.2.2.1, r.2.2.2, m⟩ with
    | .ok i =>
      let l := [i.dst, i.op0, i.op1].map fun d => (d + 2^15).toNat
      (l.foldl min low, l.foldl max high)
    | .error _ => (low, high)

/-- 13 of the 16 range check units of a step, and 2 of its 8 memory cells, are
left for gaps. The builtins of `small` take cells from these. -/
def room (small : Bool) (holes : Nat) (span : Nat × Nat) (steps : Nat) : Bool :=
  span.2 - span.1 ≤ 13*steps && (!small || 512 ≤ steps) &&
    holes ≤ 2*steps - (if small then 4*(steps/8) + 2*(steps/512) else 0)

/-- Cells for the unused builtins of `small`: Pedersen, range check, ECDSA. -/
def finalSizes (small : Bool) (sizes : List Nat) (steps : Nat) : List Nat :=
  if small then sizes.take 3 ++ [3*(steps/8), steps/8, 2*(steps/512)] else sizes

structure Report where
  used : Nat               -- steps before the end loop
  steps : Nat
  holes : Nat
  span : Nat × Nat
  sizes : List Nat
  rows : Array Row
  state : State

/-- A proof run: to the end loop within the limit, then the numbers and the rows.
Like C it refuses a program that ran a Blake2s step, whose cells are not counted. -/
def proof (c : Config) (small : Bool) (finish : Nat × Nat) (limit : Nat) (s : State) : Except Refusal Report :=
  let o := ((machine c (some finish)).traced row).loop limit 0 (s, #[])
  match o.error with
  | some e => .error e
  | none =>
    let t := o.state.1
    let rows := o.state.2
    if limit ≤ o.done ∨ limit = 0 then .error .limit
    else if ¬ AtEnd t then .error .instruction
    else if rows.any (extended c t.mem) then .error .instruction
    else
      let all := unpadded rows (row t)
      let sizes := t.mem.toList.map (·.cells.size)
      let gaps := holes sizes (accessed c t.mem all)
      let offsets := span c t.mem all
      match double (room small gaps offsets) o.done limit 64 1 with
      | none => .error .limit
      | some steps => .ok ⟨o.done, steps, gaps, offsets, finalSizes small sizes steps, padded rows (row t) steps, t⟩

/-- WHAT A PROOF RUN HANDS OUT. Its rows are those of a run of single steps that
knows no stop, as many as the smallest power of two with room, and the state is
the one where the program ended. -/
theorem proof_rows {c : Config} {small : Bool} {finish : Nat × Nat} {limit : Nat} {s : State} {r : Report}
    (h : proof c small finish limit s = .ok r) :
    ((machine c none).traced row).run r.steps (s, #[]) = ⟨r.steps, (r.state, r.rows), none⟩ ∧
      r.used < r.steps ∧ r.steps ≤ limit ∧ room small r.holes r.span r.steps ∧
      (∃ k, r.steps = 2^k ∧ ∀ j, j < k → ¬(r.used < 2^j ∧ room small r.holes r.span (2^j))) := by
  unfold proof at h
  rw [loop_eq] at h
  have zero : ∀ o : Outcome (State × Array Row) Refusal, o.add 0 = o := by intro o; simp [Outcome.add]
  rw [zero] at h
  generalize run : ((machine c (some finish)).traced row).run limit (s, #[]) = o at h
  obtain ⟨k, ⟨t, rows⟩, e⟩ := o
  dsimp only at h
  cases e with
  | some e => cases h
  | none =>
    dsimp only at h
    split at h; · cases h
    next inside =>
    split at h; · cases h
    next ended =>
    split at h; · cases h
    split at h; · cases h
    next steps hs =>
    cases h
    obtain ⟨a, b, d, j, e, least⟩ := double_least 64 1 steps (by omega) hs
    refine ⟨padded_run c finish limit s run (Decidable.not_not.mp ended) steps (by omega), b, a, d, j, by simpa using e, ?_⟩
    intro i lt; simpa using least i lt

end Spec.Finish

#print axioms Spec.Finish.end_step
#print axioms Spec.Finish.padded_run
#print axioms Spec.Finish.unpadded_prefix
#print axioms Spec.Finish.padded_get
#print axioms Spec.Finish.double_least
#print axioms Spec.Finish.places_later
#print axioms Spec.Finish.step_later
#print axioms Spec.Finish.cells_final
#print axioms Spec.Finish.padding_holes
#print axioms Spec.Finish.apart
#print axioms Spec.Finish.in_range
#print axioms Spec.Finish.proof_rows
