namespace CGuards

/-- One unsigned comparison discharges the frame bounds guard.
The uninitialized cell check in the caller remains necessary. -/
theorem frame (fp used : Nat) (reg : fp < 2^64) (size : used < 2^64) :
    (fp + (2^64-1)) % (2^64) < used ↔ 0 < fp ∧ fp ≤ used := by
  omega

/-- The bound and address obtained after a successful frame
check correspond to the mathematical predecessor. -/
theorem frame_index (fp used : Nat) (reg : fp < 2^64) (size : used < 2^64)
    (ok : (fp + (2^64-1)) % (2^64) < used) :
    fp ≠ 0 ∧ (fp + (2^64-1)) % (2^64) = fp-1 ∧ fp-1 < used := by
  have h := (frame fp used reg size).mp ok
  omega

/-- OP_HINT is 245, OP_WITNESS occupies 246 through 254, and
OP_FUSED is 255. After processing hints, only witness spans retain
their arithmetic length. The other hinted cases use the base kind. -/
def resolveTag (op kind : Nat) : Nat :=
  if 245 ≤ op then
    if 246 ≤ op ∧ op < 255 then 236 + (op - 246) else kind
  else op

/-- Neither a processed hint nor a calculation tag accidentally
enters the append loop. All remaining tags at or above OP_CALC are
length codes, including those produced from a witness span. -/
theorem resolved (op kind : Nat) (tag : op ≤ 255) (base : kind ≤ 8) :
    let d := resolveTag op kind
    d < 245 ∧ (236 ≤ d ↔ (236 ≤ op ∧ op < 245) ∨ (246 ≤ op ∧ op < 255)) ∧
    (11 ≤ d ∧ d ≤ 16 ↔ 11 ≤ op ∧ op ≤ 16) := by
  unfold resolveTag
  split
  · split <;> omega
  · omega

/-- The compiler packs a length of 3 through 11 into one byte.
A hinted entry remains a barrier to all preceding spans. Resolving
it recovers exactly the original instruction count in either case. -/
theorem calc_tag (n kind : Nat) (hinted : Bool) (lo : 3 ≤ n) (hi : n ≤ 11) :
    let op := (if hinted then 246 else 236) + n - 3
    236 ≤ op ∧ op < 255 ∧ (245 ≤ op ↔ hinted = true) ∧
    3 + (resolveTag op kind - 236) = n := by
  cases hinted <;> simp [resolveTag] <;> split <;> first | omega | split <;> omega

/-- The initial low-half test covers AP through eleven unit increments
and covers both FP and an indirect offset with zero increments. The
single unsigned capacity comparison rejects every underflow, and
a successful index is the exact mathematical sum. -/
theorem calc_index (base moved cap : Nat) (delta : Int)
    (low : base < 2^63) (steps : moved ≤ 11) (small : cap < 2^63)
    (neg : -32768 ≤ delta) (pos : delta < 32768) :
    let addr : Int := (base : Int) + moved + delta
    base + moved < 2^64 ∧
    (addr % (2^64) < (cap : Int) ↔ 0 ≤ addr ∧ addr < (cap : Int)) ∧
    (addr % (2^64) < (cap : Int) → addr % (2^64) = addr) := by
  dsimp
  omega

/-- After checking that the target is the next unused range slot,
testing both high words for zero is exactly the RC128 bound.
Advancing its extent consumes one slot and cannot wrap. -/
theorem calc_range (used cap lo mid hi top : Nat)
    (small : cap < 2^63) (a : lo < 2^64) (b : mid < 2^64) :
    hi = 0 ∧ top = 0 ∧ used < cap ↔
    lo + 2^64*mid + 2^128*hi + 2^192*top < 2^128 ∧
      used+1 ≤ cap ∧ used+1 < 2^64 := by
  omega

/-- The register projection of one candidate. The two booleans
eligible and hinted are static. The guard outcome records the dynamic
operand, equality and write checks on the current VM state. -/
structure Calc where
  immediate : Bool
  increment : Bool
  eligible : Bool
  hinted : Bool
  ok : Bool

def Calc.next (i : Calc) (pc : Nat) := pc + 1 + i.immediate.toNat
def Calc.advance (i : Calc) (ap : Nat) := ap + i.increment.toNat
def Calc.allowed (i : Calc) (first : Bool) := i.eligible && (first || !i.hinted)

/-- Scan by decoded instruction widths. Only the entry may have hints. -/
def span (first : Bool) : List Calc → Nat
  | [] => 0
  | i :: rest => if i.allowed first then (span false rest)+1 else 0

/-- Length returned by cvm_calculation_run. Neither static test is repeated. -/
def committed (pc halt : Nat) : Nat → List Calc → Nat
  | 0, _ | _, [] => 0
  | n+1, i :: rest =>
    if pc = halt ∨ i.ok = false then 0 else (committed (i.next pc) halt n rest)+1

/-- Trace reconstruction reads only instruction widths and AP increments. -/
def rebuild (pc ap : Nat) : Nat → List Calc → List (Nat × Nat)
  | 0, _ | _, [] => []
  | n+1, i :: rest => (pc,ap) :: rebuild (i.next pc) (i.advance ap) n rest

/-- A single-step loop that checks eligibility and hint barriers at
every fetch and records each successful step at its entry registers. -/
def checked (first : Bool) (pc ap halt : Nat) : Nat → List Calc → List (Nat × Nat)
  | 0, _ | _, [] => []
  | n+1, i :: rest =>
    if i.allowed first then
      if pc = halt ∨ i.ok = false then []
      else (pc,ap) :: checked false (if i.immediate then pc+2 else pc+1)
                                    (if i.increment then ap+1 else ap) halt n rest
    else []

/-- With fuel capped by both the budget and the tag capacity, the
prepared run returns the exact prefix seen by single stepping. This
covers all dynamic guard failures, cuts inside a span and stops on
immediate data. FP stays fixed throughout the span. -/
theorem calc_prefix (code : List Calc) (first : Bool) (pc ap halt fuel : Nat) :
    let n := min fuel (span first code)
    let done := committed pc halt n code
    done ≤ n ∧ rebuild pc ap done code = checked first pc ap halt fuel code ∧
      (checked first pc ap halt fuel code).length = done := by
  induction code generalizing first pc ap fuel with
  | nil => cases fuel <;> simp [span,committed,rebuild,checked]
  | cons i rest ih =>
    cases fuel with
    | zero => simp [committed,rebuild,checked]
    | succ fuel =>
      have nextPC : (if i.immediate then pc+2 else pc+1) = i.next pc := by
        cases e : i.immediate <;> simp [Calc.next,e]
      have nextAP : (if i.increment then ap+1 else ap) = i.advance ap := by
        cases e : i.increment <;> simp [Calc.advance,e]
      by_cases allowed : i.allowed first = true
      · have shorter := ih false (i.next pc) (i.advance ap) fuel
        by_cases stop : pc = halt ∨ i.ok = false
        · simp [span,allowed,Nat.succ_min_succ,committed,checked,rebuild,stop]
        · simp [span,allowed,Nat.succ_min_succ,committed,checked,rebuild,stop,nextPC,nextAP,
                 shorter.1,shorter.2.1,shorter.2.2]
      · simp [span,allowed,committed,checked,rebuild]

/-- A nonempty directly marked prefix leaves the deferred row count
unchanged. Both the last trace row and the next loop counter fit. -/
theorem calc_marks (prior skipped done budget total : Nat)
    (earlier : skipped ≤ prior) (running : prior < budget) (bounded : budget < 2^64)
    (progress : 0 < done) (cut : done ≤ min total (budget-prior)) :
    prior + (done-1) < budget ∧ prior + (done-1) + 1 = prior + done ∧
    prior + done < 2^64 ∧ skipped + done ≤ prior + done ∧
    prior + done - (skipped + done) = prior - skipped ∧ prior - skipped < budget := by
  omega

/-- The direct syscall and dictionary pointer path adds two words.
Its carry guard is equivalent to the generic felt result fitting in a
word, and the accepted offset agrees with that result. -/
theorem class_pointer (off k : Nat) (word : off < 2^64) (small : k < 2^64) :
    let target := (off + k) % (2^251 + 17 * 2^192 + 1)
    (k ≤ (2^64-1)-off ↔ target < 2^64) ∧
    (k ≤ (2^64-1)-off → (off+k) % 2^64 = target) := by
  dsimp
  rw [Nat.mod_eq_of_lt (show off+k < 2^251 + 17 * 2^192 + 1 by omega)]
  omega

/-- A halt earlier than the current PC cannot enter this span by
unsigned wrap. This also applies to the sentinel 2^64-1. -/
theorem distance (pc stop n : Nat) (target : stop < 2^64) (room : pc+n < 2^64) :
    (stop + 2^64 - pc) % 2^64 < n ↔ pc ≤ stop ∧ stop - pc < n := by
  omega

/-- The bounds are an exclusive prefix sum. Testing each new OP_HINT
byte (excluding the already processed entry) accepts the same prefix
as comparing the two ends of the bounds array. -/
theorem barriers (bounds : Nat → Nat)
    (mono : ∀ i j, i ≤ j → bounds i ≤ bounds j) (pc n : Nat) :
    bounds (pc+1) = bounds (pc+n+1) ↔
      ∀ i, 1 ≤ i → i ≤ n → bounds (pc+i) = bounds (pc+i+1) := by
  constructor
  · intro eq i first last
    have := mono (pc+1) (pc+i) (by omega)
    have := mono (pc+i) (pc+i+1) (by omega)
    have := mono (pc+i+1) (pc+n+1) (by omega)
    omega
  · intro clear
    induction n with
    | zero => rfl
    | succ n ih =>
      have h := ih (fun i lo hi => clear i lo (by omega))
      have e := clear (n+1) (by omega) (by omega)
      exact h.trans e

/-- The direct register lookup table uses one-bit keys from the decoder.
A sparse or absent slot still requires the dynamic capacity and tag tests. -/
theorem select (ap fp : Nat) (i : Fin 2) :
    [ap,fp][i.val]'(by simp) = (if i.val = 0 then ap else fp) := by
  rcases i with ⟨v,h⟩
  have : v = 0 ∨ v = 1 := by omega
  rcases this with rfl|rfl <;> rfl

def visit (cell : Bool × Nat) := (true, cell.2 + (!cell.1).toNat)

/-- The pointer slot is inside a nonempty stack slice, and a
nonbuiltin target beyond the stack is in the same reservation.
Indexing the marks from the stack origin gives the same byte as
indexing from the allocation origin. The target and stack marks are
disjoint. Repeated visits to this byte increase its count only once. -/
theorem indirect_marks (stack pointer target off total count : Nat) (seen : Bool)
    (prior : stack + pointer < target) (inside : target + off < total)
    (room : total < 2^64) (bound : count < total) :
    let byte := stack + (target - stack) + off
    let next := visit (seen,count)
    byte = target + off ∧ stack + pointer < byte ∧ byte < 2^64 ∧
      next.2 = (if seen then count else count+1) ∧ next.2 ≤ total ∧ visit next = next := by
  cases seen <;> simp [visit] <;> omega

/-- The planner only links adjacent indirect instructions when the
next displacement compensates for any AP increment. FP selection
contributes zero increments. Thus all three reads use one stack slot. -/
theorem range_pointer (base : Nat) (x y z : Int) (first second : Bool)
    (xy : x = y + (first.toNat : Int)) (yz : y = z + (second.toNat : Int)) :
    (base : Int) + x = (base : Int) + first.toNat + y ∧
    (base : Int) + x = (base : Int) + first.toNat + second.toNat + z := by
  omega

/-- Given the planner's consecutive signed displacements and a
successful first store address, all three stores are within the same
range segment, before the fuel cut and away from the stop PC. -/
theorem range_three (pc halt step n used cap off : Nat) (delta : Int)
    (target : halt < 2^64) (code : pc+3 < 2^64) (small : cap < 2^63)
    (first : (off : Int) + delta = used)
    (steps : 3 ≤ n - step) (room : 3 ≤ cap - used)
    (clear : 3 ≤ (halt + 2^64 - pc) % 2^64) :
    step+3 ≤ n ∧ used+3 ≤ cap ∧
    ∀ j : Nat, j < 3 → pc+j ≠ halt ∧ used+j < cap ∧
      ((off : Int) + (delta + j)) % (2^64) = (used : Int)+j := by
  have avoid := distance pc halt 3 target code
  refine ⟨by omega, by omega, ?_⟩
  intro j inside
  omega

/-- An append reads a negative displacement at the current AP or
fixed FP. Bias the displacement by 128 and add prior AP advances once
at preparation time. The short-frame guard is exact, and successful
addresses are strictly below this step's destination. -/
theorem push_index (ap fp prior back : Nat) (frame : Bool)
    (order : fp ≤ ap) (size : ap < 2^63) (spanBound : prior < 26)
    (lo : 1 ≤ back) (hi : back ≤ 128) :
    let base := if frame then fp else ap
    let live := if frame then fp else ap+prior
    let delta := 128 - back + (if frame then 0 else prior)
    delta < 256 ∧ base+delta < 2^64 ∧
    (128 ≤ base+delta ↔ back ≤ live) ∧
    (back ≤ fp → 128 ≤ base+delta) ∧
    (128 ≤ base+delta → base+delta-128 = live-back ∧ live-back < ap+prior) := by
  cases frame <;> simp <;> omega

/-- A single byte contains the three operand flags and the number of
literals through this instruction. The last word is the literal on an
immediate step. Advancing one past it reconstructs the next PC. -/
theorem push_width (pc start prior literals kind : Nat) (immediate : Bool)
    (cursor : pc = start+prior+literals) (count : literals ≤ prior)
    (spanBound : prior < 26) (flags : kind < 8) :
    let code := kind + 8*(pc-start-prior+immediate.toNat)
    code < 256 ∧ code % 8 = kind ∧
      start+prior+code/8 = pc+immediate.toNat ∧
      start+(prior+1)+code/8 = pc+1+immediate.toNat := by
  cases immediate <;> simp <;> omega

/-- Multiplication by 2^64 or 2^123 of an unsigned 128-bit input
fits below 2^251. For 2^128 the upper input word must fit 59 bits.
For the split shift, the carry and the truncated high product fit
together in the same word. None of these results needs reduction. -/
theorem witness_products (lo hi : Nat) (low : lo < 2^64) (high : hi < 2^64) :
    let x := lo + 2^64*hi
    let one := (lo * 2^59) % 2^64
    let two := lo / 32 + (hi * 2^59) % 2^64
    let three := hi / 32
    x*2^64 = 2^64*lo + 2^128*hi ∧ x*2^64 < 2^251 ∧
    two < 2^64 ∧ x*2^123 = 2^64*one + 2^128*two + 2^192*three ∧
    x*2^123 < 2^251 ∧
    (hi < 2^59 ↔ x*2^128 < 2^251) ∧
    x*2^128 = 2^128*lo + 2^192*hi := by
  dsimp
  omega

end CGuards

#print axioms CGuards.frame
#print axioms CGuards.frame_index
#print axioms CGuards.resolved
#print axioms CGuards.distance
#print axioms CGuards.barriers
#print axioms CGuards.select
#print axioms CGuards.calc_tag
#print axioms CGuards.calc_index
#print axioms CGuards.calc_range
#print axioms CGuards.calc_prefix
#print axioms CGuards.calc_marks
#print axioms CGuards.class_pointer
#print axioms CGuards.indirect_marks
#print axioms CGuards.range_pointer
#print axioms CGuards.range_three
#print axioms CGuards.push_index
#print axioms CGuards.push_width
#print axioms CGuards.witness_products
