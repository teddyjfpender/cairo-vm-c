/- Pure scheduler model for transaction hashes in tx.c. A successful
   permutation, including a full-state hit or a duplicate row, is one
   atomic transition. Word arithmetic and the permutation are abstract.
   The statements do not assume injectivity, or any algebraic property
   of the permutation. -/
namespace Blockifier.Invoke

variable {W S : Type}

structure Kernel (W S : Type) where
  zero : W
  one : W
  initial : S
  absorb : S → W × W → S
  digest : S → W

variable (k : Kernel W S)

/-- Scalar rule for an array of public words. -/
def scalar (s : S) : List W → S
  | [] => k.absorb s (k.one, k.zero)
  | [x] => k.absorb s (x, k.one)
  | x :: y :: more => scalar (k.absorb s (x, y)) more

def hash (xs : List W) := k.digest (scalar k k.initial xs)

/-- A scheduler job handles a sequence of pairs, with the last pair
    treated like any other permutation input. -/
def pairs : List W → List (W × W)
  | [] => [(k.one, k.zero)]
  | [x] => [(x, k.one)]
  | x :: y :: more => (x,y) :: pairs more

theorem padding (s : S) : ∀ xs, (pairs k xs).foldl k.absorb s = scalar k s xs
  | [] => rfl
  | [_] => rfl
  | x :: y :: more => padding (k.absorb s (x,y)) more

/-- Indexed reads in next_miss. At the first position beyond the input,
    read one. Any remaining position in the pair reads zero. -/
def paddedWord (xs : List W) (i : Nat) :=
  if h : i < xs.length then xs[i] else if i = xs.length then k.one else k.zero

theorem indexed_padding (xs : List W) (i : Nat) :
    (pairs k xs)[i]? = if 2*i ≤ xs.length then
      some (paddedWord k xs (2*i), paddedWord k xs (2*i+1)) else none := by
  induction i generalizing xs with
  | zero =>
    cases xs with
    | nil => simp [pairs, paddedWord]
    | cons x more => cases more <;> simp [pairs, paddedWord]
  | succ i ih =>
    cases xs with
    | nil => simp [pairs, Nat.mul_succ]
    | cons x more =>
      cases more with
      | nil =>
        have bound : ¬ 2 * (i+1) ≤ 1 := by omega
        simp [pairs, bound]
      | cons y rest =>
        simp only [pairs, List.getElem?_cons_succ, ih, List.length_cons, Nat.mul_succ]
        rw [show 2*i+2+1 = 2*i+1+2 by omega]
        simp [paddedWord]

structure Job (A S : Type) where
  state : S
  pending : List (A × A)

def beginJob (xs : List W) : Job W S := ⟨k.initial, pairs k xs⟩

def finish (j : Job W S) : W := k.digest (j.pending.foldl k.absorb j.state)

def advance (j : Job W S) : Job W S :=
  match j.pending with
  | [] => j
  | p :: ps => ⟨k.absorb j.state p, ps⟩

theorem finish_begin (xs : List W) : finish k (beginJob k xs) = hash k xs :=
  congrArg k.digest (padding k k.initial xs)

theorem finish_advance (j : Job W S) : finish k (advance k j) = finish k j := by
  cases j with
  | mk s ps => cases ps <;> rfl

inductive Word (W : Type)
  | immediate (x : W)
  | feeHash
  | dataHash

structure Frame (W S : Type) where
  fees : Job W S
  data : Job W S
  outer : Job (Word W) S

/-- The specification can use a job's eventual result immediately. -/
def resolve (fees data : W) : Word W → W
  | .immediate x => x
  | .feeHash => fees
  | .dataHash => data

def expected (f : Frame W S) : W :=
  let word := resolve (finish k f.fees) (finish k f.data)
  k.digest (f.outer.pending.foldl
    (fun s p => k.absorb s (word p.1, word p.2)) f.outer.state)

/-- The scheduler can only use a digest once its producer has finished. -/
def ready (f : Frame W S) : Word W → Option W
  | .immediate x => some x
  | .feeHash => if f.fees.pending.isEmpty then some (k.digest f.fees.state) else none
  | .dataHash => if f.data.pending.isEmpty then some (k.digest f.data.state) else none

theorem ready_correct (f : Frame W S) (x : Word W) (v : W)
    (h : ready k f x = some v) :
    v = resolve (finish k f.fees) (finish k f.data) x := by
  cases x with
  | immediate x => exact (Option.some.inj h).symm
  | feeHash =>
    cases eq : f.fees.pending <;> simp [ready, eq, resolve, finish] at h ⊢
    exact h.symm
  | dataHash =>
    cases eq : f.data.pending <;> simp [ready, eq, resolve, finish] at h ⊢
    exact h.symm

inductive Part
  | fees | data | outer

def step (f : Frame W S) : Part → Frame W S
  | .fees => {f with fees := advance k f.fees}
  | .data => {f with data := advance k f.data}
  | .outer =>
    match f.outer.pending with
    | [] => f
    | (x,y) :: ps =>
      match ready k f x, ready k f y with
      | some a, some b => {f with outer := ⟨k.absorb f.outer.state (a,b), ps⟩}
      | _, _ => f

theorem step_preserves (f : Frame W S) (p : Part) : expected k (step k f p) = expected k f := by
  cases p with
  | fees | data => simp [step, expected, finish_advance]
  | outer =>
    cases rest : f.outer.pending with
    | nil => simp [step, rest]
    | cons pair ps =>
      rcases pair with ⟨x,y⟩
      cases hx : ready k f x with
      | none => simp [step, rest, hx]
      | some a =>
        cases hy : ready k f y with
        | none => simp [step, rest, hx, hy]
        | some b =>
          simp [step, rest, hx, hy, expected, ready_correct k f x a hx, ready_correct k f y b hy]

def remaining (f : Frame W S) : Nat :=
  f.fees.pending.length + f.data.pending.length + f.outer.pending.length

/-- A waiting consumer never blocks all three jobs. -/
theorem progress (f : Frame W S) (h : 0 < remaining f) :
    ∃ p, remaining (step k f p) < remaining f := by
  cases hf : f.fees.pending with
  | cons p ps => exact ⟨.fees, by simp [step, remaining, advance, hf]⟩
  | nil =>
    cases hd : f.data.pending with
    | cons p ps => exact ⟨.data, by simp [step, remaining, advance, hd]⟩
    | nil =>
      cases ho : f.outer.pending with
      | nil => simp [remaining, hf, hd, ho] at h
      | cons pair ps =>
        rcases pair with ⟨x,y⟩
        refine ⟨.outer, ?_⟩
        cases x <;> cases y <;> simp [step, remaining, ho, ready, hf, hd]

/-- Eligible INVOKE V3 inputs, after all envelope and word checks.
    Fee bounds here are the already packed resource words. -/
structure Request (W : Type) where
  invoke : W
  version : W
  sender : W
  tip : W
  l1 : W
  l2 : W
  l1data : W
  chain : W
  nonce : W
  calldata : List W

def scalarV3 (r : Request W) : W :=
  hash k [r.invoke, r.version, r.sender, hash k [r.tip, r.l1, r.l2, r.l1data],
          hash k [], r.chain, r.nonce, k.zero, hash k [], hash k r.calldata]

def stage (r : Request W) : Frame W S :=
  ⟨beginJob k [r.tip, r.l1, r.l2, r.l1data],
   beginJob k r.calldata,
   ⟨k.initial, [(.immediate r.invoke, .immediate r.version),
                (.immediate r.sender, .feeHash),
                (.immediate (hash k []), .immediate r.chain),
                (.immediate r.nonce, .immediate k.zero),
                (.immediate (hash k []), .dataHash),
                (.immediate k.one, .immediate k.zero)]⟩⟩

theorem expected_stage (r : Request W) : expected k (stage k r) = scalarV3 k r := by
  simp only [expected, stage, finish_begin]
  rfl

variable {n : Nat}

def scheduled (rows : Fin n → Frame W S) (action : Fin n × Part) (i : Fin n) :=
  if action.1 = i then step k (rows i) action.2 else rows i

theorem interleaving (rows : Fin n → Frame W S) (actions : List (Fin n × Part)) (i : Fin n) :
    expected k (actions.foldl (scheduled k) rows i) = expected k (rows i) := by
  induction actions generalizing rows with
  | nil => rfl
  | cons a actions ih =>
    rw [List.foldl_cons, ih]
    unfold scheduled
    split
    · exact step_preserves k _ _
    · rfl

/-- Any completed slot has its own scalar transaction digest, for all
    job interleavings including repeated attempts at a blocked pair. -/
theorem completed (requests : Fin n → Request W) (actions : List (Fin n × Part)) (i : Fin n) :
    let result := actions.foldl (scheduled k) (fun j => stage k (requests j)) i
    result.outer.pending = [] → k.digest result.outer.state = scalarV3 k (requests i) := by
  intro result done
  have e := interleaving k (fun j => stage k (requests j)) actions i
  rw [expected_stage] at e
  change expected k result = _ at e
  simpa [expected, done] using e

/-- When a longest-first schedule stores results at their source slots,
    recovering a slot needs only a lane mapped to that slot. -/
theorem scattered (requests : Fin n → Request W) (order : Fin n → Fin n)
    (actions : List (Fin n × Part)) (lane slot : Fin n) (assigned : order lane = slot) :
    let result := actions.foldl (scheduled k) (fun j => stage k (requests (order j))) lane
    result.outer.pending = [] → k.digest result.outer.state = scalarV3 k (requests slot) := by
  subst slot
  exact completed k (fun j => requests (order j)) actions lane

end Blockifier.Invoke
