import formal.Memory

/-!
The mutation phase in src/temporary.c, after flattening, capacity checks
and preflight of the permanent cells. Its readable state has raw pointers
until commit. A missing row here is a failed temporary pointer resolution,
not a hole. The scanner elides holes before producing the stream.
-/
namespace CMove
open CairoVM CMemory

abbrev Extents := Int → Nat
abbrev Undo := Address × Nat
abbrev Input := List (Option Row)

structure Heap where
  cells : MemoryView
  used : Extents

def Covers (h : Heap) : Prop :=
  ∀ a v, h.cells a = some v → a.offset < h.used a.segment

def advance (u : Extents) (a : Address) : Extents :=
  fun s => if s = a.segment then max (u s) (a.offset+1) else u s

def extent (u : Extents) : Input → Extents
  | [] => u
  | none :: _ => u
  | some (a,_) :: xs => extent (advance u a) xs

def install (h : Heap) (a : Address) (v : Value) : Heap :=
  ⟨fun k => if a = k then some v else h.cells k, advance h.used a⟩

def pop (h : Heap) (entry : Undo) : Heap :=
  ⟨fun k => if k = entry.1 then none else h.cells k,
   fun s => if s = entry.1.segment then entry.2 else h.used s⟩

def rewind (h : Heap) (log : List Undo) := log.foldl pop h

theorem undo_install (h : Heap) (a : Address) (v : Value) (empty : h.cells a = none)
    (log : List Undo) :
    rewind (install h a v) ((a,h.used a.segment) :: log) = rewind h log := by
  have back : pop (install h a v) (a,h.used a.segment) = h := by
    unfold pop install advance
    conv => rhs; change Heap.mk h.cells h.used
    congr 1
    · funext k
      by_cases eq : k = a
      · subst k; simp [empty]
      · simp [eq, Ne.symm eq]
    · funext s
      by_cases eq : s = a.segment <;> simp [eq]
  simp [rewind, back]

def view (base : Nat → Address) (h : Heap) : MemoryView :=
  fun k => (h.cells k).map (patch base)

inductive Result where
  | ok (h : Heap)
  | fail (e : StepError) (restored : Heap)

/-- The log contains the previous extent once per fresh binding. Old cells
    are only translated for comparison. The final pass is observed via view. -/
def run (base : Nat → Address) (h : Heap) (log : List Undo) : Input → Result
  | [] => .ok h
  | none :: _ => .fail .invalidAddress (rewind h log)
  | some (a,v) :: xs =>
    match h.cells a with
    | some old =>
      if patch base old = v then run base h log xs
      else .fail (.conflictingWrite a) (rewind h log)
    | none => run base (install h a v) ((a,h.used a.segment) :: log) xs

def oracle (s : Store) : Input → Except StepError Store
  | [] => .ok s
  | none :: _ => .error .invalidAddress
  | some (a,v) :: xs =>
    match s.write a v with
    | .ok t => oracle t xs
    | .error e => .error e

theorem all_resolved (s : Store) (xs : List Row) :
    oracle s (xs.map some) = s.writeMany xs := by
  induction xs generalizing s with
  | nil => rfl
  | cons row xs ih =>
    obtain ⟨a,v⟩ := row
    rw [List.map_cons,oracle,Store.writeMany]
    cases s.write a v <;> simp [ih]

def Safe (base : Nat → Address) (xs : Input) : Prop :=
  ∀ a v, some (a,v) ∈ xs → (a.Valid64 ∧ v.Valid64) ∧ patch base v = v

def agrees (base : Nat → Address) (h : Heap) (log : List Undo) (xs : Input)
    (actual : Result) : Except StepError Store → Prop
  | .error e => actual = .fail e (rewind h log)
  | .ok t => ∃ u, actual = .ok u ∧ Covers u ∧ view base u = t.read ∧ u.used = extent h.used xs

private theorem covered {h : Heap} (before : Covers h) (a : Address) (v : Value) :
    Covers (install h a v) := by
  intro k w hw
  simp only [install, advance] at hw ⊢
  split at hw
  next eq => subst k; simp; omega
  next =>
    have bound := before k w hw
    split <;> omega

/-- Quantifies over arbitrary alias patterns, old pointer encodings and any
    first error, including a malformed pointer after earlier writes. -/
theorem simulate {base : Nat → Address} {h : Heap} {s : Store} {xs : Input}
    (log : List Undo) (ok : Safe base xs) (before : Covers h) (rep : view base h = s.read) :
    agrees base h log xs (run base h log xs) (oracle s xs) := by
  induction xs generalizing h s log with
  | nil => exact ⟨h,rfl,before,rep,rfl⟩
  | cons row xs ih =>
    cases row with
    | none => rfl
    | some row =>
      obtain ⟨a,v⟩ := row
      obtain ⟨valid,fixed⟩ := ok a v (List.mem_cons_self ..)
      have tail : Safe base xs := fun k x hk => ok k x (List.mem_cons_of_mem _ hk)
      rw [run,oracle]
      have atA : s.read a = (h.cells a).map (patch base) := congrFun rep.symm _
      cases slot : h.cells a with
      | some old =>
        rw [slot] at atA
        have prior : advance h.used a = h.used := by
          funext k
          have low := before a old slot
          by_cases eq : k = a.segment
          · subst k; simp [advance, Nat.max_eq_left low]
          · simp [advance,eq]
        by_cases same : patch base old = v
        · have w := Store.write_same (show s.read a = some v by simpa [same] using atA)
          simp only [if_pos same,w]
          have rest := ih log tail before rep
          cases oracleEq : oracle s xs <;> simpa [agrees, extent, prior, oracleEq] using rest
        · have w := Store.write_conflict (show s.read a = some (patch base old) from atA) valid.2 same
          simp only [if_neg same,w]
          rfl
      | none =>
        rw [slot] at atA
        have existsWrite : ∃ t, s.write a v = .ok t := by simp [Store.write, valid, atA]
        obtain ⟨t,w⟩ := existsWrite
        have next : view base (install h a v) = t.read := by
          funext k
          rw [Store.read_write w, ← rep]
          by_cases eq : a = k <;> simp [view, install, eq, fixed]
        rw [w]
        have rest := ih ((a,h.used a.segment) :: log) tail (covered before _ _) next
        cases oracleEq : oracle t xs <;>
          simpa [agrees, extent, oracleEq, undo_install h a v slot, show
            (install h a v).used = advance h.used a by rfl] using rest

theorem atomic_failure {base : Nat → Address} {h : Heap} {s : Store} {xs : Input}
    {e : StepError} (ok : Safe base xs) (before : Covers h) (rep : view base h = s.read)
    (fail : oracle s xs = .error e) : run base h [] xs = .fail e h := by
  have result := simulate [] ok before rep
  rw [fail] at result
  exact result

/-- With total representable rules, translate both fields of every
    nonempty temporary row. The postcondition uses the original Store API
    given the nonhole rows in C scan order. -/
theorem relocate_all {base : Nat → Address} {h : Heap} {s : Store} (xs : List Row)
    (real : ∀ i, 0 ≤ (base i).segment)
    (fits : ∀ r ∈ xs, (translate base r).1.Valid64 ∧ (translate base r).2.Valid64)
    (before : Covers h) (rep : view base h = s.read) :
    let moved := xs.map (translate base)
    agrees base h [] (moved.map some) (run base h [] (moved.map some))
      (s.writeMany moved) := by
  intro moved
  rw [← all_resolved]
  apply simulate [] _ before rep
  intro a v hv
  obtain ⟨p,hp,eq⟩ := List.mem_map.mp hv
  obtain ⟨r,hr,rfl⟩ := List.mem_map.mp hp
  cases Option.some.inj eq
  refine ⟨fits _ hr,?_⟩
  obtain ⟨key,val⟩ := r
  cases val with
  | felt => rfl
  | relocatable ptr =>
    obtain ⟨seg,k⟩ := ptr
    cases seg with
    | ofNat => rfl
    | negSucc i =>
      have pos := real i
      simp only [patch, relocate]
      cases he : (base i).segment with
      | ofNat => rfl
      | negSucc j => omega

end CMove

#print axioms CMove.undo_install
#print axioms CMove.all_resolved
#print axioms CMove.simulate
#print axioms CMove.atomic_failure
#print axioms CMove.relocate_all
