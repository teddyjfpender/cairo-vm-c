import formal.Calls

/-! Composition of the journal_store and restore_effects contracts in
bench/contracts/route_journal.h. The physical log is oldest first. Only
the occupied flag and the four limbs at a resolved index belong to Bucket.
The undo and output lists denote visible prefixes, with a separate
return-word buffer. Bytes beyond any cursor may remain unchanged.
Allocation, key lookup, payload encoding and preservation of earlier
payloads on append are assumptions at this interface. Gas and work are
outside these reversible effects. -/
namespace CJournal
open CCalls

abbrev Limbs := Fin 4 → Fin (2^64)
abbrev Row := Nat × Bucket

structure Image where
  cells : List Bucket
  buffer : List Row
  writes : List (Nat × Nat)
  events : List Nat
  results : List (List Nat)
  words : List Nat
  messages : List Nat

structure Checkpoint where
  written : Nat
  emitted : Nat
  returned : Nat
  consumed : Nat
  sent : Nat

def checkpoint (s : Image) : Checkpoint :=
  ⟨s.writes.length, s.events.length, s.results.length, s.words.length, s.messages.length⟩

def paired (s : Image) : Prop := s.buffer.length = s.writes.length

def expose (s : Image) : Effects :=
  ⟨view s.cells, s.buffer.reverse.map project, s.writes, s.events, s.messages, s.results⟩

def rows (m : Checkpoint) (s : Image) := (s.buffer.drop m.written).reverse

def rewind (m : Checkpoint) (s : Image) : Image :=
  ⟨undoAll (rows m s) s.cells, s.buffer.take m.written, s.writes.take m.written,
   s.events.take m.emitted, s.results.take m.returned, s.words.take m.consumed,
   s.messages.take m.sent⟩

inductive Action where
  | write (i : Nat) (x : Limbs)
  | emit (e : Nat)
  | result (xs : List Nat)
  | send (e : Nat)

def packed (x : Limbs) := (value ⟨1,x⟩).getD 0

def operation : Action → Op
  | .write i x => .write i (packed x)
  | .emit e => .emit e
  | .result xs => .result xs
  | .send e => .send e

def admitted (n : Nat) : Action → Prop
  | .write i _ => i < n
  | _ => True

/-- The successful primitive postconditions. Out-of-bounds indices are
excluded by admitted, never treated as successful writes in the refinement. -/
def publish (s : Image) : Action → Image
  | .write i x =>
    if h : i < s.cells.length then
      {s with cells := s.cells.set i ⟨1,x⟩, buffer := s.buffer ++ [(i,s.cells[i])],
              writes := s.writes ++ [(i,packed x)]}
    else s
  | .emit e => {s with events := s.events ++ [e]}
  | .send e => {s with messages := s.messages ++ [e]}
  | .result xs => {s with results := s.results ++ [xs], words := s.words ++ xs}

private def valid (m : Checkpoint) (s : Image) : Prop :=
  paired s ∧ m.written ≤ s.writes.length ∧ m.emitted ≤ s.events.length ∧
    m.returned ≤ s.results.length ∧ m.consumed ≤ s.words.length ∧
    m.sent ≤ s.messages.length ∧ ∀ r ∈ rows m s, r.1 < s.cells.length

private theorem start (s : Image) (h : paired s) : valid (checkpoint s) s := by
  simp [valid, checkpoint, rows, paired, show s.writes.length = s.buffer.length from Eq.symm h]

private theorem step (m : Checkpoint) (s : Image) (a : Action)
    (v : valid m s) (ok : admitted s.cells.length a) :
    valid m (publish s a) ∧ (publish s a).cells.length = s.cells.length ∧
    rewind m (publish s a) = rewind m s ∧
    expose (publish s a) = record (expose s) (operation a) := by
  obtain ⟨hp,hw,he,hr,hc,hm,idx⟩ := v
  unfold paired at hp
  have hb : m.written ≤ s.buffer.length := hp.symm ▸ hw
  simp only [Prod.forall] at idx
  cases a with
  | write i x =>
    change i < s.cells.length at ok
    have put_view : view (s.cells.set i ⟨1,x⟩) = put (view s.cells) i (some (packed x)) := by
      funext j
      by_cases h : i = j
      · subst j
        simp [view,put,ok,packed,value]
      · simp [view,put,h,Ne.symm h]
    have newer : rows m (publish s (.write i x)) = (i,s.cells[i]) :: rows m s := by
      simp [publish,ok,rows,List.drop_append_of_le_length hb]
    refine ⟨?_, ?_, ?_, ?_⟩
    · unfold valid
      rw [newer]
      simp [publish,ok,paired,hp,he,hr,hc,hm,Nat.le_succ_of_le hw]
      exact idx
    · simp [publish,ok]
    · unfold rewind
      rw [newer,undoAll]
      simp [publish,ok,List.set_set,List.set_getElem_self ok,
            List.take_append_of_le_length hb,List.take_append_of_le_length hw]
    · simp [expose,publish,ok,record,operation,put_view,project,view]
  | emit | result | send =>
    simp [rows] at idx
    simp [valid,paired,rewind,rows,publish,operation,record,expose,hp,hw,he,hr,hc,hm,
          List.take_append_of_le_length he,List.take_append_of_le_length hr,
          List.take_append_of_le_length hc,List.take_append_of_le_length hm]
    all_goals repeat' apply And.intro
    all_goals first | exact idx | omega

private theorem many (m : Checkpoint) (s : Image) (ops : List Action)
    (v : valid m s) (ok : ∀ a ∈ ops, admitted s.cells.length a) :
    let t := ops.foldl publish s
    valid m t ∧ t.cells.length = s.cells.length ∧ rewind m t = rewind m s ∧
      expose t = (ops.map operation).foldl record (expose s) := by
  induction ops generalizing s with
  | nil => exact ⟨v,rfl,rfl,rfl⟩
  | cons a rest ih =>
    obtain ⟨hv,hl,hu,hx⟩ := step m s a v (ok a (by simp))
    obtain ⟨av,al,au,ax⟩ := ih (publish s a) hv (by
      rw [hl]
      exact fun b h => ok b (by simp [h]))
    exact ⟨av,al.trans hl,au.trans hu,by simp only [List.map_cons,List.foldl_cons,ax,hx]⟩

private theorem fresh (s : Image) (h : paired s) : rewind (checkpoint s) s = s := by
  have e : rows (checkpoint s) s = [] := by
    simp [rows,checkpoint,show s.writes.length = s.buffer.length from Eq.symm h]
  have b : s.buffer.take s.writes.length = s.buffer := by
    rw [show s.writes.length = s.buffer.length from Eq.symm h, List.take_length]
  rw [rewind,e,undoAll]
  simp [checkpoint,b]

/-- The hypotheses at the CCalls.journal_refines boundary follow from a
successful trace of primitive calls. No uniqueness hypothesis on indices or
preexisting history is required. The observer sees the ordered outputs too. -/
theorem trace_refines (s : Image) (ops : List Action) (h : paired s)
    (ok : ∀ a ∈ ops, admitted s.cells.length a) :
    let t := ops.foldl publish s
    let rs := rows (checkpoint s) t
    let live := (ops.map operation).foldl record (expose s)
    expose t = live ∧ (∀ r ∈ rs, r.1 < t.cells.length) ∧
      rs.map project = live.journal.take (live.journal.length - (expose s).journal.length) ∧
      rewind (checkpoint s) t = s := by
  obtain ⟨v,_,restored,hx⟩ := many (checkpoint s) s ops (start s h) ok
  obtain ⟨_,_,_,_,_,_,indexed⟩ := v
  refine ⟨hx,indexed,?_,restored.trans (fresh s h)⟩
  dsimp only
  rw [← hx]
  simp only [rows,checkpoint,expose,List.reverse_drop,List.map_take,List.length_map,
             List.length_reverse,show s.buffer.length = s.writes.length from h]

/-- A sequence may contain further nested calls, successful or reverted.
A failed frame discards all reversible effects, including successful
descendants. The caller decides when failures propagate to ancestors. -/
inductive Frame where
  | block (ops : List Action)
  | seq (left right : Frame)
  | call (reverted : Bool) (body : Frame)

def allowed (n : Nat) : Frame → Prop
  | .block ops => ∀ a ∈ ops, admitted n a
  | .seq l r => allowed n l ∧ allowed n r
  | .call _ body => allowed n body

def execute (s : Image) : Frame → Image
  | .block ops => ops.foldl publish s
  | .seq l r => execute (execute s l) r
  | .call reverted body =>
    let live := execute s body
    if reverted then rewind (checkpoint s) live else live

/-- Independent specification by filtering the call tree before replay. -/
def survivors : Frame → List Action
  | .block ops => ops
  | .seq l r => survivors l ++ survivors r
  | .call reverted body => if reverted then [] else survivors body

private theorem retained (n : Nat) (f : Frame) (ok : allowed n f) :
    ∀ a ∈ survivors f, admitted n a := by
  induction f with
  | block ops => exact ok
  | seq l r il ir =>
    intro a ha
    rcases List.mem_append.mp ha with hl | hr
    · exact il ok.1 a hl
    · exact ir ok.2 a hr
  | call reverted body ih =>
    cases reverted
    · exact ih ok
    · simp [survivors]

/-- Exact physical restoration for arbitrary nesting. This includes the
limbs hidden by an unoccupied bucket, the prior undo prefix and the words
of earlier successful returns, even if later calls reuse their indices. -/
theorem nested_replay (s : Image) (f : Frame) (h : paired s) (ok : allowed s.cells.length f) :
    execute s f = (survivors f).foldl publish s := by
  induction f generalizing s with
  | block ops => rfl
  | seq l r il ir =>
    obtain ⟨hv,hl,_,_⟩ := many (checkpoint s) s (survivors l) (start s h)
      (retained _ _ ok.1)
    simp only [execute,survivors,List.foldl_append,il s h ok.1]
    exact ir _ hv.1 (by rw [hl]; exact ok.2)
  | call reverted body ih =>
    cases reverted
    · exact ih s h ok
    · simp only [execute,survivors,ih s h ok,if_true,List.foldl_nil]
      exact (trace_refines s _ h (retained _ body ok)).2.2.2

/-- A committed child can rewrite the same slot as its parent or sibling.
After the parent fails, the next frame begins at the exact pre-parent image. -/
theorem parent_failure (s : Image) (before child after next : Frame) (h : paired s)
    (ok : allowed s.cells.length before) (childOk : allowed s.cells.length child)
    (afterOk : allowed s.cells.length after) :
    execute s (.seq (.call true (.seq before (.seq (.call false child) after))) next) =
      execute s next := by
  let parent := Frame.call true (.seq before (.seq (.call false child) after))
  have hp : allowed s.cells.length parent := ⟨ok,childOk,afterOk⟩
  rw [execute,nested_replay s parent h hp]
  rfl

/-- On return from an entered child, the Sierra gas guard and the
surviving physical effects agree with CCalls.settle. A caught panic
rewinds storage and outputs but forwards the same validated gas counter. -/
theorem nested_exit (s : Image) (body : Frame) (request left : Nat) (panic : Bool)
    (h : paired s) (ok : allowed s.cells.length body) (entered : 91360 ≤ request) :
    settle (expose s) ((survivors body).map operation) request left panic =
      if left + 81360 ≤ request then some (expose (execute s (.call panic body)), left)
      else none := by
  have lengths : (expose s).journal.length = (expose s).writes.length := by
    simpa [expose] using (show s.buffer.length = s.writes.length from h)
  have live := (trace_refines s _ h (retained _ body ok)).1
  rw [child_exit _ _ _ _ _ entered lengths,nested_replay s (.call panic body) h ok]
  cases panic <;> simp [survivors,live]

end CJournal

#print axioms CJournal.trace_refines
#print axioms CJournal.nested_replay
#print axioms CJournal.parent_failure
#print axioms CJournal.nested_exit
