import Std

/-! The reversible suffix in bench/contracts/routes.c. A slot index denotes
one probed bucket. None represents unoccupied. Only the prior state of that
bucket is saved by each write. The proof assumes successful allocations,
correct key resolution and well-formed before-images. -/
namespace CCalls

abbrev Slots := Nat → Option Nat
abbrev Undo := Nat × Option Nat

structure Effects where
  slots : Slots
  journal : List Undo    -- newest first, unlike the public outputs
  writes : List (Nat × Nat)
  events : List Nat
  sent : List Nat
  results : List (List Nat)

inductive Op where
  | write (slot value : Nat)
  | emit (n : Nat)
  | send (n : Nat)
  | result (words : List Nat)

def put (s : Slots) (i : Nat) (x : Option Nat) : Slots :=
  fun j => if j = i then x else s j

def record (s : Effects) : Op → Effects
  | .write i x =>
    { s with slots := put s.slots i (some x), journal := (i, s.slots i) :: s.journal,
             writes := s.writes ++ [(i, x)] }
  | .emit n => { s with events := s.events ++ [n] }
  | .send n => { s with sent := s.sent ++ [n] }
  | .result xs => { s with results := s.results ++ [xs] }

structure Mark where
  entries : Nat
  events : Nat
  sent : Nat
  results : Nat

def mark (s : Effects) : Mark :=
  ⟨s.journal.length, s.events.length, s.sent.length, s.results.length⟩

def valid (m : Mark) (s : Effects) : Prop :=
  s.journal.length = s.writes.length ∧ m.entries ≤ s.journal.length ∧
    m.events ≤ s.events.length ∧ m.sent ≤ s.sent.length ∧ m.results ≤ s.results.length

def restore (m : Mark) (s : Effects) : Effects :=
  let k := s.journal.length - m.entries
  { slots := (s.journal.take k).foldl (fun a u => put a u.1 u.2) s.slots
    journal := s.journal.drop k
    writes := s.writes.take m.entries
    events := s.events.take m.events
    sent := s.sent.take m.sent
    results := s.results.take m.results }

private theorem undo_one (s : Slots) (i x : Nat) :
    put (put s i (some x)) i (s i) = s := by
  funext k
  by_cases h : k = i <;> simp [put, h]

private theorem undo_record {m : Mark} {s : Effects} (h : valid m s) (op : Op) :
    restore m (record s op) = restore m s ∧ valid m (record s op) := by
  obtain ⟨hlen, hj, he, hm, hr⟩ := h
  have hw : m.entries ≤ s.writes.length := by omega
  have hk : s.writes.length + 1 - m.entries = (s.writes.length - m.entries) + 1 := by omega
  cases op <;>
    simp [restore, record, valid, hk, undo_one, List.take_append_of_le_length hw,
          List.take_append_of_le_length he, List.take_append_of_le_length hm,
          List.take_append_of_le_length hr, hlen, hw, he, hm, hr] <;> omega

private theorem undo_many {m : Mark} {s : Effects} (h : valid m s) (ops : List Op) :
    restore m (ops.foldl record s) = restore m s := by
  induction ops generalizing s with
  | nil => rfl
  | cons op rest ih =>
    obtain ⟨eq, h'⟩ := undo_record h op
    exact (ih h').trans eq

/-- Any suffix, including successful grandchildren and writes to the same
slot, can be discarded without scanning or reapplying the surviving prefix. -/
theorem rollback_suffix (s : Effects) (ops : List Op)
    (h : s.journal.length = s.writes.length) :
    restore (mark s) (ops.foldl record s) = s := by
  have vs : valid (mark s) s := by simp [valid, mark, h]
  rw [undo_many vs]
  simp [restore, mark, h]

/-- Exit validation in the opt-in Sierra profile after the child started.
Gas is forwarded on both success and caught panic. -/
def settle (s : Effects) (ops : List Op) (request left : Nat) (panic : Bool) :
    Option (Effects × Nat) :=
  let raw := request - 81360 - 10000
  if left ≤ raw ∨ left - raw ≤ 10000 then
    let live := ops.foldl record s
    some (if panic then restore (mark s) live else live, left)
  else none

theorem child_exit (s : Effects) (ops : List Op) (request left : Nat) (panic : Bool)
    (entered : 91360 ≤ request) (paired : s.journal.length = s.writes.length) :
    settle s ops request left panic =
      if left + 81360 ≤ request then some (if panic then s else ops.foldl record s, left)
      else none := by
  simp only [settle, rollback_suffix _ _ paired]
  have guard : (left ≤ request - 81360 - 10000 ∨ left - (request - 81360 - 10000) ≤ 10000) ↔
      left + 81360 ≤ request := by omega
  simp only [guard]


/-- Representation in route_journal.h. The occupancy bit distinguishes
a physically absent cell from a write of the felt zero. -/
structure Bucket where
  used : Int
  limb : Fin 4 → Fin (2^64)

def value (b : Bucket) : Option Nat :=
  if b.used = 0 then none else
    some ((b.limb 0).val + 2^64 * ((b.limb 1).val + 2^64 * ((b.limb 2).val + 2^64 * (b.limb 3).val)))

def view (bs : List Bucket) : Slots := fun i => bs[i]?.bind value
def project (r : Nat × Bucket) : Undo := (r.1, value r.2)

/-- The VeriFast postcondition undo_all consumes the journal newest first.
List.set corresponds to the in-bounds update of the occupied flag and limbs. -/
def undoAll : List (Nat × Bucket) → List Bucket → List Bucket
  | [], bs => bs
  | (i, b) :: rs, bs => undoAll rs (bs.set i b)

theorem undo_projection (rs : List (Nat × Bucket)) (bs : List Bucket)
    (indexed : ∀ r ∈ rs, r.1 < bs.length) :
    view (undoAll rs bs) =
      (rs.map project).foldl (fun a u => put a u.1 u.2) (view bs) := by
  induction rs generalizing bs with
  | nil => rfl
  | cons r rs ih =>
    obtain ⟨i,b⟩ := r
    have hi : i < bs.length := indexed (i,b) (by simp)
    have rest : ∀ r ∈ rs, r.fst < (bs.set i b).length := by
      intro r hr
      simpa using indexed r (by simp [hr])
    have write : view (bs.set i b) = put (view bs) i (value b) := by
      funext j
      by_cases eq : i = j
      · subst j
        simp [view, put, hi]
      · simp [view, put, eq, Ne.symm eq]
    rw [undoAll, ih _ rest, write]
    rfl

/-- Given the live slots and newest-first suffix at the C proof boundary,
the rollback loop recovers the pre-call storage view. The length equation
binds the undo count to the ordered public writes. -/
theorem journal_refines (s : Effects) (ops : List Op) (bs : List Bucket)
    (rs : List (Nat × Bucket))
    (paired : s.journal.length = s.writes.length)
    (indexed : ∀ r ∈ rs, r.1 < bs.length)
    (live : view bs = (ops.foldl record s).slots)
    (suffix : rs.map project = (ops.foldl record s).journal.take
      ((ops.foldl record s).journal.length - s.journal.length)) :
    view (undoAll rs bs) = s.slots := by
  rw [undo_projection _ _ indexed, suffix, live]
  exact congrArg Effects.slots (rollback_suffix s ops paired)

end CCalls

#print axioms CCalls.rollback_suffix
#print axioms CCalls.child_exit
#print axioms CCalls.undo_projection
#print axioms CCalls.journal_refines
