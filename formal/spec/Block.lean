/-! When a fast block may replace single steps.

This file knows nothing about Cairo. A machine tests for an exit, runs what
comes before the instruction (hints), and executes one instruction. The plain
run does this one step at a time. The fast run may answer a stretch of steps
at once whenever a block offers it, and mixes blocks and single steps in any
order.

`mixed_eq` says that both runs then agree completely: the state, the number of
steps, and the error with the step at which it happens, for every step limit
and every exit. To add a shortcut, prove `Sound` for it alone. For a shortcut
that is a loop over instructions, `loop_sound` asks for one iteration only. -/
namespace Spec.Block

/-- What a run reports. No error means that the limit or an exit was reached. -/
structure Outcome (σ ε : Type) where
  done : Nat
  state : σ
  error : Option ε

/-- An error carries the state it leaves behind: the hints of a step may have
written before its instruction fails. -/
structure Machine (σ ε : Type) where
  exit : σ → Bool
  before : σ → Except (ε × σ) σ
  exec : σ → Except (ε × σ) σ

variable {σ ε γ δ : Type}

def Outcome.add (n : Nat) (o : Outcome σ ε) : Outcome σ ε := {o with done := n + o.done}
def Outcome.view (f : γ → σ) (o : Outcome γ ε) : Outcome σ ε := ⟨o.done, f o.state, o.error⟩

/-- Execute one instruction and go on with `rest`. -/
def Machine.then (m : Machine σ ε) (rest : σ → Outcome σ ε) (s : σ) : Outcome σ ε :=
  match m.exec s with
  | .error (e, t) => ⟨0, t, some e⟩
  | .ok t => (rest t).add 1

/-- The plain run: at most n steps, the exit tested before each. -/
def Machine.run (m : Machine σ ε) : Nat → σ → Outcome σ ε
  | 0, s => ⟨0, s, none⟩
  | n+1, s =>
    if m.exit s then ⟨0, s, none⟩
    else match m.before s with
      | .error (e, t) => ⟨0, t, some e⟩
      | .ok t => m.then (m.run n) t

/-- One step and at most n more, from a state whose exit test and hints are
behind it. This is where a block starts. -/
def Machine.ready (m : Machine σ ε) (n : Nat) : σ → Outcome σ ε := m.then (m.run n)

/-- A block gets the number of steps that may follow the first one. It declines
with `none`, or reports any number of steps up to an error. -/
abbrev Block (γ ε : Type) := Nat → γ → Option (Outcome γ ε)

/-- THE LOCAL LEMMA. Whatever the block reports is what the plain run reports
from the same state for some limit within the allowed one. `view` forgets what
the fast engine keeps for itself, such as caches, plans and tables. -/
def Sound (m : Machine σ ε) (view : γ → σ) (b : Block γ ε) : Prop :=
  ∀ n t o, b n t = some o → ∃ k, k ≤ n ∧ o.view view = m.ready k (view t)

/-- The fast engine: its own hints and single step, and a block. -/
structure Engine (γ ε : Type) where
  before : γ → Except (ε × γ) γ
  exec : γ → Except (ε × γ) γ
  block : Block γ ε

def Engine.run (f : Engine γ ε) (exit : γ → Bool) : Nat → γ → Outcome γ ε
  | 0, s => ⟨0, s, none⟩
  | n+1, s =>
    if exit s then ⟨0, s, none⟩
    else match f.before s with
      | .error (e, t) => ⟨0, t, some e⟩
      | .ok t => match f.block n t with
        | some o => if o.error.isSome then o else (f.run exit (n - (o.done-1)) o.state).add o.done
        | none => match f.exec t with
          | .error (e, u) => ⟨0, u, some e⟩
          | .ok u => (f.run exit n u).add 1
termination_by n => n
decreasing_by all_goals omega

/-- A part of the engine does what the machine does, seen through `view`. -/
def Same (view : γ → σ) (f : γ → Except (ε × γ) γ) (g : σ → Except (ε × σ) σ) : Prop :=
  ∀ s, g (view s) = match f s with
    | .error (e, t) => .error (e, view t)
    | .ok t => .ok (view t)

theorem add_add (a b : Nat) (o : Outcome σ ε) : (o.add b).add a = o.add (a+b) := by
  simp [Outcome.add, Nat.add_assoc]

/-- A run can be cut at any limit and continued. -/
theorem run_split (m : Machine σ ε) (a b : Nat) : ∀ s, m.run (a+b) s =
    if (m.run a s).error.isSome then m.run a s
    else (m.run b (m.run a s).state).add (m.run a s).done := by
  induction a with
  | zero => intro s; simp [Machine.run, Outcome.add]
  | succ a ih =>
    intro s
    rw [show a+1+b = (a+b)+1 by omega]
    simp only [Machine.run]
    split
    · next h =>
      cases b with
      | zero => simp [Machine.run, Outcome.add]
      | succ b => simp [Machine.run, h, Outcome.add]
    · split
      · simp
      · next t _ =>
        simp only [Machine.then]
        split
        · simp
        · next u _ =>
          rw [ih u]
          simp only [Outcome.add]
          split <;> simp [Nat.add_assoc]

theorem ready_split (m : Machine σ ε) (k n : Nat) (h : k ≤ n) (t : σ) : m.ready n t =
    if (m.ready k t).error.isSome then m.ready k t
    else (m.run (n-k) (m.ready k t).state).add (m.ready k t).done := by
  simp only [Machine.ready, Machine.then]
  split
  · simp
  · next u _ =>
    rw [show n = k + (n-k) by omega, run_split m k (n-k) u, show k + (n-k) - k = n-k by omega]
    simp only [Outcome.add]
    split <;> simp [Nat.add_assoc]

/-- A run without an error has used its whole limit or stands at an exit. -/
theorem run_end (m : Machine σ ε) (n : Nat) : ∀ s, (m.run n s).error = none →
    (m.run n s).done = n ∨ (m.run n s).done < n ∧ m.exit (m.run n s).state = true := by
  induction n with
  | zero => intro s _; exact .inl rfl
  | succ n ih =>
    intro s
    simp only [Machine.run]
    split
    · next h => intro _; exact .inr ⟨Nat.succ_pos n, h⟩
    · split
      · simp
      · simp only [Machine.then]
        split
        · simp
        · next u _ =>
          intro h
          rcases ih u h with e | ⟨lt, e⟩
          · left; simp only [Outcome.add]; omega
          · right; exact ⟨by simp only [Outcome.add]; omega, e⟩

theorem ready_end (m : Machine σ ε) (k : Nat) (t : σ) (h : (m.ready k t).error = none) :
    (m.ready k t).done = k+1 ∨
      0 < (m.ready k t).done ∧ (m.ready k t).done ≤ k ∧ m.exit (m.ready k t).state = true := by
  revert h
  simp only [Machine.ready, Machine.then]
  split
  · intro h; simp at h
  · next u _ =>
    intro h
    rcases run_end m k u h with e | ⟨lt, e⟩
    · left; simp only [Outcome.add]; omega
    · right; exact ⟨by simp only [Outcome.add]; omega, by simp only [Outcome.add]; omega, e⟩

theorem run_exit (m : Machine σ ε) (n : Nat) (s : σ) (h : m.exit s = true) : m.run n s = ⟨0, s, none⟩ := by
  cases n <;> simp [Machine.run, h]

/-- THE BLOCK THEOREM. If the engine's hints and single step are those of the
machine and its block is `Sound`, then every fast run is the plain run: same
state, same number of steps, same error at the same step, for every limit. -/
theorem mixed_eq (m : Machine σ ε) (view : γ → σ) (f : Engine γ ε)
    (before : Same view f.before m.before) (exec : Same view f.exec m.exec)
    (block : Sound m view f.block) (n : Nat) (s : γ) :
    (f.run (fun s => m.exit (view s)) n s).view view = m.run n (view s) := by
  induction n using Nat.strongRecOn generalizing s with
  | ind n ih =>
  cases n with
  | zero => simp [Engine.run, Machine.run, Outcome.view]
  | succ n =>
    rw [Engine.run, Machine.run]
    split
    · rfl
    · have hb := before s
      revert hb
      cases f.before s with
      | error p => intro hb; rw [hb]; rfl
      | ok t =>
        intro hb; rw [hb]
        change _ = m.ready n (view t)
        cases hr : f.block n t with
        | none =>
          simp only [hr]
          have he := exec t
          revert he
          simp only [Machine.ready, Machine.then]
          cases f.exec t with
          | error p => intro he; rw [he]; rfl
          | ok u =>
            intro he; rw [he]
            simp only [← ih n (Nat.lt_succ_self n) u]
            rfl
        | some o =>
          simp only [hr]
          obtain ⟨k, hk, eq⟩ := block n t o hr
          rw [ready_split m k n hk, ← eq]
          have bad : (o.view view).error = o.error := rfl
          simp only [bad]
          split
          · rfl
          · next fine =>
            have clean : (m.ready k (view t)).error = none := by rw [← eq, bad]; simpa using fine
            have hd : (m.ready k (view t)).done = o.done := by rw [← eq]; rfl
            have hs : (m.ready k (view t)).state = view o.state := by rw [← eq]; rfl
            have tail := ih (n - (o.done-1)) (by omega) o.state
            have same : m.run (n - (o.done-1)) (view o.state) = m.run (n-k) (view o.state) := by
              rcases ready_end m k _ clean with e | ⟨_, _, e⟩
              · rw [show o.done - 1 = k by rw [← hd, e]; rfl]
              · rw [hs] at e; rw [run_exit m _ _ e, run_exit m _ _ e]
            rw [same] at tail
            change ((Engine.run f _ _ o.state).view view).add o.done = _
            rw [tail]; rfl

/-! ### Building blocks out of blocks -/

/-- Try one block, then another. -/
def either (a b : Block γ ε) : Block γ ε := fun n t => (a n t).or (b n t)

theorem Sound.either {m : Machine σ ε} {view : γ → σ} {a b : Block γ ε}
    (ha : Sound m view a) (hb : Sound m view b) : Sound m view (either a b) := by
  intro n t o h
  unfold Block.either at h
  cases e : a n t with
  | some x => rw [e] at h; exact ha n t o (by rw [e]; exact h)
  | none => rw [e] at h; exact hb n t o h

/-- Asking a block less often is always allowed, for whatever reason. So any
schedule of blocks and single steps is covered. -/
theorem Sound.only {m : Machine σ ε} {view : γ → σ} {b : Block γ ε} (h : Sound m view b)
    (ask : Nat → γ → Bool) : Sound m view (fun n t => if ask n t then b n t else none) := by
  intro n t o e
  dsimp only at e
  split at e
  · exact h n t o e
  · simp at e

/-- A block may be asked for one step only. -/
theorem Sound.one {m : Machine σ ε} {view : γ → σ} {b : Block γ ε} (h : Sound m view b) :
    Sound m view (fun _ t => b 0 t) := by
  intro n t o e
  have ⟨k, le, eq⟩ := h 0 t o e
  exact ⟨k, by omega, eq⟩

/-- One block after another, without a return to the main loop. `go` says that
there is no exit and no hint where the first one ended. -/
def andThen (a b : Block γ ε) (go : γ → Bool) : Block γ ε := fun n t =>
  (a n t).map fun o =>
    if o.error.isNone && go o.state && decide (o.done ≤ n) then
      match b (n - o.done) o.state with
      | some r => r.add o.done
      | none => o
    else o

theorem Sound.andThen {m : Machine σ ε} {view : γ → σ} {a b : Block γ ε} (ha : Sound m view a)
    (hb : Sound m view b) (go : γ → Bool)
    (clear : ∀ t, go t = true → m.exit (view t) = false ∧ m.before (view t) = .ok (view t)) :
    Sound m view (andThen a b go) := by
  intro n t o h
  simp only [Block.andThen, Option.map_eq_some_iff] at h
  obtain ⟨x, hx, h⟩ := h
  obtain ⟨k, hk, eq⟩ := ha n t x hx
  split at h
  case isFalse => subst h; exact ⟨k, hk, eq⟩
  next ok =>
  simp only [Bool.and_eq_true, Option.isNone_iff_eq_none, decide_eq_true_eq] at ok
  obtain ⟨⟨fine, g⟩, room⟩ := ok
  cases hr : b (n - x.done) x.state with
  | none => rw [hr] at h; subst h; exact ⟨k, hk, eq⟩
  | some r =>
    rw [hr] at h; subst h
    obtain ⟨j, hj, eq2⟩ := hb _ _ r hr
    have ⟨noexit, nohint⟩ := clear _ g
    have clean : (m.ready k (view t)).error = none := by rw [← eq]; exact fine
    have hd : (m.ready k (view t)).done = x.done := by rw [← eq]; rfl
    have hs : (m.ready k (view t)).state = view x.state := by rw [← eq]; rfl
    have full : x.done = k+1 := by
      rcases ready_end m k _ clean with e | ⟨_, _, e⟩
      · rw [← hd, e]
      · rw [hs, noexit] at e; cases e
    refine ⟨k+1+j, by omega, ?_⟩
    rw [ready_split m k (k+1+j) (by omega), clean, hs, hd, show k+1+j-k = j+1 by omega]
    have : m.run (j+1) (view x.state) = m.ready j (view x.state) := by
      simp [Machine.run, noexit, nohint, Machine.ready]
    rw [this, ← eq2]; rfl

/-- A loop over instructions with its own locals. `one` executes an instruction
on the locals or declines. `go` decides whether the next one may follow without
returning to the main loop. -/
def chain (one : δ → Option δ) (go : δ → Bool) : Nat → δ → Option (Nat × δ)
  | 0, x => (one x).map fun y => (1, y)
  | n+1, x => (one x).map fun y =>
    if go y then match chain one go n y with
      | some (k, z) => (k+1, z)
      | none => (1, y)
    else (1, y)

def loop (load : γ → Option δ) (one : δ → Option δ) (go : δ → Bool) (publish : δ → γ) : Block γ ε :=
  fun n t => do
    let x ← load t
    let (k, y) ← chain one go n x
    return ⟨k, publish y, none⟩

/-- THE LOCAL LEMMA OF A LOOP. `look` says which machine state the locals stand
for while the loop runs and nothing is published yet. Then it is enough that

* `one` is one instruction, on the states that `inv` admits;
* `go` allows the next instruction only where the plain run neither stops nor
  runs a hint;
* `publish` writes back what `look` promised. -/
theorem loop_sound {m : Machine σ ε} {view : γ → σ}
    {load : γ → Option δ} {one : δ → Option δ} {go : δ → Bool} {publish : δ → γ}
    (look : δ → σ) (inv : δ → Prop)
    (enter : ∀ t x, load t = some x → inv x ∧ look x = view t)
    (exact : ∀ x y, inv x → one x = some y → inv y ∧ m.exec (look x) = .ok (look y))
    (clear : ∀ y, inv y → go y = true → m.exit (look y) = false ∧ m.before (look y) = .ok (look y))
    (leave : ∀ y, inv y → view (publish y) = look y) :
    Sound m view (loop load one go publish) := by
  have run : ∀ n x k y, inv x → chain one go n x = some (k, y) →
      inv y ∧ ∃ j, j ≤ n ∧ m.ready j (look x) = ⟨k, look y, none⟩ := by
    intro n
    induction n with
    | zero =>
      intro x k y hx h
      simp only [chain, Option.map_eq_some_iff, Prod.mk.injEq] at h
      obtain ⟨z, hz, rfl, rfl⟩ := h
      have ⟨iz, ez⟩ := exact x z hx hz
      exact ⟨iz, 0, Nat.le_refl 0, by simp [Machine.ready, Machine.then, ez, Machine.run, Outcome.add]⟩
    | succ n ih =>
      intro x k y hx h
      simp only [chain, Option.map_eq_some_iff] at h
      obtain ⟨z, hz, h⟩ := h
      have ⟨iz, ez⟩ := exact x z hx hz
      have alone : m.ready 0 (look x) = ⟨1, look z, none⟩ := by
        simp [Machine.ready, Machine.then, ez, Machine.run, Outcome.add]
      split at h
      · next g =>
        split at h
        · next j u hc =>
          simp only [Prod.mk.injEq] at h
          obtain ⟨rfl, rfl⟩ := h
          have ⟨iu, i, hi, eu⟩ := ih z j u iz hc
          have ⟨noexit, nohint⟩ := clear z iz g
          refine ⟨iu, i+1, by omega, ?_⟩
          have : m.run (i+1) (look z) = m.ready i (look z) := by
            simp [Machine.run, noexit, nohint, Machine.ready]
          simp only [Machine.ready, Machine.then, ez] at this eu ⊢
          rw [this, eu]; simp [Outcome.add, Nat.add_comm]
        · simp only [Prod.mk.injEq] at h
          obtain ⟨rfl, rfl⟩ := h
          exact ⟨iz, 0, by omega, alone⟩
      · simp only [Prod.mk.injEq] at h
        obtain ⟨rfl, rfl⟩ := h
        exact ⟨iz, 0, by omega, alone⟩
  intro n t o h
  simp only [loop, Option.bind_eq_bind, Option.bind_eq_some_iff] at h
  obtain ⟨x, hx, ⟨k, y⟩, hc, h⟩ := h
  have ⟨ix, ex⟩ := enter t x hx
  have ⟨iy, j, hj, ey⟩ := run n x k y ix hc
  refine ⟨j, hj, ?_⟩
  cases h
  rw [← ex, ey]
  simp [Outcome.view, leave y iy]

/-! ### Traces -/

/-- The same machine with a log of what `row` sees before each instruction that
succeeds. The theorems above hold for it as for any machine, so a block that
is `Sound` here also delivers the right rows. -/
def Machine.traced (m : Machine σ ε) (row : σ → γ) : Machine (σ × Array γ) ε where
  exit s := m.exit s.1
  before s := match m.before s.1 with
    | .error (e, t) => .error (e, t, s.2)
    | .ok t => .ok (t, s.2)
  exec s := match m.exec s.1 with
    | .error (e, t) => .error (e, t, s.2)
    | .ok t => .ok (t, s.2.push (row s.1))

/-- Tracing changes nothing else, and there is one row for each step. -/
theorem traced_run (m : Machine σ ε) (row : σ → γ) (n : Nat) : ∀ s log,
    ((m.traced row).run n (s, log)).view Prod.fst = m.run n s ∧
    ((m.traced row).run n (s, log)).state.2.size = log.size + (m.run n s).done := by
  induction n with
  | zero => intro s log; exact ⟨rfl, rfl⟩
  | succ n ih =>
    intro s log
    simp only [Machine.run, Machine.traced]
    split
    · exact ⟨rfl, rfl⟩
    · cases m.before s with
      | error p => exact ⟨rfl, rfl⟩
      | ok t =>
        simp only [Machine.then]
        cases m.exec t with
        | error p => exact ⟨rfl, rfl⟩
        | ok u =>
          have ⟨a, b⟩ := ih u (log.push (row t))
          simp only [Machine.traced] at a b
          refine ⟨?_, ?_⟩
          · simp only [← a]; rfl
          · simp only [Outcome.add, b, Array.size_push]; omega

/-- The plain run as a loop that needs no stack. The oracle uses it. -/
def Machine.loop (m : Machine σ ε) : Nat → Nat → σ → Outcome σ ε
  | 0, done, s => ⟨done, s, none⟩
  | n+1, done, s =>
    if m.exit s then ⟨done, s, none⟩
    else match m.before s with
      | .error (e, t) => ⟨done, t, some e⟩
      | .ok t => match m.exec t with
        | .error (e, u) => ⟨done, u, some e⟩
        | .ok u => m.loop n (done+1) u

theorem loop_eq (m : Machine σ ε) (n : Nat) : ∀ done s, m.loop n done s = (m.run n s).add done := by
  induction n with
  | zero => intro done s; rfl
  | succ n ih =>
    intro done s
    simp only [Machine.loop, Machine.run]
    split
    · rfl
    · split
      · rfl
      · simp only [Machine.then]
        split
        · rfl
        · rw [ih, add_add]

end Spec.Block

#print axioms Spec.Block.run_split
#print axioms Spec.Block.mixed_eq
#print axioms Spec.Block.Sound.either
#print axioms Spec.Block.Sound.only
#print axioms Spec.Block.Sound.one
#print axioms Spec.Block.Sound.andThen
#print axioms Spec.Block.loop_sound
#print axioms Spec.Block.traced_run
#print axioms Spec.Block.loop_eq
