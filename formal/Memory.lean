import CairoVM.Memory.Store

/-! Memory projection of end-of-run transfer and repeated ASSERT_EQ copies.
    Uses the repository's checked host64 store, including exact retry and
    conflict semantics. Heap management and C source refinement are separate. -/
namespace CMemory
open CairoVM

abbrev Row := Address × Value

/-- Each real address is unchanged. Negative segment -1-i uses the ith
    flattened pointer rule. The caller checks capacities and the host bound
    on the *end* of every segment, including holes. -/
def relocate (base : Nat → Address) : Address → Address
  | ⟨.ofNat i,k⟩ => ⟨.ofNat i,k⟩
  | ⟨.negSucc i,k⟩ => ⟨(base i).segment, (base i).offset + k⟩

def translate (base : Nat → Address) (r : Row) : Row :=
  (relocate base r.1, match r.2 with
    | .felt f => .felt f
    | .relocatable a => .relocatable (relocate base a))

/-- A link via another temporary segment contributes its offset once.
    Pointer offsets need not lie inside the source segment. -/
theorem chain (base : Nat → Address) (i j d k : Nat)
    (link : base i = relocate base ⟨.negSucc j,d⟩) :
    relocate base ⟨.negSucc i,k⟩ = relocate base ⟨.negSucc j,d+k⟩ := by
  simp [relocate, link, Nat.add_assoc]

/-- An installed batch has precisely the translated graph, including
    duplicates. This also excludes stray writes in gaps. -/
theorem graph {xs : List Row} {t : Store}
    (ok : Store.empty.writeMany xs = .ok t) (a : Address) (v : Value) :
    t.read a = some v ↔ (a,v) ∈ xs := by
  constructor
  · intro found
    by_cases h : ∃ w, (a,w) ∈ xs
    · obtain ⟨w,hw⟩ := h
      have eq : t.read a = some w := (Store.writeMany_sound ok).2 _ hw
      rw [found] at eq
      exact Option.some.inj eq ▸ hw
    · have absent : ∀ p ∈ xs, p.1 ≠ a := by
        rintro ⟨k,w⟩ mem rfl
        exact h ⟨w,mem⟩
      rw [Store.read_writeMany_of_absent ok absent, Store.read_empty] at found
      contradiction
  · exact (Store.writeMany_sound ok).2 _

theorem conflicting_alias {base : Nat → Address} {xs : List Row} {r s : Row}
    (hr : r ∈ xs) (hs : s ∈ xs)
    (same : (translate base r).1 = (translate base s).1)
    (different : (translate base r).2 ≠ (translate base s).2) :
    ∀ t, Store.empty.writeMany (xs.map (translate base)) ≠ .ok t := by
  intro t ok
  have readR := (Store.writeMany_sound ok).2 _ (List.mem_map_of_mem hr)
  have readS := (Store.writeMany_sound ok).2 _ (List.mem_map_of_mem hs)
  rw [same,readS] at readR
  exact different (Option.some.inj readR.symm)

/-- Exactly the pairwise condition used by Memory.qnt. The plan has
    already checked the host bounds of the translated addresses and words.
    There is no assumption that the transfer succeeds or is injective. -/
theorem compatible_iff (xs : List Row)
    (valid : ∀ r ∈ xs, r.1.Valid64 ∧ r.2.Valid64) :
    (∃ t, Store.empty.writeMany xs = .ok t) ↔
      ∀ r ∈ xs, ∀ s ∈ xs, r.1 = s.1 → r.2 = s.2 := by
  constructor
  · rintro ⟨t, ok⟩ r hr s hs eq
    have h := (Store.writeMany_sound ok).2 r hr
    rw [eq, (Store.writeMany_sound ok).2 s hs] at h
    exact (Option.some.inj h).symm
  · intro agrees
    classical
    let view : MemoryView := fun a =>
      if h : ∃ v, (a,v) ∈ xs then some h.choose else none
    have empty : view.Extends Store.empty.read := by
      intro a v h
      rw [Store.read_empty] at h
      contradiction
    have rows : ∀ r ∈ xs, r.1.Valid64 ∧ r.2.Valid64 ∧ view r.1 = some r.2 := by
      rintro ⟨a,v⟩ hv
      obtain ⟨ha,hv'⟩ := valid _ hv
      refine ⟨ha,hv',?_⟩
      have ex : ∃ w, (a,w) ∈ xs := ⟨v,hv⟩
      change view a = some v
      simp only [view, dif_pos ex]
      exact congrArg some (agrees _ ex.choose_spec _ hv rfl)
    obtain ⟨t,ok,_⟩ := Store.writeMany_complete empty rows
    exact ⟨t,ok⟩

/-- In particular a reverse scan and a forward scan agree on success
    and on every final read. Does not equate the first diagnostics. -/
theorem reorder {xs ys : List Row} {t : Store} (perm : xs.Perm ys)
    (ok : Store.empty.writeMany xs = .ok t) :
    ∃ u, Store.empty.writeMany ys = .ok u ∧ u.read = t.read := by
  obtain ⟨ext, rows⟩ := Store.writeMany_sound ok
  have allRows : ∀ p ∈ ys, p.1.Valid64 ∧ p.2.Valid64 ∧ t.read p.1 = some p.2 := by
    intro p hp
    have r := rows p (perm.mem_iff.mpr hp)
    exact ⟨(Store.valid_of_read r).1, (Store.valid_of_read r).2, r⟩
  obtain ⟨u,ok',_⟩ := Store.writeMany_complete ext allRows
  refine ⟨u,ok',?_⟩
  funext a
  have iffSome (v : Value) : u.read a = some v ↔ t.read a = some v := by
    rw [graph ok',graph ok,perm.mem_iff]
  cases hu : u.read a with
  | some v => exact ((iffSome v).mp hu).symm
  | none =>
    cases ht : t.read a with
    | none => rfl
    | some v => exact hu.symm.trans ((iffSome v).mpr ht)

/-- Follow raw pointer rules one at a time. Fuel counts *negative*
    segments visited. Even an offset-zero cycle exhausts fuel. -/
def walk (rule : Nat → Address) : Nat → Address → Option Address
  | _, ⟨.ofNat j,k⟩ => some ⟨.ofNat j,k⟩
  | 0, ⟨.negSucc _,_⟩ => none
  | fuel+1, ⟨.negSucc i,k⟩ =>
    walk rule fuel ⟨(rule i).segment, (rule i).offset + k⟩

/-- Local equations alone permit a fictitious solution on a zero cycle.
    A successful raw walk witnesses termination. On any such path, table
    lookup gives its unique endpoint, including all accumulated offsets. -/
theorem walk_exact (rule flat : Nat → Address) (fuel : Nat) (a b : Address)
    (links : ∀ i, flat i = relocate flat (rule i))
    (ok : walk rule fuel a = some b) : relocate flat a = b := by
  induction fuel generalizing a with
  | zero =>
    obtain ⟨i,k⟩ := a
    cases i <;> simp_all only [walk, relocate, Option.some.injEq, reduceCtorEq]
  | succ fuel ih =>
    obtain ⟨i,k⟩ := a
    cases i with
    | ofNat j => exact Option.some.inj ok
    | negSucc j =>
      have step : relocate flat ⟨.negSucc j,k⟩ =
          relocate flat ⟨(rule j).segment,(rule j).offset+k⟩ := by
        have h := links j
        cases e : rule j with
        | mk s d =>
          rw [e] at h
          cases s <;> simp [relocate, h, Nat.add_assoc]
      exact step.trans (ih _ ok)

/-- Path compression preserves translations of *both* fields. This
    includes aliases that coincide only after pointer substitution. -/
theorem walk_row (rule flat : Nat → Address) (fuel : Nat) (a b p q : Address)
    (links : ∀ i, flat i = relocate flat (rule i))
    (dst : walk rule fuel a = some b) (ptr : walk rule fuel p = some q) :
    translate flat (a, .relocatable p) = (b, .relocatable q) := by
  simp [translate, walk_exact rule flat fuel a b links dst,
    walk_exact rule flat fuel p q links ptr]

/-- Preflight visits the segments containing negative pointers in
    nondecreasing order, with duplicates when a segment has several. -/
def track (span : Nat × Nat) (i : Nat) := (min span.1 i, i+1)

private theorem extend_span (is : List Nat) (sorted : is.Pairwise (· ≤ ·))
    (s : Nat × Nat) (i : Nat)
    (prior : s.1 ≤ i ∧ i < s.2 ∨ i ∈ is)
    (ahead : ∀ j ∈ is, s.2 ≤ j+1) :
    (is.foldl track s).1 ≤ i ∧ i < (is.foldl track s).2 := by
  induction is generalizing s with
  | nil => simpa using prior
  | cons j js ih =>
    obtain ⟨head,tail⟩ := List.pairwise_cons.mp sorted
    simp only [List.foldl_cons]
    apply ih tail
    · have h := ahead j (by simp)
      simp only [track, List.mem_cons] at prior ⊢
      rcases prior with p | rfl | p
      · left; omega
      · left; omega
      · exact Or.inr p
    · intro k hk
      exact Nat.succ_le_succ (head k hk)

/-- Empty and singleton intervals need no special sentinel segment. -/
theorem span_covers {is : List Nat} (sorted : is.Pairwise (· ≤ ·))
    (count i : Nat) (hit : i ∈ is) :
    let span := is.foldl track (count,0)
    span.1 ≤ i ∧ i < span.2 :=
  extend_span is sorted (count,0) i (Or.inr hit) (by simp)

def patch (flat : Nat → Address) : Value → Value
  | .felt f => .felt f
  | .relocatable a => .relocatable (relocate flat a)

/-- The commit pass only has to cover the original unresolved words.
    A new installation in a former hole already contains its final pointer.
    Quantify over an arbitrary occupied cell after the successful move. -/
theorem skip_rescan (flat : Nat → Address) (real : ∀ k, 0 ≤ (flat k).segment)
    {is : List Nat} (sorted : is.Pairwise (· ≤ ·)) (count i : Nat) (value : Value)
    (origin : (patch flat value ≠ value → i ∈ is) ∨ ∃ raw, value = patch flat raw) :
    let span := is.foldl track (count,0)
    (if span.1 ≤ i ∧ i < span.2 then patch flat value else value) = patch flat value := by
  intro span
  split
  · rfl
  next outside =>
    rcases origin with old | ⟨raw,rfl⟩
    · apply Classical.byContradiction
      intro h
      exact outside (span_covers sorted count i (old (Ne.symm h)))
    cases raw with
    | felt => rfl
    | relocatable a =>
      obtain ⟨seg,off⟩ := a
      cases seg with
      | ofNat => rfl
      | negSucc k =>
        have h := real k
        simp only [patch, relocate]
        cases e : (flat k).segment with
        | ofNat => rfl
        | negSucc => omega

def stack (i : Nat) : Address := ⟨1,i⟩

def fill (x : Value) (ap : Nat) : Nat → List Row
  | 0 => []
  | n+1 => (stack ap,x) :: fill x (ap+1) n

/-- Read AP[-1] on each instruction. Parameter i is the first source
    offset, so the initial AP is i+1. The copy plan also checks FP[-1]. -/
def feedback (s : Store) (i : Nat) : Nat → Except StepError Store
  | 0 => .ok s
  | n+1 =>
    match s.read (stack i) with
    | none => .error (.missingCell (stack i))
    | some x =>
      match s.write (stack (i+1)) x with
      | .error e => .error e
      | .ok u => feedback u (i+1) n

/-- One snapshot suffices for *every* permitted prefix. The caller clips
    the span at budget, hints, stop PC and capacity. No assumption that the
    snapshotted word is a felt or that its pointer targets an assigned cell. -/
theorem snapshot {s : Store} {i : Nat} {x : Value}
    (source : s.read (stack i) = some x) (n : Nat) :
    feedback s i n = s.writeMany (fill x (i+1) n) := by
  induction n generalizing i s with
  | zero => rfl
  | succ n ih =>
    simp only [feedback, source, fill, Store.writeMany]
    cases hw : s.write (stack (i+1)) x with
    | error => rfl
    | ok u => exact ih (by simpa using Store.read_write hw (stack (i+1)))

/-- Number of instructions remaining after the budget check and the
    class runner's stop test. A halt in immediate data is never visited. -/
def clip (pc width halt n : Nat) : Nat :=
  if halt > pc ∧ halt - pc < n * width then
    if width = 1 then halt - pc
    else if (halt - pc) % 2 = 0 then (halt - pc) / 2 else n
  else n

/-- A fused copy cannot cross a stop on an instruction boundary or
    hide a hint. Equal end counters are sufficient by monotonicity.
    Any further capacity clipping selects a prefix of the same run. -/
theorem repeat_guard (pc width halt span budget : Nat) (bounds : Nat → Nat)
    (sizes : width = 1 ∨ width = 2) (entered : pc ≠ halt)
    (ordered : ∀ i j, i ≤ j → bounds i ≤ bounds j)
    (free : bounds pc = bounds (pc + span * width)) :
    let count := clip pc width halt (min span budget)
    count ≤ span ∧ count ≤ budget ∧
      ∀ i < count, pc + i * width ≠ halt ∧
        bounds (pc + i * width) = bounds (pc + i * width + 1) := by
  intro count
  have fits : count ≤ min span budget := by
    unfold count clip
    rcases sizes with rfl | rfl <;> (repeat' split) <;> omega
  refine ⟨by omega, by omega, ?_⟩
  intro i hi
  constructor
  · unfold count clip at hi
    rcases sizes with rfl | rfl <;> (repeat' split at hi) <;> omega
  · have last : pc + i * width + 1 ≤ pc + span * width := by
      rcases sizes with rfl | rfl <;> omega
    have lo := ordered pc (pc + i * width) (by omega)
    have h := ordered (pc + i * width) (pc + i * width + 1) (by omega)
    have high := ordered _ _ last
    omega

/-- Precise guard for splitting segment zero into the immutable image
    and the mutable suffix for flat export. -/
theorem suffix (base image used i : Nat) (within : i < used - image)
    (fits : base + used < 2^64) :
    base + image + i = base + (image+i) ∧ image ≤ image+i ∧
      image+i < used ∧ base + image + i < 2^64 := by omega

#print axioms chain
#print axioms walk_exact
#print axioms walk_row
#print axioms span_covers
#print axioms skip_rescan
#print axioms graph
#print axioms conflicting_alias
#print axioms compatible_iff
#print axioms repeat_guard
#print axioms reorder
#print axioms snapshot
#print axioms suffix

end CMemory

/- Executable differential oracle. Four optional cells in two temporary
   segments, two optional permanent cells. Include pointers inside both
   kinds of segment. Every assignment is run with three flattenings. -/
namespace CMemory
open CairoVM

def raw : Nat → Address
  | 0 => ⟨2,0⟩ | 1 => ⟨2,1⟩
  | 2 => ⟨-1,0⟩ | 3 => ⟨-1,1⟩
  | 4 => ⟨-2,0⟩ | _ => ⟨-2,1⟩

def proposal (x : Nat) : Value :=
  if x = 1 then .felt 0 else if x = 2 then .felt 1
  else .relocatable ⟨-1,1⟩

def code : Option Value → Nat
  | none => 0
  | some (.felt f) => f.val+1
  | some (.relocatable a) => 10+a.offset

def exampleRow (n a b : Nat) : String := Id.run do
  let mut rows := []
  for i in [:6] do
    let digit := n / 4^i % 4
    if digit ≠ 0 then rows := (raw i, proposal digit) :: rows
  let rules := fun (i : Nat) => (⟨2, if i = 0 then a else b⟩ : Address)
  let result := Store.empty.writeMany (rows.map (translate rules))
  match result with
  | .error _ => return s!"{n} {a} {b} 5"
  | .ok s =>
    let xs := (List.range 4).map (fun i => toString (code (s.read ⟨2,i⟩)))
    return s!"{n} {a} {b} 0 " ++ String.intercalate " " xs

end CMemory

def main (args : List String) : IO Unit := do
  let [path] := args | throw (IO.userError "expected output path")
  IO.FS.withFile path .write fun f =>
    for n in [:4096] do
      for (a,b) in [(0,0),(1,0),(2,0)] do
        f.putStrLn (CMemory.exampleRow n a b)
