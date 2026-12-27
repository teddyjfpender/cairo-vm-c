import formal.spec.Block

/-! The rows of a trace, when a block writes them into a buffer.

A trace has one row for each completed instruction, taken before it runs.
`Machine.traced` in Block.lean says it with a log that only grows. A fast engine
does it otherwise. The caller hands it a buffer. The engine writes the row of an
instruction into the next slot before it knows whether the instruction will
succeed, and a block writes the rows of its interior steps from its own locals.
What counts is the slots below the number of completed steps.

`rows_eq` says that both give the same rows, for every limit, exit and error, and
`row_at` says which row that is. This file knows nothing about Cairo. -/
namespace Spec.Trace
open Spec.Block

variable {σ ε γ δ ρ : Type}

abbrev Buffer (ρ : Type) := Nat → ρ

/-- Write slot k. -/
def put (b : Buffer ρ) (k : Nat) (r : ρ) : Buffer ρ := fun i => if i = k then r else b i

/-- The first n slots. -/
def filled (b : Buffer ρ) : Nat → Array ρ
  | 0 => #[]
  | n+1 => (filled b n).push (b n)

/-- What an engine holds: its state, the buffer, and how many rows count. -/
structure Kept (γ ρ : Type) where
  state : γ
  buffer : Buffer ρ
  count : Nat

/-- What the caller may look at. -/
def Kept.seen (view : γ → σ) (x : Kept γ ρ) : σ × Array ρ := (view x.state, filled x.buffer x.count)

theorem put_same (b : Buffer ρ) (k : Nat) (r : ρ) : put b k r k = r := by simp [put]

theorem put_other (b : Buffer ρ) {i k : Nat} (r : ρ) (h : i ≠ k) : put b k r i = b i := by simp [put, h]

/-- Rows depend on nothing but their own slots. -/
theorem filled_congr {b c : Buffer ρ} (n : Nat) (h : ∀ i, i < n → b i = c i) : filled b n = filled c n := by
  induction n with
  | zero => rfl
  | succ n ih => simp only [filled]; rw [ih fun i lt => h i (by omega), h n (by omega)]

/-- A row that was written for an instruction that then failed is not seen. -/
theorem stale (b : Buffer ρ) {n k : Nat} (r : ρ) (h : n ≤ k) : filled (put b k r) n = filled b n :=
  filled_congr n fun i lt => put_other b r (by omega)

theorem filled_size (b : Buffer ρ) (n : Nat) : (filled b n).size = n := by
  induction n with
  | zero => rfl
  | succ n ih => simp [filled, ih]

theorem filled_get (b : Buffer ρ) (n i : Nat) (h : i < n) : (filled b n)[i]? = some (b i) := by
  induction n with
  | zero => omega
  | succ n ih =>
    simp only [filled]
    rw [Array.getElem?_push, filled_size]
    split
    · next e => rw [e]
    · exact ih (by omega)

/-! ### Single steps -/

/-- Write the row, then try the instruction. A refusal leaves the row behind. -/
def execute (exec : γ → Except (ε × γ) γ) (row : γ → ρ) (x : Kept γ ρ) : Except (ε × Kept γ ρ) (Kept γ ρ) :=
  let b := put x.buffer x.count (row x.state)
  match exec x.state with
  | .error (e, t) => .error (e, ⟨t, b, x.count⟩)
  | .ok t => .ok ⟨t, b, x.count+1⟩

/-- Hints write no row. -/
def prepare (before : γ → Except (ε × γ) γ) (x : Kept γ ρ) : Except (ε × Kept γ ρ) (Kept γ ρ) :=
  match before x.state with
  | .error (e, t) => .error (e, {x with state := t})
  | .ok t => .ok {x with state := t}

theorem execute_same {view : γ → σ} {exec : γ → Except (ε × γ) γ} {m : Machine σ ε} (same : Same view exec m.exec)
    (row : γ → ρ) (seen : σ → ρ) (agree : ∀ s, row s = seen (view s)) :
    Same (Kept.seen view) (execute exec row) (m.traced seen).exec := by
  intro x
  have h := same x.state
  simp only [Machine.traced, execute, Kept.seen]
  rw [h]
  cases exec x.state with
  | error p => simp only [stale _ _ (Nat.le_refl _)]
  | ok t => simp only [filled, stale _ _ (Nat.le_refl _), put_same, agree]

theorem prepare_same {view : γ → σ} {before : γ → Except (ε × γ) γ} {m : Machine σ ε}
    (same : Same view before m.before) (seen : σ → ρ) :
    Same (Kept.seen view) (prepare before) (m.traced seen).before := by
  intro x
  have h := same x.state
  simp only [Machine.traced, prepare, Kept.seen]
  rw [h]
  cases before x.state <;> rfl

/-- An engine may also write the row before the hints. If they leave the
registers alone, it need not write it again. -/
theorem early (b : Buffer ρ) (n : Nat) {before : γ → Except (ε × γ) γ} {row : γ → ρ} {s t : γ}
    (keep : ∀ s t, before s = .ok t → row t = row s) (h : before s = .ok t) :
    put (put b n (row s)) n (row t) = put b n (row s) := by
  rw [keep s t h]; funext i; simp only [put]; split <;> rfl

/-! ### Blocks -/

/-- `Block.chain` with rows. The row of an instruction is written before the
instruction is tried, so the one that ends the block leaves its row behind. -/
def chain (one : δ → Option δ) (go : δ → Bool) (row : δ → ρ) :
    Nat → δ → Nat → Buffer ρ → Option (Nat × δ × Buffer ρ)
  | 0, x, at_, b => (one x).map fun y => (1, y, put b at_ (row x))
  | n+1, x, at_, b => (one x).map fun y =>
    let b := put b at_ (row x)
    if go y then match chain one go row n y (at_+1) b with
      | some (k, z, c) => (k+1, z, c)
      | none => (1, y, put b (at_+1) (row y))
    else (1, y, b)

def loop (load : γ → Option δ) (one : δ → Option δ) (go : δ → Bool) (publish : δ → γ) (row : δ → ρ) :
    Block (Kept γ ρ) ε := fun n t => do
  let x ← load t.state
  let (k, y, b) ← chain one go row n x t.count t.buffer
  return ⟨k, ⟨publish y, b, t.count + k⟩, none⟩

/-- The same iteration with the growing log of the traced machine. -/
def logged (one : δ → Option δ) (row : δ → ρ) (x : δ × Array ρ) : Option (δ × Array ρ) :=
  (one x.1).map fun y => (y, x.2.push (row x.1))

/-- The buffer holds the log, and the block touches no slot but those of the
steps it was allowed. -/
theorem chain_log (one : δ → Option δ) (go : δ → Bool) (row : δ → ρ) (n : Nat) : ∀ x at_ b,
    match chain one go row n x at_ b with
    | none => Block.chain (logged one row) (fun y => go y.1) n (x, filled b at_) = none
    | some (k, y, c) =>
      Block.chain (logged one row) (fun y => go y.1) n (x, filled b at_) = some (k, y, filled c (at_+k)) ∧
        k ≤ n+1 ∧ ∀ i, i < at_ ∨ at_+n < i → c i = b i := by
  induction n with
  | zero =>
    intro x at_ b
    simp only [chain, Block.chain, logged]
    cases one x with
    | none => rfl
    | some y =>
      simp only [Option.map_some, filled, stale _ _ (Nat.le_refl _), put_same]
      exact ⟨trivial, Nat.le_refl 1, fun i h => put_other b _ (by omega)⟩
  | succ n ih =>
    intro x at_ b
    simp only [chain, Block.chain, logged]
    cases one x with
    | none => rfl
    | some y =>
      have log : (filled b at_).push (row x) = filled (put b at_ (row x)) (at_+1) := by
        simp only [filled, stale _ _ (Nat.le_refl _), put_same]
      simp only [Option.map_some, log]
      by_cases g : go y = true
      case neg =>
        simp only [if_neg g]
        exact ⟨trivial, by omega, fun i h => put_other b _ (by omega)⟩
      case pos =>
        have h := ih y (at_+1) (put b at_ (row x))
        simp only [if_pos g]
        revert h
        cases chain one go row n y (at_+1) (put b at_ (row x)) with
        | none =>
          intro h
          simp only at h ⊢
          rw [h]
          refine ⟨by simp only [stale _ _ (Nat.le_refl _)], by omega, fun i h => ?_⟩
          rw [put_other _ _ (by omega), put_other _ _ (by omega)]
        | some r =>
          obtain ⟨k, z, c⟩ := r
          intro h
          simp only at h ⊢
          obtain ⟨eq, le, out⟩ := h
          rw [eq]
          refine ⟨by simp only [show at_+1+k = at_+(k+1) by omega], by omega, fun i h => ?_⟩
          rw [out i (by omega), put_other _ _ (by omega)]

/-- THE LOCAL LEMMA OF A LOOP, WITH ROWS. It asks what `loop_sound` asks, and that
the row made from the locals is the row of the state they stand for. -/
theorem loop_rows {m : Machine σ ε} {view : γ → σ}
    {load : γ → Option δ} {one : δ → Option δ} {go : δ → Bool} {publish : δ → γ} {row : δ → ρ}
    (look : δ → σ) (inv : δ → Prop) (seen : σ → ρ)
    (enter : ∀ t x, load t = some x → inv x ∧ look x = view t)
    (exact : ∀ x y, inv x → one x = some y → inv y ∧ m.exec (look x) = .ok (look y))
    (clear : ∀ y, inv y → go y = true → m.exit (look y) = false ∧ m.before (look y) = .ok (look y))
    (leave : ∀ y, inv y → view (publish y) = look y)
    (same : ∀ x, inv x → row x = seen (look x)) :
    Sound (m.traced seen) (Kept.seen view) (loop load one go publish row) := by
  have grown : Sound (m.traced seen) (fun x : γ × Array ρ => (view x.1, x.2))
      (Block.loop (fun t => (load t.1).map (·, t.2)) (logged one row) (fun y => go y.1)
        (fun y => (publish y.1, y.2))) := by
    refine loop_sound (fun y => (look y.1, y.2)) (fun y => inv y.1) ?_ ?_ ?_ ?_
    · intro t x h
      simp only [Option.map_eq_some_iff] at h
      obtain ⟨y, hy, rfl⟩ := h
      have ⟨i, e⟩ := enter t.1 y hy
      exact ⟨i, by simp only [e]⟩
    · intro x y ix h
      simp only [logged, Option.map_eq_some_iff] at h
      obtain ⟨z, hz, rfl⟩ := h
      have ⟨iz, e⟩ := exact x.1 z ix hz
      exact ⟨iz, by simp only [Machine.traced, e, same x.1 ix]⟩
    · intro y iy g
      have ⟨a, b⟩ := clear y.1 iy g
      exact ⟨a, by simp only [Machine.traced, b]⟩
    · intro y iy; simp only [leave y.1 iy]
  intro n t o h
  simp only [loop, Option.bind_eq_bind, Option.bind_eq_some_iff] at h
  obtain ⟨x, hx, ⟨k, y, b⟩, hc, h⟩ := h
  cases h
  have log := chain_log one go row n x t.count t.buffer
  rw [hc] at log
  have := grown n (t.state, filled t.buffer t.count) ⟨k, (publish y, filled b (t.count + k)), none⟩
    (by simp only [Block.loop, hx, Option.map_some, Option.bind_eq_bind, Option.bind_some, log.1]; rfl)
  exact this

/-- A block that may take n+1 steps writes no slot but those of these steps. -/
def Inside (b : Block (Kept γ ρ) ε) : Prop := ∀ n t o, b n t = some o →
  o.state.count = t.count + o.done ∧ o.done ≤ n+1 ∧
    ∀ i, i < t.count ∨ t.count + n < i → o.state.buffer i = t.buffer i

/-- A loop with rows never leaves the room that its caller gave: one slot for
each step it was allowed. -/
theorem loop_inside {load : γ → Option δ} {one : δ → Option δ} {go : δ → Bool} {publish : δ → γ} {row : δ → ρ} :
    Inside (loop load one go publish row : Block (Kept γ ρ) ε) := by
  intro n t o h
  simp only [loop, Option.bind_eq_bind, Option.bind_eq_some_iff] at h
  obtain ⟨x, _, ⟨k, y, b⟩, hc, h⟩ := h
  cases h
  have log := chain_log one go row n x t.count t.buffer
  rw [hc] at log
  exact ⟨rfl, log.2.1, log.2.2⟩

theorem Inside.either {a b : Block (Kept γ ρ) ε} (ha : Inside a) (hb : Inside b) : Inside (either a b) := by
  intro n t o h
  unfold Block.either at h
  cases e : a n t with
  | some x => rw [e] at h; exact ha n t o (by rw [e]; exact h)
  | none => rw [e] at h; exact hb n t o h

/-- The second block gets the room that the first one left. -/
theorem Inside.andThen {a b : Block (Kept γ ρ) ε} (ha : Inside a) (hb : Inside b) (go : Kept γ ρ → Bool) :
    Inside (andThen a b go) := by
  intro n t o h
  simp only [Block.andThen, Option.map_eq_some_iff] at h
  obtain ⟨x, hx, h⟩ := h
  have first := ha n t x hx
  split at h
  case isFalse => subst h; exact first
  next ok =>
  simp only [Bool.and_eq_true, decide_eq_true_eq] at ok
  split at h
  · next r hr =>
    subst h
    obtain ⟨c1, d1, u1⟩ := first
    obtain ⟨c2, d2, u2⟩ := hb _ _ r hr
    simp only [Outcome.add]
    refine ⟨by omega, by omega, fun i out => ?_⟩
    rw [u2 i (by omega), u1 i out]
  · subst h; exact first

/-- When every step moves the row in the same way, the rows can be filled in from
the first one after the steps, as C does for a repeated copy. `after x j` is the row
j steps after x. -/
theorem chain_slots {one : δ → Option δ} {go : δ → Bool} {row : δ → ρ} (after : δ → Nat → ρ)
    (first : ∀ x, after x 0 = row x) (next : ∀ x y j, one x = some y → after x (j+1) = after y j) (n : Nat) :
    ∀ x at_ b k y c, chain one go row n x at_ b = some (k, y, c) → ∀ j, j < k → c (at_+j) = after x j := by
  induction n with
  | zero =>
    intro x at_ b k y c h j lt
    simp only [chain, Option.map_eq_some_iff, Prod.mk.injEq] at h
    obtain ⟨_, _, rfl, rfl, rfl⟩ := h
    rw [show j = 0 by omega, first]; exact put_same ..
  | succ n ih =>
    intro x at_ b k y c h j lt
    simp only [chain, Option.map_eq_some_iff] at h
    obtain ⟨z, hz, h⟩ := h
    split at h
    · have log := chain_log one go row n z (at_+1) (put b at_ (row x))
      split at h
      · next i u d hc =>
        cases h
        rw [hc] at log
        cases j with
        | zero => rw [log.2.2 _ (by omega), first]; exact put_same ..
        | succ j => rw [next x z j hz, show at_+(j+1) = at_+1+j by omega]; exact ih _ _ _ _ _ _ hc j (by omega)
      · cases h
        rw [show j = 0 by omega, first, put_other _ _ (by omega)]; exact put_same ..
    · cases h
      rw [show j = 0 by omega, first]; exact put_same ..

/-- Keep the size of every block that ran, to see which ones did. -/
def noted (b : Block γ ε) : Block (γ × Array Nat) ε := fun n t =>
  (b n t.1).map fun o => ⟨o.done, (o.state, t.2.push o.done), o.error⟩

theorem noted_sound {m : Machine σ ε} {view : γ → σ} {b : Block γ ε} (h : Sound m view b) :
    Sound m (view ·.1) (noted b) := by
  intro n t o e
  simp only [noted, Option.map_eq_some_iff] at e
  obtain ⟨x, hx, rfl⟩ := e
  exact h n t.1 x hx

/-! ### The run -/

/-- An engine whose steps write rows. -/
def recorded (f : Engine γ ε) (row : γ → ρ) (block : Block (Kept γ ρ) ε) : Engine (Kept γ ρ) ε :=
  ⟨prepare f.before, execute f.exec row, block⟩

/-- THE ROWS OF A MIXED RUN. Whatever stretches of steps the blocks answered, the
slots that count hold exactly the rows of single steps, next to the same state,
number of steps and error. -/
theorem rows_eq (m : Machine σ ε) (view : γ → σ) (f : Engine γ ε) (row : γ → ρ) (seen : σ → ρ)
    (block : Block (Kept γ ρ) ε) (agree : ∀ s, row s = seen (view s))
    (before : Same view f.before m.before) (exec : Same view f.exec m.exec)
    (sound : Sound (m.traced seen) (Kept.seen view) block) (n : Nat) (s : γ) (b : Buffer ρ) :
    ((recorded f row block).run (fun x => m.exit (view x.state)) n ⟨s, b, 0⟩).view (Kept.seen view) =
      (m.traced seen).run n (view s, #[]) :=
  mixed_eq (m.traced seen) (Kept.seen view) (recorded f row block) (prepare_same before seen)
    (execute_same exec row seen agree) sound n ⟨s, b, 0⟩

/-! ### Which rows these are -/

theorem log_grows (m : Machine σ ε) (seen : σ → ρ) (n : Nat) : ∀ s log,
    ((m.traced seen).run n (s, log)).state.2 = log ++ ((m.traced seen).run n (s, #[])).state.2 := by
  induction n with
  | zero => intro s log; simp [Machine.run]
  | succ n ih =>
    intro s log
    simp only [Machine.run, Machine.traced]
    split
    · simp
    · cases m.before s with
      | error p => simp
      | ok t =>
        simp only [Machine.then]
        cases m.exec t with
        | error p => simp
        | ok u =>
          have a := ih u (log.push (seen t))
          have b := ih u (#[].push (seen t))
          simp only [Machine.traced] at a b
          simp only [Outcome.add, a, b]
          simp

/-- A longer run has the same rows and then more. This is how a run that is cut by
a limit, or continued after it, keeps its trace. -/
theorem rows_prefix (m : Machine σ ε) (seen : σ → ρ) (a b : Nat) (s : σ) :
    ∃ more, ((m.traced seen).run (a+b) (s, #[])).state.2 = ((m.traced seen).run a (s, #[])).state.2 ++ more := by
  rw [run_split]
  split
  · exact ⟨#[], by simp⟩
  · exact ⟨_, log_grows m seen b _ _⟩

/-- Row j belongs to the state before step j: the one that j steps lead to, after its hints. -/
theorem row_at (m : Machine σ ε) (seen : σ → ρ) (n : Nat) : ∀ s j, j < (m.run n s).done →
    ∃ t, m.before (m.run j s).state = .ok t ∧
      ((m.traced seen).run n (s, #[])).state.2[j]? = some (seen t) := by
  induction n with
  | zero => intro s j h; simp [Machine.run] at h
  | succ n ih =>
    intro s j
    simp only [Machine.run, Machine.traced]
    cases ex : m.exit s with
    | true => simp
    | false =>
      simp only [Bool.false_eq_true, if_false]
      cases eb : m.before s with
      | error p => simp
      | ok t =>
        simp only [Machine.then]
        cases ee : m.exec t with
        | error p => simp
        | ok u =>
          intro h
          simp only [Outcome.add] at h ⊢
          have g := log_grows m seen n u (#[].push (seen t))
          simp only [Machine.traced] at g
          rw [g]
          cases j with
          | zero => exact ⟨t, by simp [Machine.run, eb], by rw [Array.getElem?_append_left (by simp)]; simp⟩
          | succ j =>
            obtain ⟨w, hw, rw_⟩ := ih u j (by omega)
            refine ⟨w, by simp only [Machine.run, ex, eb, Machine.then, ee, Outcome.add]; exact hw, ?_⟩
            simp only [Machine.traced] at rw_
            rw [Array.getElem?_append_right (by simp)]
            simpa using rw_

end Spec.Trace

#print axioms Spec.Trace.stale
#print axioms Spec.Trace.early
#print axioms Spec.Trace.execute_same
#print axioms Spec.Trace.chain_log
#print axioms Spec.Trace.loop_rows
#print axioms Spec.Trace.loop_inside
#print axioms Spec.Trace.Inside.either
#print axioms Spec.Trace.Inside.andThen
#print axioms Spec.Trace.chain_slots
#print axioms Spec.Trace.noted_sound
#print axioms Spec.Trace.rows_eq
#print axioms Spec.Trace.rows_prefix
#print axioms Spec.Trace.row_at
