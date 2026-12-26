import Std

/- Cairo 1 dictionary log. Numbers stand for canonical key/value representatives.
   There is no field arithmetic on values. See Dict.md for the source boundary. -/
namespace CDict

structure Row where
  key : Nat
  old : Nat
  new : Nat

/-- The proposed old word is untrusted. The squash loop checks the per-key
    projection from zero and links every next old word to the preceding new. -/
def chain (k value : Nat) : List Row → Option Nat
  | [] => some value
  | r :: rs =>
    if r.key = k then
      if r.old = value then chain k r.new rs else none
    else chain k value rs

def readAfter (m : Nat → Nat) (r : Row) (k : Nat) := if r.key = k then r.new else m k

/-- Independent chronological dictionary semantics. -/
def executes (m : Nat → Nat) : List Row → (Nat → Nat) → Prop
  | [], out => m = out
  | r :: rs, out => r.old = m r.key ∧ executes (readAfter m r) rs out

theorem squash_iff_execution (rows : List Row) (start out : Nat → Nat) :
    (∀ k, chain k (start k) rows = some (out k)) ↔ executes start rows out := by
  induction rows generalizing start with
  | nil => simp [chain, executes, funext_iff]
  | cons r rs ih =>
    rw [executes, ← ih]
    constructor
    · intro h
      have eq : r.old = start r.key := by
        apply Classical.byContradiction
        intro ne
        simpa [chain, ne] using h r.key
      refine ⟨eq, fun k => ?_⟩
      by_cases e : r.key = k
      · subst k
        simpa [chain, readAfter, eq] using h r.key
      · simpa [chain, readAfter, e] using h k
    · rintro ⟨eq, h⟩ k
      by_cases e : r.key = k
      · subst k
        simpa [chain, readAfter, eq] using h r.key
      · simpa [chain, readAfter, e] using h k

/-- The token index is the access number. No transition reopens a sealed
    dictionary. Destructing a pending entry uses close with value zero. -/
inductive Phase where
  | owned
  | pending (token key old : Nat)
  | sealed

inductive Reach : Nat → List (Nat × Row) → Phase → Prop where
  | initial : Reach 0 [] .owned
  | take {n xs} (k old : Nat) : Reach n xs .owned → Reach (n+1) xs (.pending n k old)
  | close {n xs k old} (v : Nat) : Reach (n+1) xs (.pending n k old) →
      Reach (n+1) (xs ++ [(n, ⟨k,old,v⟩)]) .owned
  | squash {n xs} (out : Nat → Nat) : Reach n xs .owned →
      (∀ k, chain k 0 (xs.map Prod.snd) = some (out k)) → Reach n xs .sealed

theorem closed_once {n xs p} (h : Reach n xs p) :
    xs.map Prod.fst = List.range (match p with | .pending i _ _ => i | _ => n) := by
  induction h with
  | initial => rfl
  | take _ _ _ ih => exact ih
  | close _ _ ih => simp [ih, List.range_succ]
  | squash _ _ _ ih => exact ih

theorem sealed_sound {n xs} (h : Reach n xs .sealed) :
    xs.map Prod.fst = List.range n ∧
    ∃ out, executes (fun _ => 0) (xs.map Prod.snd) out := by
  refine ⟨closed_once h, ?_⟩
  cases h with
  | squash out _ ok => exact ⟨out, (squash_iff_execution _ (fun _ => 0) out).mp ok⟩

/- src/dict.c reads every third cell and sorts (key,index), not whole rows.
   The fast paths must give the same unique sorted permutation. -/
abbrev Access := Nat × Nat
def before (a b : Access) : Prop := a.1 < b.1 ∨ (a.1 = b.1 ∧ a.2 < b.2)
def correct (keys : List Nat) (ys : List Access) : Prop :=
  ys.Perm keys.zipIdx ∧ ys.Pairwise before

theorem unique_order {keys a b} (ha : correct keys a) (hb : correct keys b) : a = b := by
  apply List.Perm.eq_of_sorted _ ha.2 hb.2 (ha.1.trans hb.1.symm)
  intro x y _ _ l r
  unfold before at l r
  omega

private theorem full_cover {xs ys : List Access} (nd : ys.Nodup)
    (len : ys.length = xs.length) (sub : ∀ a ∈ ys, a ∈ xs) : ys.Perm xs := by
  induction ys generalizing xs with
  | nil => cases xs <;> simp_all
  | cons a rest ih =>
    obtain ⟨l, r, rfl⟩ := List.append_of_mem (sub a List.mem_cons_self)
    obtain ⟨fresh, tail⟩ := List.nodup_cons.mp nd
    refine List.Perm.trans (List.Perm.cons a (ih tail ?_ ?_)) List.perm_middle.symm
    · simp at len ⊢
      omega
    · intro b hb
      have ne : b ≠ a := fun h => fresh (h ▸ hb)
      simpa [ne] using sub b (List.mem_cons_of_mem _ hb)

/-- The squash cursor can be adversarial. No assumption of permutation:
    bound key reads, strict chronological order within strictly ascending
    key groups and the exact row count imply coverage without duplicates. -/
theorem cursor_complete {keys : List Nat} {ys : List Access}
    (reads : ∀ a ∈ ys, keys[a.2]? = some a.1)
    (ord : ys.Pairwise before) (count : ys.length = keys.length) :
    correct keys ys := by
  refine ⟨full_cover ?_ (by simpa) (fun a ha => List.mem_zipIdx_iff_getElem?.mpr (reads a ha)), ord⟩
  apply ord.imp
  intro a b h eq
  subst b
  simp [before] at h

theorem key_span {base n used i : Nat} (range : n-1 ≤ (2^64 - 1 - base)/3)
    (fits : base < 2^64) (last : base + (n-1)*3 < used) (step : i < n) :
    base + i*3 < used ∧ base + i*3 < 2^64 := by omega

def ordered : List Nat → Prop
  | x :: y :: rest => x ≤ y ∧ ordered (y :: rest)
  | _ => True

private theorem all_pairs {keys} (ok : ordered keys) : keys.Pairwise (· ≤ ·) := by
  induction keys with
  | nil => simp
  | cons x tail ih =>
    cases tail with
    | nil => simp
    | cons y ys =>
      rw [ordered] at ok
      have p := ih ok.2
      refine List.pairwise_cons.mpr ⟨?_, p⟩
      intro z hz
      rcases List.mem_cons.mp hz with rfl | h
      · exact ok.1
      · exact Nat.le_trans ok.1 (List.rel_of_pairwise_cons p h)

theorem skip_sort {keys} (ok : ordered keys) : correct keys keys.zipIdx := by
  refine ⟨List.Perm.refl _, List.pairwise_iff_getElem.mpr ?_⟩
  intro i j hi hj lt
  have le := List.pairwise_iff_getElem.mp (all_pairs ok) i j
    (by simpa using hi) (by simpa using hj) lt
  simp only [before, List.getElem_zipIdx, Nat.zero_add]
  omega

def bucket (xs : List Access) (k : Nat) := xs.filter (fun x => x.1 == k)
def scatter (xs : List Access) (bound : Nat) := (List.range bound).flatMap (bucket xs)
def smaller (xs : List Access) (k : Nat) := xs.filter (fun x => decide (x.1 < k))

/-- In particular, a verified or generated cursor supplies each key's
    accesses in exactly the order used by chain, including repeated keys. -/
theorem per_key {keys ys} (ok : correct keys ys) (k : Nat) :
    bucket ys k = bucket keys.zipIdx k := by
  apply List.Perm.eq_of_sorted (le := before) _ (ok.2.filter _) _ (ok.1.filter _)
  · intro x y _ _ l r
    unfold before at l r
    omega
  · rw [List.pairwise_filter]
    apply List.pairwise_iff_getElem.mpr
    intro i j hi hj lt
    simp only [List.getElem_zipIdx, before, beq_iff_eq, Nat.zero_add]
    omega

/-- A stable scatter covers every supplied record with key below bound. -/
theorem partition (xs : List Access) (n : Nat) : (scatter xs n).Perm (smaller xs n) := by
  induction n with
  | zero => simp [scatter, smaller]
  | succ n ih =>
    have h := List.filter_append_perm (fun x : Access => decide (x.1 < n)) (smaller xs (n+1))
    have left : (smaller xs (n+1)).filter (fun x => decide (x.1 < n)) = smaller xs n := by
      unfold smaller
      rw [List.filter_filter]
      apply List.filter_congr
      intro x _
      rw [Bool.eq_iff_iff]
      simp only [Bool.and_eq_true, decide_eq_true_eq]
      omega
    have right : (smaller xs (n+1)).filter (fun x => !decide (x.1 < n)) = bucket xs n := by
      unfold smaller bucket
      rw [List.filter_filter]
      apply List.filter_congr
      intro x _
      rw [Bool.eq_iff_iff]
      simp
      omega
    rw [left, right] at h
    unfold scatter
    rw [List.range_succ, List.flatMap_append, List.flatMap_singleton]
    exact (ih.append_right _).trans h

/-- Prefix sum plus any valid offset in this key's bucket is in bounds. -/
theorem scatter_bound (xs : List Access) (k i : Nat) (hi : i < (bucket xs k).length) :
    (scatter xs k).length + i < xs.length := by
  have h := (partition xs (k+1)).length_eq
  rw [scatter, List.range_succ, List.flatMap_append, List.flatMap_singleton,
      List.length_append] at h
  have le : (smaller xs (k+1)).length ≤ xs.length := List.length_filter_le _ _
  unfold scatter
  omega

theorem count_sort {keys : List Nat} {bound : Nat} (fits : ∀ k ∈ keys, k < bound) :
    correct keys (scatter keys.zipIdx bound) := by
  constructor
  · have h := partition keys.zipIdx bound
    have full : smaller keys.zipIdx bound = keys.zipIdx := by
      apply List.filter_eq_self.mpr
      exact fun _ hx => decide_eq_true (fits _ (List.fst_mem_of_mem_zipIdx hx))
    rw [full] at h
    exact h
  · refine List.pairwise_flatMap.mpr ⟨?_, ?_⟩
    · intro k _
      rw [bucket, List.pairwise_filter]
      apply List.pairwise_iff_getElem.mpr
      intro i j hi hj lt
      simp only [List.getElem_zipIdx, before, beq_iff_eq, Nat.zero_add]
      omega
    · apply List.Pairwise.imp _ List.pairwise_lt_range
      intro k l lt x hx y hy
      simp [bucket] at hx hy
      exact Or.inl (by omega)

/-- LP64 scatter projected to mathematical keys and indices. Mirrors the
    successive bin increments and slot updates of dict_bins.h. -/
def shift (p : Nat → Nat) (k t : Nat) : Nat := if k = t then p t + 1 else p t

def fill (p : Nat → Nat) (out : List Access) : List Access → List Access
  | [] => out
  | x :: xs => fill (shift p x.1) (out.set (p x.1) x) xs

private theorem fill_layout (b : Nat) (target xs out : List Access) (p : Nat → Nat)
    (size : out.length = target.length)
    (keys : ∀ x ∈ xs, x.1 < b)
    (layout : ∀ k < b, ∀ j, j < (bucket xs k).length →
      target[p k+j]? = (bucket xs k)[j]?)
    (cover : ∀ i < target.length, out[i]? = target[i]? ∨
      ∃ k < b, ∃ j, j < (bucket xs k).length ∧ i = p k + j) :
    fill p out xs = target := by
  induction xs generalizing p out with
  | nil =>
    apply List.ext_getElem?; intro i
    by_cases h : i < target.length
    · simpa [bucket, fill] using cover i h
    · have e : target.length ≤ i := by omega
      simp [fill, List.getElem?_eq_none_iff.mpr e,
        List.getElem?_eq_none_iff.mpr (show out.length ≤ i by omega)]
  | cons x xs ih =>
    have here : target[p x.1]? = some x := by
      simpa [bucket] using layout x.1 (keys x List.mem_cons_self) 0 (by simp [bucket])
    have room : p x.1 < out.length := by
      have ⟨lt,_⟩ := List.getElem?_eq_some_iff.mp here
      omega
    rw [fill]
    apply ih _ _ (by simpa) (fun t ht => keys t (List.mem_cons_of_mem _ ht))
    · intro k hk j hj
      by_cases h : x.1 = k
      · subst k
        have a := layout x.1 hk (j+1) (by simpa [bucket] using hj)
        simpa [bucket, shift, Nat.add_assoc, Nat.add_comm 1] using a
      · simpa [shift, bucket, h] using layout k hk j (by simpa [bucket,h] using hj)
    · intro i hi
      by_cases eq : p x.1 = i
      · subst i
        exact Or.inl ((List.getElem?_set_self room).trans here.symm)
      rw [List.getElem?_set, if_neg eq]
      rcases cover i hi with ok | ⟨k,hk,j,hj,dst⟩
      · exact Or.inl ok
      right
      refine ⟨k,hk,?_⟩
      by_cases h : x.1 = k
      · subst k
        simp [bucket] at hj
        exact ⟨j-1, by simp [bucket]; omega, by simp [shift]; omega⟩
      · exact ⟨j, by simpa [bucket,h] using hj, by simpa [shift,h] using dst⟩

private theorem extend_scatter (xs : List Access) (k : Nat) :
    scatter xs (k+1) = scatter xs k ++ bucket xs k := by
  simp [scatter, List.range_succ]

private theorem bin_layout (xs : List Access) (k b j : Nat)
    (small : k < b) (lt : j < (bucket xs k).length) :
    (scatter xs b)[(scatter xs k).length+j]? = (bucket xs k)[j]? := by
  induction b with
  | zero => omega
  | succ b ih =>
    rw [extend_scatter]
    by_cases eq : k = b
    · subst k
      rw [List.getElem?_append_right (by omega)]
      simp
    · have e := ih (by omega)
      have room : (scatter xs k).length+j < (scatter xs b).length := by
        rw [List.getElem?_eq_getElem lt] at e
        exact (List.getElem?_eq_some_iff.mp e).choose
      rw [List.getElem?_append_left room, e]

theorem stable_scatter {keys : List Nat} {bound : Nat}
    (fits : ∀ k ∈ keys, k < bound) (out : List Access) (size : out.length = keys.length) :
    fill (fun k => (scatter keys.zipIdx k).length) out keys.zipIdx =
      scatter keys.zipIdx bound := by
  apply fill_layout bound
  · rw [(count_sort fits).1.length_eq, List.length_zipIdx, size]
  · exact fun x hx => fits x.1 (List.fst_mem_of_mem_zipIdx hx)
  · exact fun k hk j hj => bin_layout _ k bound j hk hj
  · intro i hi
    right
    clear fits
    induction bound with
    | zero => simp [scatter] at hi
    | succ b ih =>
      rw [extend_scatter, List.length_append] at hi
      by_cases h : i < (scatter keys.zipIdx b).length
      · obtain ⟨k,hk,t⟩ := ih h
        exact ⟨k,by omega,t⟩
      · exact ⟨b,by omega, i - (scatter keys.zipIdx b).length, by omega, by omega⟩

#print axioms stable_scatter
#print axioms squash_iff_execution
#print axioms closed_once
#print axioms sealed_sound
#print axioms unique_order
#print axioms cursor_complete
#print axioms per_key
#print axioms key_span
#print axioms skip_sort
#print axioms partition
#print axioms scatter_bound
#print axioms count_sort
end CDict
