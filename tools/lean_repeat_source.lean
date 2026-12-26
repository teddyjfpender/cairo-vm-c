import Std

/-!
A restricted C89 semantics for the whole-object copy in src/repeat.c.
tests/lean_axioms.py preprocesses the production translation unit and
passes its tokens to this module. No layout or padding bytes are inspected.
The caller owns an array of cap objects. Indices count objects, not bytes.
-/
namespace CFill

inductive Index where
  | zero | cursor | bound
  deriving DecidableEq

structure Program where
  loadDst : Bool
  start : Index
  limit : Index
  slot : Index
  deriving DecidableEq

def index : String → Option Index
  | "0" => some .zero
  | "i" => some .cursor
  | "n" => some .bound
  | _ => none

private def tokens (acc : List Char) : List Char → List String
  | [] => [String.mk acc.reverse]
  | ' ' :: cs => String.mk acc.reverse :: tokens [] cs
  | c :: cs => tokens (c :: acc) cs

private def words (s : String) := tokens [] s.toList

/-- Fail closed on other statements, declarations, operators and types.
    The cursor is not initialized until the first clause of the for. -/
def parse (tokens : List String) : Option Program := do
  let header := words "void cvm_repeat ( CvmValue * dst , const CvmValue * src , size_t n ) { CvmValue x ; size_t i ; x = *"
  guard (tokens.take header.length == header)
  let [base, ";", "for", "(", "i", "=", start, ";", "i", "<", limit, ";", "++", "i",
      ")", "{", "dst", "[", slot, "]", "=", "x", ";", "}", "}"] := tokens.drop header.length
    | none
  guard (base == "src" || base == "dst")
  guard (start != "i")
  return ⟨base == "dst", ← index start, ← index limit, ← index slot⟩

def program := parse (words (include_str "repeat.tokens"))

set_option maxRecDepth 8000 in
set_option maxHeartbeats 800000 in
theorem parsed : program = some ⟨false, .zero, .bound, .cursor⟩ := by decide +kernel

def Index.eval (n i : Nat) : Index → Nat
  | .zero => 0
  | .cursor => i
  | .bound => n

variable {Cell : Type}
abbrev Heap (Cell : Type) := Nat → Cell

/-- Each iteration checks the comparison, array access and unsigned
    increment. Running out of fuel with a live test is a failed execution. -/
def loop (p : Program) (cap dst n : Nat) (x : Cell) :
    Nat → Nat → Heap Cell → Option (Heap Cell)
  | fuel, i, h =>
    if i < p.limit.eval n i then
      match fuel with
      | 0 => none
      | k+1 =>
        let a := dst + p.slot.eval n i
        if a < cap ∧ i+1 < 2^64 then
          loop p cap dst n x k (i+1) (fun j => if j = a then x else h j)
        else none
    else some h

def exec (code : Option Program) (cap dst src n : Nat) (h : Heap Cell) :
    Option (Heap Cell) := do
  let p ← code
  let addr := if p.loadDst then dst else src
  guard (addr < cap ∧ dst ≤ cap ∧ n < 2^64)
  loop p cap dst n (h addr) n (p.start.eval n 0) h

def fill (h : Heap Cell) (x : Cell) (dst n : Nat) : Heap Cell :=
  fun j => if dst ≤ j ∧ j < dst+n then x else h j

private theorem invariant (cap dst n : Nat) (x : Cell) (space : dst+n ≤ cap)
    (small : cap < 2^64) (k i : Nat) (h : Heap Cell) (inv : i+k = n) :
    loop ⟨false, .zero, .bound, .cursor⟩ cap dst n x k i h =
      some (fill h x (dst+i) k) := by
  induction k generalizing i h with
  | zero =>
    have done : ¬i < n := by omega
    simp [loop, Index.eval, done]
    funext j
    simp [fill]
    omega
  | succ k ih =>
    have live : i < n := by omega
    rw [loop]
    simp only [Index.eval, if_pos live, if_pos (show dst+i < cap ∧ i+1 < 2^64 by omega)]
    rw [ih (i+1) _ (by omega)]
    congr 1
    funext j
    simp only [fill]
    split <;> split <;> first | rfl | omega | (split <;> first | rfl | omega)

/-- Arbitrary-length semantics of the parsed production function.
    This includes preservation of the entire complement of the span. -/
theorem source_fill (cap dst src n : Nat) (h : Heap Cell)
    (space : dst+n ≤ cap) (small : cap < 2^64) (valid : src < cap) :
    exec program cap dst src n h = some (fill h (h src) dst n) := by
  have guardOK : src < cap ∧ dst ≤ cap ∧ n < 2^64 := by omega
  unfold exec
  rw [parsed]
  simp [guardOK, guard,
    Index.eval, invariant cap dst n (h src) space small n 0 h (by omega)]

end CFill
