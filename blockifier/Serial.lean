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

end Blockifier
