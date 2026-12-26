import formal.Dict

/- The list operations in src/dict_bins.h, with machine words represented by
   naturals. VeriFast checks the C accesses and overflow preconditions. Here
   the width is arbitrary, with 256 bins in the byte-key specialization. -/
namespace CDictScatter
open CDict

def nth (xs : List Nat) (k : Nat) : Nat := xs[k]?.getD 0

def bump (xs : List Nat) (k : Nat) := xs.set k (nth xs k + 1)

def addAll (xs : List Nat) : List Nat → List Nat
  | [] => xs
  | k :: ks => addAll (bump xs k) ks

def offsets : List Nat → Nat → List Nat
  | [], _ => []
  | x :: xs, start => start :: offsets xs (start + x)

def histogram (width : Nat) (keys : List Nat) :=
  addAll (List.replicate width 0) keys

def starts (width : Nat) (keys : List Nat) := offsets (histogram width keys) 0

private theorem bump_at {xs : List Nat} {k : Nat} (h : k < xs.length) (j : Nat) :
    nth (bump xs k) j = shift (nth xs) k j := by
  by_cases eq : k = j
  · subst j
    simp [bump, nth, shift, h]
  · simp [bump, nth, shift, eq]

private theorem add_length (xs keys : List Nat) : (addAll xs keys).length = xs.length := by
  induction keys generalizing xs with
  | nil => rfl
  | cons _ _ ih => simp [addAll, ih, bump]

private theorem offsets_length (xs : List Nat) (n : Nat) :
    (offsets xs n).length = xs.length := by
  induction xs generalizing n with
  | nil => rfl
  | cons _ _ ih => simp [offsets, ih]

private theorem add_count (xs keys : List Nat) (k : Nat) (hk : k < xs.length) :
    nth (addAll xs keys) k = nth xs k + keys.count k := by
  induction keys generalizing xs with
  | nil => simp [addAll]
  | cons j js ih =>
    rw [addAll, ih _ (by simpa [bump]), List.count_cons]
    by_cases eq : j = k
    · subst j
      simp [bump_at hk, shift, Nat.add_assoc, Nat.add_comm 1]
    · simp [nth, bump, eq]

theorem histogram_count {width k : Nat} (hk : k < width) (keys : List Nat) :
    nth (histogram width keys) k = keys.count k := by
  rw [histogram, add_count _ _ _ (by simpa)]
  simp [nth, hk]

private theorem offsets_step (xs : List Nat) (n k : Nat) (h : k+1 < xs.length) :
    nth (offsets xs n) (k+1) = nth (offsets xs n) k + nth xs k := by
  induction k generalizing xs n with
  | zero =>
    match xs with
    | _ :: _ :: _ => rfl
    | [] | [_] => simp at h
  | succ k ih =>
    cases xs with
    | nil => simp at h
    | cons x xs =>
      simpa only [nth, offsets, List.getElem?_cons_succ] using
        ih xs (n+x) (by simpa using h)

private theorem bucket_size (keys : List Nat) (k i : Nat) :
    (bucket (keys.zipIdx i) k).length = keys.count k := by
  induction keys generalizing i with
  | nil => simp [bucket]
  | cons x xs ih =>
    unfold bucket at *
    by_cases eq : x = k <;> simp [List.zipIdx_cons, eq, ih]

private theorem start_at {width k : Nat} (hk : k < width) (keys : List Nat) :
    nth (starts width keys) k = (scatter keys.zipIdx k).length := by
  have size : (histogram width keys).length = width := by
    simp [histogram, add_length]
  unfold starts
  induction k with
  | zero =>
    cases h : histogram width keys with
    | nil => simp [h] at size; omega
    | cons _ _ => simp [offsets, nth, scatter]
  | succ k ih =>
    rw [offsets_step _ _ _ (by omega), ih (by omega), histogram_count (by omega)]
    simp only [scatter, List.range_succ, List.flatMap_append, List.flatMap_singleton,
      List.length_append, bucket_size]

/-- After processing any prefix, a bin points just past all smaller keys
    and all occurrences of this key in that prefix. -/
theorem rank {width k : Nat} (hk : k < width) (keys seen : List Nat) :
    nth (addAll (starts width keys) seen) k =
      (smaller keys.zipIdx k).length + seen.count k := by
  rw [add_count _ _ _ (by simpa [starts, offsets_length, histogram, add_length]),
    start_at hk, (partition _ _).length_eq]

/-- Exactly the five optional words in a VeriFast output cell. Scratch may
    start with stale values or uninitialized words. -/
abbrev Cell := List (Option Nat) × Option Nat

def word (a : Access) : Cell := ([some a.1, some 0, some 0, some 0], some a.2)

/-- The recursive scatter postcondition in dict_bins.h. The index is the
    original position, independent of the contents of the scratch array. -/
def place (bins : List Nat) : List Nat → List Cell → Nat → List Cell
  | [], out, _ => out
  | k :: ks, out, i =>
    place (bump bins k) ks (out.set (nth bins k) (word (k,i))) (i+1)

def distribute (width : Nat) (keys : List Nat) (out : List Cell) :=
  place (starts width keys) keys out 0

/-- A malformed cell projects outside the legal key range. -/
def decode (width : Nat) (v : Cell) : Access :=
  let a := ((v.1.head?.getD none).getD 0, v.2.getD 0)
  if v = word a then a else (width, 0)

private theorem decode_word (width : Nat) (a : Access) :
    decode width (word a) = a := by simp [decode, word]

private theorem canonical {v : Cell} {width : Nat} (lt : (decode width v).1 < width) :
    word (decode width v) = v := by
  simp only [decode] at *
  split
  · symm; assumption
  · rename_i bad
    rw [if_neg bad] at lt
    exact False.elim (Nat.lt_irrefl width lt)

private theorem project_place {width : Nat} (keys bins : List Nat) (out : List Cell) (i : Nat)
    (fits : ∀ k ∈ keys, k < width) (size : bins.length = width)
    (p : Nat → Nat) (same : ∀ k < width, nth bins k = p k) :
    (place bins keys out i).map (decode width) =
      fill p (out.map (decode width)) (keys.zipIdx i) := by
  induction keys generalizing bins out i p with
  | nil => rfl
  | cons k ks ih =>
    have hk := fits k List.mem_cons_self
    rw [place, List.zipIdx_cons, fill, ih _ _ _ (fun x hx => fits x (by simp [hx]))
      (by simp [bump, size]) (shift p k)]
    · rw [List.map_set, decode_word, same k hk]
    · intro j hj
      rw [bump_at (by omega)]
      simp [shift, same j hj]

/-- All output entries match the stable sorted list exactly, including the
    index and every zero high limb. No scratch cell survives. -/
theorem exact_output {width : Nat} {keys : List Nat} (fits : ∀ k ∈ keys, k < width)
    (out : List Cell) (size : out.length = keys.length) :
    distribute width keys out = (scatter keys.zipIdx width).map word := by
  have decoded : (distribute width keys out).map (decode width) =
      scatter keys.zipIdx width := by
    unfold distribute
    rw [project_place _ _ _ _ fits (by simp [starts, offsets_length, histogram, add_length])
      (fun k => (scatter keys.zipIdx k).length) (fun _ hk => start_at hk _)]
    exact stable_scatter fits _ (by simpa)
  rw [← decoded, List.map_map]
  symm
  refine Eq.trans (List.map_congr_left (g := id) ?_) (List.map_id _)
  intro v hv
  apply canonical
  have mem : decode width v ∈ scatter keys.zipIdx width :=
    decoded ▸ List.mem_map_of_mem hv
  exact fits _ (List.fst_mem_of_mem_zipIdx ((count_sort fits).1.mem_iff.mp mem))

def select (rows : List Row) (k : Nat) := rows.filter (fun r => r.key == k)

def fetch (rows : List Row) (width : Nat) (out : List Cell) (k : Nat) :=
  (bucket (out.map (decode width)) k).map (fun a => rows[a.2]?)

private theorem fetch_original (rows : List Row) (k : Nat) :
    (bucket (rows.map Row.key).zipIdx k).map (fun a => rows[a.2]?) =
      (select rows k).map some := by
  rw [List.zipIdx_map, bucket, List.filter_map, List.map_map]
  calc
    _ = (rows.zipIdx.filter (fun a => a.1.key == k)).map (fun a => some a.1) := by
      apply List.map_congr_left
      intro a ha
      exact List.mem_zipIdx_iff_getElem?.mp (List.mem_filter.mp ha).1
    _ = _ := by
      suffices h : ∀ (rs : List Row) i,
          ((rs.zipIdx i).filter (fun a => a.1.key == k)).map (fun a => some a.1) =
          (select rs k).map some from h rows 0
      intro rs
      induction rs with
      | nil => simp [select]
      | cons r rs ih =>
        intro i
        unfold select at *
        by_cases eq : r.key = k <;> simp [eq, List.zipIdx_cons, ih]

/-- Rereading by the generated indices yields every original (key, old, new)
    triple in chronological order for the given key. The option on the left
    makes a missing row observable, including at repeated keys. -/
theorem chronological {width : Nat} {rows : List Row}
    (fits : ∀ r ∈ rows, r.key < width) (out : List Cell) (size : out.length = rows.length)
    (k : Nat) :
    fetch rows width (distribute width (rows.map Row.key) out) k =
      (select rows k).map some := by
  have keys : ∀ x ∈ rows.map Row.key, x < width := by
    intro x hx
    obtain ⟨r, hr, rfl⟩ := List.mem_map.mp hx
    exact fits r hr
  rw [fetch, exact_output keys _ (by simpa), List.map_map]
  have inverse : decode width ∘ word = id := funext (decode_word width)
  rw [inverse, List.map_id, per_key (count_sort keys), fetch_original]

/-- Cairo squash starts at zero, rejects missing rows and wrong old values,
    and carries the new value into the next check for this key. -/
def replay (k value : Nat) : List (Option Row) → Option Nat
  | [] => some value
  | none :: _ => none
  | some r :: rs =>
    if r.key = k ∧ r.old = value then replay k r.new rs else none

private theorem replay_select (rows : List Row) (k value : Nat) :
    replay k value ((select rows k).map some) = chain k value rows := by
  induction rows generalizing value with
  | nil => rfl
  | cons r rs ih =>
    unfold select at *
    by_cases eq : r.key = k <;> simp [eq, chain, replay, ih]

/-- Byte-key specialization. The old words are arbitrary. All generated
    groups validate with the proposed final values iff the original history
    executes from the default dictionary to exactly that final dictionary. -/
theorem squash_iff_execution {rows : List Row} (fits : ∀ r ∈ rows, r.key < 256)
    (out : List Cell) (size : out.length = rows.length) (final : Nat → Nat) :
    (∀ k, replay k 0 (fetch rows 256 (distribute 256 (rows.map Row.key) out) k) =
      some (final k)) ↔ executes (fun _ => 0) rows final := by
  simp only [chronological fits out size, replay_select]
  exact CDict.squash_iff_execution rows (fun _ => 0) final

#print axioms histogram_count
#print axioms rank
#print axioms exact_output
#print axioms chronological
#print axioms CDictScatter.squash_iff_execution
end CDictScatter
