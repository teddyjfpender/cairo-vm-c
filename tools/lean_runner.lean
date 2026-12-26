import CairoVM.Execution.Dispatch
import CairoVM.Trace.Types
import Std.Data.HashSet

/-!
Run fresh, hint-free entrypoints under the checked CairoZero runner. The finite
claim from C contains its terminal registers, all assigned cells and return base.
The history checker independently reconstructs relocated trace and memory
records and checks minimal padding for the supported proof layouts.
-/

open CairoVM Lean

namespace CRunner

abbrev State := MachineState Store
abbrev Cell := Address × Value

private def ordered (s : Store) : List Cell :=
  s.bindings.mergeSort fun a b =>
    a.1.segment < b.1.segment ||
      (a.1.segment == b.1.segment && a.1.offset ≤ b.1.offset)

structure Claim where
  regs : Registers
  cells : List Cell
  returnBase : Nat
  deriving DecidableEq

def project (t : Runner.Finished) : Claim :=
  ⟨t.state.regs, ordered t.state.memory, t.returnBase⟩

/-- Before ordinary CPU deduction, the dispatcher can supply a builtin value
from the prepared layout. There is no external hint proposal. -/
def owners (q : Runner.Plan) (_ : State) := Execution.Dispatch.staticBindings q ∅

def run (q : Runner.Plan) (fuel : Nat) :=
  q.execute (Execution.Dispatch.registeredStep (owners q)) .base fuel ∅ {}

def accepts (actual : Except Runner.Error Runner.Finished) (claim : Claim) : Bool :=
  match actual with
  | .error _ => false
  | .ok t => decide (claim = project t)

/-- Acceptance witnesses a legal execution from the plan's initialized state and
its secure end checks. This certifies the decoded report for this one run. -/
theorem accepted_execution {q fuel claim} (ok : accepts (run q fuel) claim = true) :
    ∃ initial n t, q.startState = .ok initial ∧ n ≤ fuel ∧
      Runner.Reaches (Execution.Dispatch.RegisteredTransition (owners q))
        .base q.endPC n initial t.state ∧
      Runner.EndValid q t.state ∅ {} t.returnBase ∧ claim = project t ∧
      (∀ a v, (a, v) ∈ claim.cells ↔ t.state.memory.read a = some v) ∧
      (∀ (l : Relocation.Layout) a v key x, (a, v) ∈ claim.cells →
        l.cell a = some key → l.value v = some x →
        l.mathMemory t.state.memory (CairoVM.Felt.toZMod key) = CairoVM.Felt.toZMod x) := by
  cases h : run q fuel with
  | error e => simp [h, accepts] at ok
  | ok t =>
    have eq : claim = project t := by simpa [h, accepts] using ok
    obtain ⟨initial, n, start, bound, path, finish⟩ :=
      q.execute_sound (Execution.Dispatch.registeredStep_sound (owners q)) h
    have cells : ∀ a v, (a, v) ∈ claim.cells ↔ t.state.memory.read a = some v := by
      intro a v
      simp [eq, project, ordered, Store.mem_bindings_iff]
    refine ⟨initial, n, t, start, bound, path, finish, eq, cells, ?_⟩
    intro l a v key x present alloc value
    exact l.read_agrees alloc ((cells a v).mp present) value

/-- A row is the state *after* an instruction. The first list must end
at the first stop. In a padding list every step starts at the stop. -/
inductive History (q : Runner.Plan) (padding : Bool) :
    State → List Registers → State → Prop where
  | done {s} (stop : s.regs.pc = q.endPC) : History q padding s [] s
  | next {s t u rows} (phase : (s.regs.pc = q.endPC ↔ padding = true))
      (edge : Execution.Dispatch.RegisteredTransition (owners q) .base s t)
      (rest : History q padding t rows u) : History q padding s (t.regs :: rows) u

def replay (q : Runner.Plan) (padding : Bool) : State → List Registers → Option State
  | s, [] => if s.regs.pc = q.endPC then some s else none
  | s, r :: rs =>
    if s.regs.pc = q.endPC ↔ padding = true then
      match Execution.Dispatch.registeredStep (owners q) .base s with
      | .error _ => none
      | .ok t => if t.regs = r then replay q padding t rs else none
    else none

theorem replay_history {q padding s rows t} (ok : replay q padding s rows = some t) :
    History q padding s rows t := by
  induction rows generalizing s with
  | nil =>
    rw [replay] at ok
    split at ok
    next stop => cases ok; exact .done stop
    · contradiction
  | cons r rs ih =>
    rw [replay] at ok
    split at ok
    next phase =>
      split at ok
      · contradiction
      next u step =>
        split at ok
        next eq =>
          subst r
          exact .next phase (Execution.Dispatch.registeredStep_sound (owners q) step) (ih ok)
        · contradiction
    · contradiction

theorem History.first_stop {q s rows t} (h : History q false s rows t) :
    Runner.Reaches (Execution.Dispatch.RegisteredTransition (owners q))
      .base q.endPC rows.length s t := by
  induction h with
  | done stop => exact .done stop
  | next phase edge _ ih => exact .next (by simpa using phase) edge ih

def acceptsHistory (q : Runner.Plan) (start : Registers) (rows pad : List Registers)
    (claim : Claim) : Bool :=
  match q.startState with
  | .error _ => false
  | .ok s =>
    match replay q false s rows with
    | none => false
    | some t =>
      match replay q true t pad with
      | none => false
      | some u => decide (s.regs = start ∧
          Runner.validateEnd q t ∅ {} = some claim.returnBase ∧
          claim = project ⟨t, claim.returnBase⟩ ∧ claim = project ⟨u, claim.returnBase⟩)

/-- The prefix has the stated length and the exact registers supplied by
the caller. No step, including a padding step, is accepted on trust.
The claim covers every cell at the first stop and again after padding. -/
theorem accepted_history {q start rows pad claim}
    (ok : acceptsHistory q start rows pad claim = true) :
    ∃ s t u, q.startState = .ok s ∧ s.regs = start ∧ History q false s rows t ∧
      Runner.Reaches (Execution.Dispatch.RegisteredTransition (owners q))
        .base q.endPC rows.length s t ∧
      Runner.EndValid q t ∅ {} claim.returnBase ∧ History q true t pad u ∧
      claim = project ⟨t, claim.returnBase⟩ ∧ claim = project ⟨u, claim.returnBase⟩ := by
  unfold acceptsHistory at ok
  split at ok
  · contradiction
  next s init =>
    split at ok
    · contradiction
    next t prefixRun =>
      split at ok
      · contradiction
      next u suffixRun =>
        have front := replay_history prefixRun
        obtain ⟨regs, valid, first, last⟩ := of_decide_eq_true ok
        exact ⟨s, t, u, init, regs, front, front.first_stop,
          (Runner.validateEnd_iff ..).mp valid, replay_history suffixRun, first, last⟩

/-- For the plain and output-only small layouts, count the CPU resources
needed up to and including the first execution of the end loop. -/
structure Usage where
  small : Bool
  used : Nat
  holes : Nat
  low : Nat
  high : Nat
  stack : Nat
  output : Nat

def Usage.fits (u : Usage) (n : Nat) : Bool :=
  let reserved := if u.small then 4 * (n / 8) + 2 * (n / 512) else 0
  decide (u.used < n ∧ u.high - u.low ≤ 13 * n ∧ u.holes + reserved ≤ 2 * n ∧
    (u.small = true → 512 ≤ n))

def Usage.canonical (u : Usage) (n : Nat) : Bool :=
  let k := n.log2
  decide (n = 2^k) && u.fits n && (List.range k).all fun i => !u.fits (2^i)

/-- The accepted length dominates the first stop strictly and is no
longer than any admissible power of two, without assuming monotonicity
of the builtin reservations. -/
theorem Usage.canonical_sound {u : Usage} {n : Nat} (ok : u.canonical n = true) :
    (∃ k : Nat, n = 2^k) ∧ u.used < n ∧ u.fits n = true ∧
      ∀ j : Nat, u.fits (2^j) = true → n ≤ 2^j := by
  simp only [canonical, Bool.and_eq_true, decide_eq_true_eq, List.all_eq_true,
    List.mem_range] at ok
  obtain ⟨⟨eq, fits⟩, minimal⟩ := ok
  have valid := fits
  simp only [Usage.fits, decide_eq_true_eq] at valid
  refine ⟨⟨n.log2, eq⟩, valid.1, fits, ?_⟩
  intro j enough
  by_cases earlier : j < n.log2
  · have absent := minimal j earlier
    simp [enough] at absent
  · exact eq.le.trans (Nat.pow_le_pow_right (by decide : 0 < 2) (Nat.le_of_not_gt earlier))

def Usage.sizes (u : Usage) (program n : Nat) : List Nat :=
  [program, u.stack] ++
    if u.small then [u.output, 3 * (n / 8), n / 8, 2 * (n / 512)] else []

open Execution.Base in
private def usage (q : Runner.Plan) (mem : Store) (first : Registers)
    (rows : List Registers) : Option Usage := do
  let small := q.config.layout == .small
  guard (small || q.config.layout == .plain)
  guard (q.program.declared.isEmpty || (small && q.program.declared == [.output]))
  let code := q.program.words
  let endPc := q.endPC.offset
  let some jump := code[endPc]? | none
  let some imm := code[endPc+1]? | none
  guard (jump.val == 0x010780017fff7fff && imm.val == 0)
  let stack := Runner.extent mem 1
  let output := Runner.extent mem 2
  guard (output == 0 || !q.program.declared.isEmpty)
  for i in [3:q.segments.permanent] do
    guard (Runner.extent mem i == 0)
  let mut data : Std.HashSet Nat := ∅
  let mut out : Std.HashSet Nat := ∅
  let mut lo := 65535
  let mut hi := 0
  -- Include the register row at the first stop. All later rows execute
  -- the same immutable self-jump and have the same operands.
  for r in first :: rows do
    guard (r.pc.segment == 0 && r.pc.offset < code.size)
    let insn ← (fetch mem r).toOption
    let dst ← (dstAddress r insn).toOption
    let a ← (op0Address r insn).toOption
    let b ← (op1Address r insn a (mem.read a)).toOption
    for off in [insn.offDstBits.val, insn.offOp0Bits.val, insn.offOp1Bits.val] do
      lo := min lo off
      hi := max hi off
    for addr in [dst, a, b] do
      guard (mem.read addr).isSome
      if addr.segment == 1 then data := data.insert addr.offset
      else if addr.segment == 2 then out := out.insert addr.offset
      else guard (addr.segment == 0)
  let gaps := (if data.isEmpty then 0 else stack - data.size) +
              (if out.isEmpty then 0 else output - out.size)
  return ⟨small, rows.length, gaps, lo, hi, stack, output⟩

/-- The proof runner publishes all program cells, the initialized stack,
the return cells and the output segment, in that order, on page zero. -/
private def publicInput (q : Runner.Plan) (mem : Store) (u : Usage)
    (first last : Registers) (base n : Nat) : Option Json := do
  let l ← (Relocation.Layout.fromSizes (u.sizes q.program.words.size n)).toOption
  let start ← l.registers first
  let stop ← l.registers last
  let span := fun (a b : Nat) =>
    Json.mkObj [("begin_addr", toJson a), ("stop_ptr", toJson b)]
  let mut segments := [("program", span start.pc.val stop.pc.val),
                       ("execution", span start.ap.val stop.ap.val)]
  if u.small then
    for (name, i) in ["output", "pedersen", "range_check", "ecdsa"].zipIdx do
      let (addr, _) ← l.segment? (2+i)
      let used := if i == 0 then u.output else 0
      segments := (name, span addr (addr + used)) :: segments
  guard (base ≤ last.ap && last.ap ≤ u.stack)
  let addresses (s : Int) (lo len : Nat) : List Address :=
    (List.range len).map fun i => ⟨s, lo+i⟩
  let keys := addresses 0 0 q.program.words.size ++
    addresses 1 0 (2 + q.program.declared.length) ++
    addresses 1 base (last.ap - base) ++ addresses 2 0 u.output
  let page ← keys.mapM fun a => do
    let key ← l.cell a
    let value ← match mem.read a with
      | none => pure Json.null
      | some v => do
        let word ← l.value v
        pure (Json.str ("0x" ++ (String.mk (Nat.toDigits 16 word.val)).toLower))
    return Json.mkObj [("address", toJson key.val), ("page", toJson 0), ("value", value)]
  return Json.mkObj [("layout", .str (if u.small then "small" else "plain")),
    ("rc_min", toJson u.low), ("rc_max", toJson u.high), ("n_steps", toJson n),
    ("memory_segments", Json.mkObj segments), ("dynamic_params", .null),
    ("public_memory", .arr page.toArray)]

private def checkUsage (q : Runner.Plan) (j : Json) (f : Trace.Fixture)
    (rows : List Registers) (cells : List Cell) (base n : Nat) : Except String Bool := do
  let mem ← (Store.empty.writeMany cells).mapError reprStr
  let some u := usage q mem f.initial rows | return false
  let sizes ← j.getObjValAs? (List Nat) "sizes"
  let holes ← j.getObjValAs? Nat "holes"
  let low ← j.getObjValAs? Nat "rc_min"
  let high ← j.getObjValAs? Nat "rc_max"
  unless u.canonical n && sizes == u.sizes q.program.words.size n &&
      holes == u.holes && low == u.low && high == u.high do return false
  let some air := publicInput q mem u f.initial f.final base n | return false
  return air == (← j.getObjVal? "air")

structure Files where
  trace : ByteArray
  memory : ByteArray
  air : Option Json

private structure Records where
  trace : List (List Nat)
  memory : List (Nat × Nat)

private def Records.json (r : Records) : Json :=
  .arr #[toJson r.trace, toJson (r.memory.map fun p => (p.1, toString p.2))]

/-- Little-endian bytes, independent of the Python and C encoders. -/
private def emitLE (buf : ByteArray) (width x : Nat) : ByteArray := Id.run do
  let mut b := buf
  for i in [0:width] do
    b := b.push (UInt8.ofNat (x >>> (8*i)))
  return b

private def Records.matchesFiles (r : Records) (files : Files) : Bool :=
  let trace := r.trace.foldl (fun b row => row.foldl (fun a x => emitLE a 8 x) b) ByteArray.empty
  let memory := r.memory.foldl (fun b p => emitLE (emitLE b 8 p.1) 32 p.2) ByteArray.empty
  trace == files.trace && memory == files.memory

/-- Relocate independently from the accepted segmented memory.
The terminal state is omitted from the binary trace. -/
private def records (layout : Relocation.Layout) (rs : List Registers)
    (cells : List Cell) : Option Records := do
  let trace ← rs.mapM fun r => do
    let a ← layout.registers r
    pure [a.ap.val, a.fp.val, a.pc.val]
  let memory ← cells.mapM fun c => do
    let a ← layout.cell c.1
    let v ← layout.value c.2
    pure (a.val, v.val)
  return ⟨trace, memory⟩

private def checkRecords (q : Runner.Plan) (j : Json) (f : Trace.Fixture)
    (cells : List Cell) (proofMode : Bool) (files : Option Files) : Except String Bool := do
  let sizes ← if proofMode then j.getObjValAs? (List Nat) "sizes" else do
    let mem ← (Store.empty.writeMany cells).mapError reprStr
    pure ((List.range q.segments.permanent).map (Runner.extent mem))
  let some layout := (Relocation.Layout.fromSizes sizes).toOption | return false
  let rows := (f.initial :: f.successors.toList).dropLast
  let some want := records layout rows cells | return false
  if let some disk := files then
    unless want.matchesFiles disk && proofMode == disk.air.isSome do return false
    if let some air := disk.air then
      unless air == (← j.getObjVal? "air") do return false
  return want.json == (← j.getObjVal? "records")

private def checkHistory (q : Runner.Plan) (j : Json) (proofMode : Bool)
    (fuel : Nat) (files : Option Files) : Except String Json := do
  let f ← Trace.decode (← j.getObjVal? "history")
  let n ← j.getObjValAs? Nat "padding"
  let base ← j.getObjValAs? Nat "base"
  let rows := f.successors.toList
  unless f.outcome == .executed && f.layout.val == "plain" && f.builtins.isEmpty &&
      f.profile == .base && f.publicInput.isEmpty && f.publicOutput.isEmpty &&
      f.programBase == ⟨0, 0⟩ && f.program == q.program.words &&
      rows.length == fuel && n ≤ fuel && proofMode == (n > 0) do
    return .bool false
  let cells := f.memory.toList.map fun b => (b.address, b.value)
  unless q.config.modBuiltin && !q.config.allowMissing do return .bool false
  let front := rows.take (fuel - n)
  if proofMode then
    unless ← checkUsage q j f front cells base fuel do return .bool false
  else if (j.getObjVal? "air").isOk then return .bool false
  unless ← checkRecords q j f cells proofMode files do return .bool false
  return .bool (acceptsHistory q f.initial front (rows.drop (fuel - n))
    ⟨f.final, cells, base⟩)

private def address (a : Address) := toJson (a.segment, a.offset)

private def raw : Value → Json
  | .felt x => .str (toString x.val)
  | .relocatable p => address p

private def plan (q : Runner.Plan) (initial : State) : Json :=
  let r := initial.regs
  let names := q.instances.map (fun i => i.name.text)
  let declared := q.program.declared.map fun n => (q.baseFor n).getD 0
  let cells := (ordered initial.memory).map fun (a, x) => Json.arr #[address a, raw x]
  .arr #[address q.endPC, toJson q.segments.permanent, toJson (q.zeroSegment.getD 0),
    toJson names, toJson declared, address r.pc, toJson r.ap, toJson r.fp, toJson cells]

private def relocated (s : State) (sizes : List Nat) : Option Json := do
  let l ← (Relocation.Layout.fromSizes sizes).toOption
  let ranges ← (List.range sizes.length).mapM fun i => l.segment? i
  let regs ← l.registers s.regs
  let cells ← (ordered s.memory).mapM fun (a, x) => do
    let k ← l.cell a
    let v ← l.value x
    return (k.val, toString v.val)
  let probes := sizes.zipIdx.map fun (size, i) =>
    let a : Address := ⟨i, size⟩
    ((l.pointer a).map Fin.val, (l.cell a).map Fin.val)
  return .arr #[toJson ranges, toJson [regs.pc.val, regs.ap.val, regs.fp.val],
    toJson cells, toJson probes]

private def checks (q : Runner.Plan) (s : State) : Except String Json := do
  let r := s.regs
  let extended ← (s.memory.write ⟨0, q.program.words.size⟩ (.felt 0)).mapError reprStr
  let tests : List State := [
    {s with regs := {r with pc := {r.pc with offset := r.pc.offset + 1}}},
    {s with regs := {r with fp := r.fp + 1}},
    {s with regs := {r with ap := r.ap + 1}},
    {s with memory := extended}]
  let outcomes := tests.map fun t => Runner.validateEnd q t ∅ {}
  let sizes := (List.range q.segments.permanent).map (Runner.extent s.memory)
  let padded := sizes.map (· + 1)
  let overflow := sizes.set 0 (2^64-1)
  return .arr #[toJson outcomes, toJson (relocated s sizes), toJson (relocated s padded),
    toJson (relocated s overflow)]

private def check (j : Json) (files : Option Files) : Except String Json := do
  let some layout := Runner.Layout.parse (← j.getObjValAs? String "layout") | return .null
  let names ← j.getObjValAs? (List String) "names"
  let some declared := names.mapM Builtin.Registry.Name.parse | return .null
  let proof ← j.getObjValAs? Bool "proof"
  let mode := if proof then Runner.Mode.canonicalProof else .execution
  let cfg : Runner.Config := ⟨layout, mode, ← j.getObjValAs? Bool "modular",
    ← j.getObjValAs? Bool "allow"⟩
  let entry ← j.getObjValAs? Nat "entry"
  let finish ← j.getObjValAs? Nat "finish"
  let fuel ← j.getObjValAs? Nat "fuel"
  let words ← (← j.getObjValAs? (Array String) "words").mapM fun w => do
    let some x := w.toNat? | throw "expected a decimal program word"
    let some v := CairoVM.Felt.ofCanonical? x | throw "noncanonical word"
    pure v
  let program : Runner.Program := ⟨words, declared, some entry, some entry, some finish⟩
  let some q := Runner.prepare cfg program | return .null
  if (j.getObjVal? "history").isOk then return ← checkHistory q j proof fuel files
  if files.isSome then return .bool false
  let initial ← q.startState.mapError reprStr
  let summary := plan q initial
  let actual := run q fuel
  match actual with
  | .error _ => return .arr #[summary, .null]
  | .ok t =>
    let f ← Trace.decode (← j.getObjVal? "claim")
    -- The claim is a terminal snapshot. Layout and builtin declarations
    -- belong to q. Reject a second history or conflicting metadata here.
    let snapshot := f.outcome == .executed && f.successors.isEmpty &&
      f.layout.val == "plain" && f.builtins.isEmpty && f.profile == .base &&
      f.publicInput.isEmpty && f.publicOutput.isEmpty &&
      f.programBase == ⟨0, 0⟩ && f.program == words
    let cells := f.memory.toList.map fun b => (b.address, b.value)
    let claim : Claim := ⟨f.initial, cells, ← j.getObjValAs? Nat "base"⟩
    return .arr #[summary, .arr #[.bool (snapshot && accepts actual claim), ← checks q t.state]]

end CRunner

/-- Paths are supplied explicitly on the command line. A witness never
selects a file. In file mode exactly one file group is needed per claim. -/
private def readFiles (args : List String) : IO (CRunner.Files × List String) := do
  match args with
  | "--plain" :: trace :: memory :: rest =>
    return (⟨← IO.FS.readBinFile trace, ← IO.FS.readBinFile memory, none⟩, rest)
  | "--proof" :: trace :: memory :: air :: rest =>
    let params ← IO.ofExcept (Json.parse (← IO.FS.readFile air))
    return (⟨← IO.FS.readBinFile trace, ← IO.FS.readBinFile memory, some params⟩, rest)
  | _ => throw (IO.userError "expected --plain trace memory or --proof trace memory public.json")

def main (args : List String) : IO Unit := do
  let path :: paths := args | throw (IO.userError "expected a JSONL runner batch")
  let lines ← IO.FS.lines path
  if lines.isEmpty then throw (IO.userError "empty runner batch")
  let mut rest := paths
  for line in lines do
    let mut files := none
    if !paths.isEmpty then
      let (group, more) ← readFiles rest
      files := some group
      rest := more
    let input ← IO.ofExcept (Json.parse line)
    IO.println (← IO.ofExcept (CRunner.check input files)).compress
  unless rest.isEmpty do throw (IO.userError "extra export files")
