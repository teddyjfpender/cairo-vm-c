/-! BLAKE2s, from RFC 7693, and the ways to rearrange it that change nothing.

Sources: RFC 7693, sections 2.1 (rotations 16, 12, 8, 7), 2.6 (IV), 2.7
(SIGMA), 3.1 (G), 3.2 (F) and 3.3 (hashing). The encoding of field elements is
Starknet's: a number below 2^63 is two words, high word first, and any other
number eight words, the first with its top bit set. -/
namespace Spec.Blake

abbrev Word := UInt32

/-- The sixteen working words v[0..15]. -/
structure Work where
  (v0 v1 v2 v3 v4 v5 v6 v7 v8 v9 v10 v11 v12 v13 v14 v15 : Word)
deriving DecidableEq, Repr

structure Quad where
  (a b c d : Word)
deriving DecidableEq, Repr

def right (x : Word) (n : Word) : Word := (x >>> n) ||| (x <<< (32 - n))

/-- G, on the four words that it changes. -/
def mix (q : Quad) (x y : Word) : Quad :=
  let a := q.a + q.b + x
  let d := right (q.d ^^^ a) 16
  let c := q.c + d
  let b := right (q.b ^^^ c) 12
  let a := a + b + y
  let d := right (d ^^^ a) 8
  let c := c + d
  let b := right (b ^^^ c) 7
  ⟨a, b, c, d⟩

/-- The eight calls of G in a round, each on its own words of v. -/
inductive Place where
  | col0 | col1 | col2 | col3 | diag0 | diag1 | diag2 | diag3
deriving DecidableEq, Repr

def Work.get (v : Work) : Place → Quad
  | .col0 => ⟨v.v0, v.v4, v.v8, v.v12⟩
  | .col1 => ⟨v.v1, v.v5, v.v9, v.v13⟩
  | .col2 => ⟨v.v2, v.v6, v.v10, v.v14⟩
  | .col3 => ⟨v.v3, v.v7, v.v11, v.v15⟩
  | .diag0 => ⟨v.v0, v.v5, v.v10, v.v15⟩
  | .diag1 => ⟨v.v1, v.v6, v.v11, v.v12⟩
  | .diag2 => ⟨v.v2, v.v7, v.v8, v.v13⟩
  | .diag3 => ⟨v.v3, v.v4, v.v9, v.v14⟩

def Work.set (v : Work) (q : Quad) : Place → Work
  | .col0 => {v with v0 := q.a, v4 := q.b, v8 := q.c, v12 := q.d}
  | .col1 => {v with v1 := q.a, v5 := q.b, v9 := q.c, v13 := q.d}
  | .col2 => {v with v2 := q.a, v6 := q.b, v10 := q.c, v14 := q.d}
  | .col3 => {v with v3 := q.a, v7 := q.b, v11 := q.c, v15 := q.d}
  | .diag0 => {v with v0 := q.a, v5 := q.b, v10 := q.c, v15 := q.d}
  | .diag1 => {v with v1 := q.a, v6 := q.b, v11 := q.c, v12 := q.d}
  | .diag2 => {v with v2 := q.a, v7 := q.b, v8 := q.c, v13 := q.d}
  | .diag3 => {v with v3 := q.a, v4 := q.b, v9 := q.c, v14 := q.d}

def G (v : Work) (p : Place) (x y : Word) : Work := v.set (mix (v.get p) x y) p

/-- floor(2^32 * frac(sqrt(p))) for the first eight primes. `iv_exact` checks it. -/
def iv : Array Word := #[
  0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A, 0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19]

def sigma : Array (Array Nat) := #[
  #[ 0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15],
  #[14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3],
  #[11,  8, 12,  0,  5,  2, 15, 13, 10, 14,  3,  6,  7,  1,  9,  4],
  #[ 7,  9,  3,  1, 13, 12, 11, 14,  2,  6,  5, 10,  4,  0, 15,  8],
  #[ 9,  0,  5,  7,  2,  4, 10, 15, 14,  1, 11, 12,  6,  8,  3, 13],
  #[ 2, 12,  6, 10,  0, 11,  8,  3,  4, 13,  7,  5, 15, 14,  1,  9],
  #[12,  5,  1, 15, 14, 13,  4, 10,  0,  7,  6,  3,  9,  2,  8, 11],
  #[13, 11,  7, 14, 12,  1,  3,  9,  5,  0, 15,  4,  8,  6,  2, 10],
  #[ 6, 15, 14,  9, 11,  3,  0,  8, 12,  2, 13,  7,  1,  4, 10,  5],
  #[10,  2,  8,  4,  7,  6,  1,  5, 15, 11,  9, 14,  3, 12, 13,  0]]

/-- s i is the i-th message word of this round, m[SIGMA[r][i]]. -/
def round (v : Work) (s : Nat → Word) : Work :=
  let v := G v .col0 (s 0) (s 1)
  let v := G v .col1 (s 2) (s 3)
  let v := G v .col2 (s 4) (s 5)
  let v := G v .col3 (s 6) (s 7)
  let v := G v .diag0 (s 8) (s 9)
  let v := G v .diag1 (s 10) (s 11)
  let v := G v .diag2 (s 12) (s 13)
  G v .diag3 (s 14) (s 15)

def start (h : Array Word) (t : Nat) (last : Bool) : Work :=
  let h i := h.getD i 0
  let k i := iv.getD i 0
  ⟨h 0, h 1, h 2, h 3, h 4, h 5, h 6, h 7, k 0, k 1, k 2, k 3,
   k 4 ^^^ UInt32.ofNat t, k 5 ^^^ UInt32.ofNat (t / 2^32),
   if last then ~~~ k 6 else k 6, k 7⟩

def schedule (m : Array Word) (r i : Nat) : Word := m.getD ((sigma.getD r #[]).getD i 0) 0

def rounds (v : Work) (m : Array Word) : Nat → Work
  | 0 => v
  | r+1 => round (rounds v m r) (schedule m r)

/-- F: h has 8 words, m has 16, t is the byte count so far. -/
def compress (h m : Array Word) (t : Nat) (last : Bool) : Array Word :=
  let v := rounds (start h t last) m 10
  let h i := h.getD i 0
  #[h 0 ^^^ v.v0 ^^^ v.v8, h 1 ^^^ v.v1 ^^^ v.v9, h 2 ^^^ v.v2 ^^^ v.v10, h 3 ^^^ v.v3 ^^^ v.v11,
    h 4 ^^^ v.v4 ^^^ v.v12, h 5 ^^^ v.v5 ^^^ v.v13, h 6 ^^^ v.v6 ^^^ v.v14, h 7 ^^^ v.v7 ^^^ v.v15]

/-! ### Whole messages -/

/-- h[0] carries the parameters: the bytes of the output and of the key. -/
def parameters (output key : Nat) : Array Word :=
  iv.set! 0 (0x6A09E667 ^^^ 0x01010000 ^^^ UInt32.ofNat (2^8 * key + output))

/-- No key, 32 bytes of output. Cairo uses nothing else. -/
def initial : Array Word := parameters 32 0

/-- Section 3.3. `bytes` is the length, `words` the message in words, padded with
zeros. An empty message is one block of zeros. A key would be its first block. -/
def hashWords (words : Array Word) (bytes : Nat) (h : Array Word := initial) : Array Word :=
  let blocks := max 1 ((bytes + 63) / 64)
  (List.range blocks).foldl (init := h) fun h i =>
    let m := (Array.range 16).map fun j => words.getD (16*i + j) 0
    if i + 1 = blocks then compress h m bytes true else compress h m (64*(i+1)) false

def packBytes (b : Array UInt8) : Array Word :=
  (Array.range ((b.size + 3) / 4)).map fun i =>
    (List.range 4).foldl (fun w j => w ||| ((b.getD (4*i + j) 0).toUInt32 <<< UInt32.ofNat (8*j))) 0

def digest (b : Array UInt8) : Array Word := hashWords (packBytes b) b.size

/-- The words of a number below 2^252. -/
def encode (n : Nat) : List Word :=
  if n < 2^63 then [UInt32.ofNat (n / 2^32), UInt32.ofNat n]
  else (List.range 8).map fun i => UInt32.ofNat ((n + 2^255) / 2^(32*(7-i)))

/-- Starknet's Blake2s hash of numbers, before the reduction modulo the prime:
the digest as a little-endian integer. -/
def hashNumbers (l : List Nat) : Nat :=
  let words := (l.flatMap encode).toArray
  (hashWords words (4 * words.size)).foldr (fun w n => n * 2^32 + w.toNat) 0

/-! ### Rearrangements -/

def Place.half : Place → Bool
  | .col0 | .col1 | .col2 | .col3 => true
  | _ => false

private theorem apart (v : Work) (p q : Place) (ne : p ≠ q) (same : p.half = q.half) (a b : Quad) :
    (v.set a p).get q = v.get q ∧ (v.set a p).set b q = (v.set b q).set a p := by
  cases p <;> cases q <;> first | exact ⟨rfl, rfl⟩ | exact absurd rfl ne | exact absurd same (by decide)

/-- Two different mixes of the same half round touch no common word, so they
may run in either order. Across the halves this is false. -/
theorem mix_comm (v : Work) (p q : Place) (ne : p ≠ q) (same : p.half = q.half) (x y z w : Word) :
    G (G v p x y) q z w = G (G v q z w) p x y := by
  simp only [G, (apart v p q ne same _ ⟨0, 0, 0, 0⟩).1, (apart v q p ne.symm same.symm _ ⟨0, 0, 0, 0⟩).1]
  exact (apart v p q ne same _ _).2

/-- Any order of the mixes of one half round gives the same words. -/
theorem half_any_order (l k : List (Place × Word × Word)) (perm : l.Perm k)
    (distinct : l.Pairwise fun a b => a.1 ≠ b.1) (b : Bool) (half : ∀ a ∈ l, a.1.half = b) (v : Work) :
    l.foldl (fun v a => G v a.1 a.2.1 a.2.2) v = k.foldl (fun v a => G v a.1 a.2.1 a.2.2) v := by
  induction perm generalizing v with
  | nil => rfl
  | cons x _ ih =>
    exact ih (List.pairwise_cons.mp distinct).2 (fun a h => half a (List.mem_cons_of_mem _ h)) _
  | swap x y l =>
    simp only [List.foldl_cons]
    rw [mix_comm]
    · exact (List.pairwise_cons.mp distinct).1 x (List.mem_cons_self ..)
    · rw [half y (List.mem_cons_self ..), half x (List.mem_cons_of_mem _ (List.mem_cons_self ..))]
  | trans p _ ih₁ ih₂ =>
    rw [ih₁ distinct half, ih₂ (distinct.perm p (fun h => h.symm)) (fun a h => half a (p.mem_iff.mpr h))]

/-- Four words side by side, as in a vector register. -/
structure Row where
  (x0 x1 x2 x3 : Word)
deriving DecidableEq

def Row.map (f : Word → Word → Word) (a b : Row) : Row :=
  ⟨f a.x0 b.x0, f a.x1 b.x1, f a.x2 b.x2, f a.x3 b.x3⟩
def Row.turn (a : Row) (n : Word) : Row := ⟨right a.x0 n, right a.x1 n, right a.x2 n, right a.x3 n⟩
/-- Lane i of the result is lane i+k of the operand. -/
def Row.lanes (a : Row) : Nat → Row
  | 0 => a
  | k+1 => let b := a.lanes k; ⟨b.x1, b.x2, b.x3, b.x0⟩

structure Rows where
  (a b c d : Row)

def Rows.of (v : Work) : Rows :=
  ⟨⟨v.v0, v.v1, v.v2, v.v3⟩, ⟨v.v4, v.v5, v.v6, v.v7⟩, ⟨v.v8, v.v9, v.v10, v.v11⟩, ⟨v.v12, v.v13, v.v14, v.v15⟩⟩

/-- G on all four lanes at once. -/
def Rows.mix (r : Rows) (x y : Row) : Rows :=
  let a := (r.a.map (· + ·) r.b).map (· + ·) x
  let d := (r.d.map (· ^^^ ·) a).turn 16
  let c := r.c.map (· + ·) d
  let b := (r.b.map (· ^^^ ·) c).turn 12
  let a := (a.map (· + ·) b).map (· + ·) y
  let d := (d.map (· ^^^ ·) a).turn 8
  let c := c.map (· + ·) d
  let b := (b.map (· ^^^ ·) c).turn 7
  ⟨a, b, c, d⟩

/-- Columns, then the diagonals turned into columns, then turned back. -/
def Rows.round (r : Rows) (s : Nat → Word) : Rows :=
  let r := r.mix ⟨s 0, s 2, s 4, s 6⟩ ⟨s 1, s 3, s 5, s 7⟩
  let r : Rows := ⟨r.a, r.b.lanes 1, r.c.lanes 2, r.d.lanes 3⟩
  let r := r.mix ⟨s 8, s 10, s 12, s 14⟩ ⟨s 9, s 11, s 13, s 15⟩
  ⟨r.a, r.b.lanes 3, r.c.lanes 2, r.d.lanes 1⟩

/-- The row form of a round is the round of the RFC. -/
theorem rows_round (v : Work) (s : Nat → Word) : (Rows.of v).round s = Rows.of (round v s) := rfl

theorem rows_rounds (v : Work) (m : Array Word) (n : Nat) :
    (List.range n).foldl (fun r i => r.round (schedule m i)) (Rows.of v) = Rows.of (rounds v m n) := by
  induction n with
  | zero => rfl
  | succ n ih => rw [List.range_succ, List.foldl_append, ih]; exact rows_round ..

/-- Several states at once, word i of all of them together: one computation of
a lane never sees another lane. -/
def Lanes (n : Nat) := Fin n → Work
def Lanes.round {n : Nat} (l : Lanes n) (s : Fin n → Nat → Word) : Lanes n := fun i => Blake.round (l i) (s i)

theorem lanes_rounds {n : Nat} (l : Lanes n) (m : Fin n → Array Word) (k : Nat) (i : Fin n) :
    (List.range k).foldl (fun (l : Lanes n) r => l.round fun i => schedule (m i) r) l i = rounds (l i) (m i) k := by
  induction k with
  | zero => rfl
  | succ k ih => rw [List.range_succ, List.foldl_append]; simp only [List.foldl_cons, List.foldl_nil, Lanes.round, ih, rounds]

/-- The constants are what RFC 7693 says they are: iv is the fraction of a
square root, cut off, and each row of sigma is a permutation. -/
theorem iv_exact : ∀ x ∈ iv.toList.zip [2, 3, 5, 7, 11, 13, 17, 19],
    ∃ w ∈ [1, 2, 3, 4], (w * 2^32 + x.1.toNat)^2 ≤ x.2 * 2^64 ∧ x.2 * 2^64 < (w * 2^32 + x.1.toNat + 1)^2 := by
  decide +kernel

theorem sigma_permutes : ∀ row ∈ sigma.toList, ∀ i ∈ List.range 16, i ∈ row.toList := by decide +kernel

end Spec.Blake

#print axioms Spec.Blake.mix_comm
#print axioms Spec.Blake.half_any_order
#print axioms Spec.Blake.rows_rounds
#print axioms Spec.Blake.lanes_rounds
#print axioms Spec.Blake.iv_exact
#print axioms Spec.Blake.sigma_permutes
