/- The validator in state.c compares all initial values, including keys
   observed on paths which later rolled back. The transaction-specific
   assumption here is deterministic execution as a finite query tree. Its
   result may be a rejection or a continuation for ordered settlement.
   Speculative answers need not come from a single snapshot. -/
namespace Blockifier

variable {Key Value Result State : Type}

inductive Queries (Key Value Result : Type) where
  | done (value : Result)
  | read (key : Key) (next : Value → Queries Key Value Result)

namespace Queries

def run (env : Key → Value) : Queries Key Value Result → Result
  | .done a => a
  | .read k next => run env (next (env k))

/-- The journal of first touches can have duplicate observations in this
    model. Since the overlay caches each key, repeated answers coincide. -/
def keys (env : Key → Value) : Queries Key Value Result → List Key
  | .done _ => []
  | .read k next => k :: keys env (next (env k))

theorem replay (q : Queries Key Value Result) (localView current : Key → Value)
    (valid : ∀ k ∈ keys localView q, localView k = current k) :
    run localView q = run current q ∧ keys localView q = keys current q := by
  induction q with
  | done => exact ⟨rfl, rfl⟩
  | read k next ih =>
    have h : localView k = current k := valid k (by simp [keys])
    have rest := ih (localView k) (fun x hx => valid x (List.mem_cons_of_mem _ hx))
    simp [run, keys, ← h, rest.1, rest.2]

end Queries

/-- The prefix ends at the count of distinct first touches saved after
    validation. The first stale read may be exactly at that index. -/
theorem prefixCurrent (stale : Key → Bool) (before after : List Key) :
    before.length ≤ (before ++ after).findIdx stale ↔
      ∀ k ∈ before, stale k = false := by
  rw [← List.findIdx_eq_length, List.findIdx_append]
  have bound : before.findIdx stale ≤ before.length := List.findIdx_le_length
  split
  · next h => exact iff_of_false (Nat.not_le.mpr h) (Nat.ne_of_lt h)
  · next h => exact ⟨fun _ => Nat.le_antisymm bound (Nat.le_of_not_gt h),
                     fun _ => Nat.le_add_left _ _⟩

/-- Validation returns a continuation, which can capture writes, gas
    and other local state. Both phases query the same immutable parent
    on a serial run. The second argument may change on an ordered retry. -/
def phases (q : Queries Key Value (Queries Key Value Result))
    (validation execution : Key → Value) : Result × List Key :=
  let body := q.run validation
  (body.run execution, q.keys validation ++ body.keys execution)

/-- The C overlay stores only first touches. Repeated keys may therefore
    occur in both phases of the query trace but just once in the journal.
    We assume the journal covers those reads, including reverted ones.
    No agreement is required on reads from a discarded execution. -/
theorem validationReuse [DecidableEq Value]
    (q : Queries Key Value (Queries Key Value Result)) (localView current : Key → Value)
    (before after : List Key)
    (validationReads : ∀ k ∈ q.keys localView, k ∈ before)
    (bodyReads : ∀ k ∈ (q.run localView).keys localView, k ∈ before ++ after) :
    let first := (before ++ after).findIdx (fun k => decide (localView k ≠ current k))
    (if first = (before ++ after).length then phases q localView localView
     else if before.length ≠ 0 ∧ before.length ≤ first then phases q localView current
     else phases q current current) = phases q current current := by
  dsimp only
  split
  · next all =>
      have agree : ∀ k ∈ before ++ after, localView k = current k := by
        simpa using List.findIdx_eq_length.mp all
      have start := q.replay localView current
        (fun k hk => agree k (List.mem_append_left _ (validationReads k hk)))
      have body := (q.run localView).replay localView current
        (fun k hk => agree k (bodyReads k hk))
      simp only [phases, body.1, body.2]
      rw [start.1, start.2]
  · split
    · next retry =>
        have agree : ∀ k ∈ before, localView k = current k := by
          simpa using (prefixCurrent _ before after).mp retry.2
        have start := q.replay localView current
          (fun k hk => agree k (validationReads k hk))
        simp only [phases, start.1, start.2]
    · rfl

/-- Settlement covers fee transfer, capacity check, output and next
    state. A terminal error can be represented by an absorbing state. -/
structure Task (Key Value State : Type) where
  program : Queries Key Value (State → State)
  answers : Key → Value

def ordered (view : State → Key → Value) (s : State) : List (Task Key Value State) → State
  | [] => s
  | t :: rest => ordered view (t.program.run (view s) s) rest

def scheduled [DecidableEq Value] (view : State → Key → Value) (s : State) :
    List (Task Key Value State) → State
  | [] => s
  | t :: rest =>
    let settle := if ∀ k ∈ t.program.keys t.answers, t.answers k = view s k
                  then t.program.run t.answers else t.program.run (view s)
    scheduled view (settle s) rest

theorem serializable [DecidableEq Value] (view : State → Key → Value)
    (batch : List (Task Key Value State)) (s : State) :
    scheduled view s batch = ordered view s batch := by
  induction batch generalizing s with
  | nil => rfl
  | cons t rest ih =>
    simp only [scheduled, ordered, ih]
    split
    · next h => rw [(t.program.replay t.answers (view s) h).1]
    · rfl

/-- Checking only committed writes cannot validate a reverted read that
    changed the outcome. The two executions both write an empty journal. -/
example : ∃ q : Queries Unit Bool Bool, q.run (fun _ => true) ≠ q.run (fun _ => false) := by
  exact ⟨.read () (fun x => .done x), by decide⟩

/-- Record the keys used by the accepted path of each transaction.
    Speculative paths that needed a retry contribute nothing. A key read
    before a revert remains present even if the continuation undoes every
    write. The parent keeps the first occurrence for the OS witness. -/
def observed [DecidableEq Value] (speculate : Bool) (view : State → Key → Value)
    (s : State) : List (Task Key Value State) → List Key
  | [] => []
  | t :: rest =>
    let env := if speculate && decide (∀ k ∈ t.program.keys t.answers,
                         t.answers k = view s k) then t.answers else view s
    t.program.keys env ++ observed speculate view (t.program.run env s) rest

theorem sameObservations [DecidableEq Value] (view : State → Key → Value)
    (batch : List (Task Key Value State)) (s : State) :
    observed true view s batch = observed false view s batch := by
  induction batch generalizing s with
  | nil => rfl
  | cons t rest ih =>
    by_cases h : ∀ k ∈ t.program.keys t.answers, t.answers k = view s k
    · have equal := t.program.replay t.answers (view s) h
      simp [observed]
      rw [if_pos h, equal.1, equal.2, ih]
    · simp [observed, h, ih]

/-- A cell can be seeded before execution. Only a real ordered touch
    adds a dependency, and the value is always the immutable parent
    value, even when an earlier transaction has changed that cell. -/
def witness [DecidableEq Key] (parent : Key → Value) (ks : List Key) : Key → Option Value :=
  fun k => if k ∈ ks then some (parent k) else none

theorem exactWitness [DecidableEq Value] [DecidableEq Key] (view : State → Key → Value)
    (batch : List (Task Key Value State)) (s : State) (k : Key) (v : Value) :
    witness (view s) (observed true view s batch) k = some v ↔
    k ∈ observed false view s batch ∧ view s k = v := by
  rw [sameObservations]
  unfold witness
  split <;> simp_all

/-- First-before-image journal for a single cell. Merging a child
    retains the outer before-image and drops a canceled child record. -/
def undo [DecidableEq Value] (x y : Value) : Option Value :=
  if x = y then none else some x

def merge [DecidableEq Value] (x y z : Value) : Option Value :=
  (undo x y).or (undo y z)

theorem undoMerge [DecidableEq Value] (x y z : Value) :
    (merge x y z).getD z = x := by
  by_cases h : x = y
  · subst y
    by_cases hz : x = z <;> simp [merge, undo, *]
  · simp [merge, undo, h]

theorem compactMerge [DecidableEq Value] (x y z : Value) :
    (if (merge x y z).getD z = z then none else merge x y z) = undo x z := by
  rw [undoMerge]
  by_cases h : x = y
  · subst y
    by_cases hz : x = z <;> simp [merge, undo, hz]
  · simp [merge, undo, h]

end Blockifier
