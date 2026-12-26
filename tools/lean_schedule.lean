import lean_chunks_v4
import lean_indirect
import lean_equations

/-!
One scheduler for mixed append runs, direct equations, indirect runs,
control transfers and a scalar escape. A choice may depend on the live
state, code table, cached metadata and remaining fuel. It cannot name a
successor or supply the result of a CPU step. The checked specializations
compute those themselves. A declined operation resumes at the same state.
-/
namespace CSchedule
open CairoVM CairoVM.Execution.Base CChunks
open CControl (nextPC relative)

inductive Control where
  | ret
  | call (target : Nat)
  | jump (target : Nat)
  | advance (amount : Nat)

def Control.insn : Control → DecodedInstruction
  | .ret => CControl.ret
  | .call _ => CControl.callRel
  | .jump _ => CControl.jumpRel
  | .advance _ => CControl.advance

def transfer (q : CPlan.Table) (op : Control) (s : State) : Option State :=
  let r := s.regs
  let m := s.memory
  if RegistersValid r ∧ CPlan.image s op.insn = true then
    match op with
    | .ret =>
      if 2 ≤ r.fp ∧ r.fp ≤ q.used s then
        match m.read ⟨1,r.fp-2⟩, m.read ⟨1,r.fp-1⟩ with
        | some (.relocatable saved), some (.relocatable back) =>
          some ⟨⟨back,r.ap,saved.offset⟩,m⟩
        | _, _ => none
      else none
    | .call cached =>
      match m.read (nextPC r 1) with
      | some (.felt delta) =>
        if q.used s ≤ r.ap ∧ r.ap + 2 ≤ q.cap ∧ r.pc.offset + 2 < 2^64 ∧
            (relative r delta).offset = cached ∧ cached < 2^64 ∧
            m.read r.apAddr = none ∧ m.read (CControl.frame r) = none then
          match m.writeMany [(CControl.frame r, .relocatable (nextPC r 2)),
                          (r.apAddr, .relocatable r.fpAddr)] with
          | .ok n => some ⟨CControl.afterCall r delta,n⟩
          | _ => none
        else none
      | _ => none
    | .jump cached =>
      match m.read ⟨1,r.fp-1⟩, m.read (nextPC r 1) with
      | some _, some (.felt delta) =>
        if 1 ≤ r.fp ∧ r.fp ≤ q.used s ∧ (relative r delta).offset = cached ∧ cached < 2^64
        then some ⟨⟨relative r delta,r.ap,r.fp⟩,m⟩ else none
      | _, _ => none
    | .advance amount =>
      match m.read ⟨1,r.fp-1⟩, m.read (nextPC r 1) with
      | some _, some (.felt delta) =>
        if 1 ≤ r.fp ∧ r.fp ≤ q.used s ∧ delta.val = amount ∧
            r.pc.offset + 2 < 2^64 ∧ r.ap + amount < 2^64
        then some ⟨⟨nextPC r 2,r.ap+amount,r.fp⟩,m⟩ else none
      | _, _ => none
  else none

theorem transfer_ok {q : CPlan.Table} {op : Control} {s t : State}
    (done : transfer q op s = some t) : CControl.Runs s t := by
  unfold transfer at done
  dsimp only at done
  split at done
  next hdr =>
    have image := CPlan.encoded hdr.2
    cases op with
    | ret =>
      simp only at done
      split at done
      next limits =>
        split at done
        next saved back old pc =>
          cases done
          exact CControl.ret_step hdr.1 image limits.1 old pc
        next => contradiction
      next => contradiction
    | call cached =>
      simp only at done
      split at done
      next delta read =>
        split at done
        next guards =>
          obtain ⟨_,space,pc,eq,small,fresh,unused⟩ := guards
          have fits : (relative s.regs delta).offset < 2^64 := by rw [eq]; exact small
          have cap := q.small
          obtain ⟨n,edge,_,writes⟩ :=
            CControl.call_writes hdr.1 image read pc fits (by omega) fresh unused
          rw [writes] at done
          cases done
          exact edge
        next => contradiction
      next => contradiction
    | jump cached =>
      simp only at done
      split at done
      next dummy delta top read =>
        split at done
        next guards =>
          cases done
          obtain ⟨fp,_,eq,small⟩ := guards
          exact CControl.jump_step hdr.1 image fp top read (by rw [eq]; exact small)
        next => contradiction
      next => contradiction
    | advance amount =>
      simp only at done
      split at done
      next dummy delta top read =>
        split at done
        next guards =>
          obtain ⟨fp,_,eq,pc,fit⟩ := guards
          subst amount
          cases done
          exact CControl.advance_step hdr.1 image fp top read pc fit
        next => contradiction
      next => contradiction
  next => contradiction

/-- The actual PC span of the original-stack scan, including partial
runs cut by budget, data, capacity or a pending hint. -/
theorem scan_span {c : CIndirect.Cache} {m : Store} {bounds : Nat → Nat} {start n : Nat}
    {r : Registers} {ds : List CIndirect.Entry} {row : Registers}
    (mem : row ∈ (CIndirect.scan c m bounds start n r ds).1) :
    row.pc.segment = r.pc.segment ∧
      r.pc.offset ≤ row.pc.offset ∧ row.pc.offset < r.pc.offset + ds.length := by
  induction n generalizing ds r with
  | zero => simp [CIndirect.scan] at mem
  | succ n ih =>
    cases ds with
    | nil => simp [CIndirect.scan] at mem
    | cons d ds =>
      simp only [CIndirect.scan] at mem
      split at mem
      · contradiction
      split at mem
      · contradiction
      next x src =>
        simp only [List.mem_cons] at mem
        simp only [List.length_cons]
        rcases mem with eq | tail
        · subst row
          exact ⟨rfl,le_rfl,by omega⟩
        · obtain ⟨seg,lo,hi⟩ := ih tail
          simp only [CIndirect.successor,nextPC] at lo hi
          exact ⟨seg,by omega,by omega⟩

private theorem relabel {a b : Barrier} {s t : State} {rows : List Registers}
    {stop : Address} {tick : Tick} (ok : Segment tick stop a s rows t)
    (clear : ∀ u, u.regs ∈ rows → a u = false → b u = false) :
    Segment tick stop b s rows t := by
  induction ok with
  | done => exact .done
  | next live ready edge _ ih =>
    exact .next live (clear _ (.head _) ready) edge
      (ih (fun u mem => clear u (.tail _ mem)))

/-- Relate the cumulative-bound comparison inside the indirect loop to
the per-PC scheduler guard. The entry hint itself is handled by the
scalar callback, so no accepted batch discards an entry hint. -/
theorem clear_row {q : CPlan.Table} {s t : State} {span : Nat}
    (mono : Monotone q.bounds) (first : CPlan.blocked q s = false)
    (fits : s.regs.pc.offset + span ≤ q.count)
    (row : t.regs.pc.segment = s.regs.pc.segment ∧
      s.regs.pc.offset ≤ t.regs.pc.offset ∧ t.regs.pc.offset < s.regs.pc.offset + span)
    (clear : CIndirect.intervening q.bounds s.regs.pc.offset t = false) :
    CPlan.blocked q t = false := by
  simp [CPlan.blocked] at first ⊢
  obtain ⟨seg,_,entry⟩ := first
  refine ⟨row.1.trans seg,row.2.2.trans_le fits,?_⟩
  rcases row.2.1.eq_or_lt with eq | lt
  · rw [← eq]; exact entry
  · by_contra pending
    have bad := CIndirect.before_hint (s:=t) mono lt (Nat.le_refl _) pending
    rw [bad] at clear
    contradiction

structure Indirect (q : CPlan.Table) (bs : CAssignments.Bindings) (s : State) where
  cache : CIndirect.Cache
  ds : List CIndirect.Entry
  used : Nat
  plan : CIndirect.Planned ds
  owners : CIndirect.Owners cache bs
  fits : used ≤ cache.cap
  entry : CIndirect.Cursor cache s used ds
  program : s.regs.pc.segment = 0
  image : CIndirect.Predecoded s.memory s.regs ds
  endPC : s.regs.pc.offset + ds.length ≤ q.count
  monotone : Monotone q.bounds

def indirect {q : CPlan.Table} {bs : CAssignments.Bindings} {s : State}
    (stop : Address) (fuel : Nat) (row : Indirect q bs s) : Batch :=
  match CIndirect.run row.cache stop q.bounds fuel row.ds row.used s with
  | .ok out => ⟨out.rows,out.last⟩
  | .error _ => ⟨[],s⟩

theorem indirect_ok {q : CPlan.Table} {bs : CAssignments.Bindings} {s : State}
    (p : ExecutionProfile) (stop : Address) (fuel : Nat)
    (row : Indirect q bs s) (first : CPlan.blocked q s = false) :
    (indirect stop fuel row).rows.length ≤ fuel ∧
    Segment (Execution.Dispatch.registeredStep bs p) stop (CPlan.blocked q)
      s (indirect stop fuel row).rows (indirect stop fuel row).last := by
  obtain ⟨out,published,sound⟩ := CIndirect.run_sound p stop q.bounds fuel row.plan
    row.owners row.fits row.entry row.program row.image
  simp only [indirect,published]
  refine ⟨sound.budget,relabel sound.cpu ?_⟩
  intro t mem clear
  unfold CIndirect.run CIndirect.publish at published
  simp only [bind,Except.bind,pure,Except.pure] at published
  split at published
  · contradiction
  next =>
    cases published
    exact clear_row row.monotone first row.endPC (scan_span mem) clear

/-- These are image, state and layout facts only. The dynamic helper
checks all three addresses, tags, aliases and assignment permissions. -/
structure Equation (q : CPlan.Table) (s : State) where
  i : DecodedInstruction
  locked : Bool
  limit : q.count < 2^64
  fits : q.used s ≤ q.cap
  valid : RegistersValid s.regs
  fresh : CEquations.fresh s.memory (q.used s)
  fetched : fetch s.memory s.regs = .ok i
  classified : i.classify.isSome = true
  stone : i.opcodeExtension = .stone
  op : i.opcode = .assertEq
  pc : i.pcUpdate = .regular
  inc : i.apUpdate = .regular ∨ i.apUpdate = .add1

def equation {q : CPlan.Table} {s : State} (row : Equation q s) : Option State :=
  (CEquations.run q.cap q.count (q.used s) row.locked s row.i).map Prod.fst

theorem equation_ok {q : CPlan.Table} {s t : State} (bs : CAssignments.Bindings)
    (p : ExecutionProfile) (row : Equation q s) (ok : equation row = some t) :
    Execution.Dispatch.registeredStep bs p s = .ok t := by
  obtain ⟨⟨u,after⟩,hit,rfl⟩ := Option.map_eq_some_iff.mp ok
  exact (CEquations.run_sound q.small row.limit row.fits row.valid row.fresh row.fetched
    row.classified row.stone row.op row.pc row.inc hit).1 bs p

inductive Choice (q : CPlan.Table) (bs : CAssignments.Bindings) (s : State) where
  | planned
  | transfer (op : Control)
  | equation (row : Equation q s)
  | indirect (row : Indirect q bs s)
  | assignment
  | scalar

abbrev Pick (q : CPlan.Table) (bs : CAssignments.Bindings) :=
  Nat → (s : State) → Choice q bs s

def one (s : State) : Option State → Batch
  | none => ⟨[],s⟩
  | some t => ⟨[s.regs],t⟩

private theorem one_ok {s : State} {stop : Address} {barrier : Barrier}
    {tick : Tick} {out : Option State} {n : Nat}
    (live : s.regs.pc ≠ stop) (clear : barrier s = false)
    (hit : ∀ t, out = some t → tick s = .ok t) :
    (one s out).rows.length ≤ n+1 ∧ Segment tick stop barrier s (one s out).rows (one s out).last := by
  cases out with
  | none => exact ⟨Nat.zero_le _, .done⟩
  | some t => exact ⟨Nat.succ_le_succ (Nat.zero_le _), .next live clear (hit _ rfl) .done⟩

def dispatch {q : CPlan.Table} {bs : CAssignments.Bindings} (pick : Pick q bs)
    (p : ExecutionProfile) (stop : Address) : Nat → State → Batch
  | 0, s => ⟨[],s⟩
  | n+1, s =>
    if s.regs.pc = stop ∨ CPlan.blocked q s = true then ⟨[],s⟩ else
    match pick (n+1) s with
    | .planned => CPlan.run q stop (n+1) s
    | .transfer op => one s (transfer q op s)
    | .equation row => one s (equation row)
    | .indirect row => indirect stop (n+1) row
    | .assignment => one s (CAssignments.registered bs p s)
    | .scalar => ⟨[],s⟩

theorem valid {q : CPlan.Table} {bs : CAssignments.Bindings} (pick : Pick q bs)
    (p : ExecutionProfile) (stop : Address) :
    Valid (dispatch pick p stop) (Execution.Dispatch.registeredStep bs p) stop (CPlan.blocked q) := by
  intro n s
  cases n with
  | zero => exact ⟨Nat.zero_le _, .done⟩
  | succ n =>
    by_cases blocked : s.regs.pc = stop ∨ CPlan.blocked q s = true
    · simp only [dispatch, if_pos blocked]
      exact ⟨Nat.zero_le _, .done⟩
    obtain ⟨live,absent⟩ := not_or.mp blocked
    have clear := Bool.eq_false_iff.mpr absent
    simp only [dispatch, if_neg blocked]
    cases selected : pick (n+1) s with
    | planned => exact CPlan.run_valid q bs p stop (n+1) s
    | transfer op => exact one_ok live clear (fun _ ok => (transfer_ok ok).registered bs p)
    | equation row => exact one_ok live clear (fun _ ok => equation_ok bs p row ok)
    | indirect row => exact indirect_ok p stop (n+1) row clear
    | assignment => exact one_ok live clear (fun _ ok => CAssignments.registered_sound ok)
    | scalar => exact ⟨Nat.zero_le _, .done⟩

/-- The policy can alternate between any of the certified operations.
It may also decline on any attempt. Register rows, committed memory,
stop, fuel, and the first diagnostic all remain those of the scalar loop.
Callbacks can do anything at blocked PCs, including fail. -/
theorem scalar_eq {q : CPlan.Table} {bs : CAssignments.Bindings} (pick : Pick q bs)
    (p : ExecutionProfile) (stop : Address) (tick : Tick)
    (clear : ∀ s, CPlan.blocked q s = false → tick s = Execution.Dispatch.registeredStep bs p s)
    (fuel : Nat) (s : State) :
    hybrid (dispatch pick p stop) tick stop fuel fuel s = scalar tick stop fuel s :=
  hybrid_eq ((valid pick p stop).lift clear) fuel fuel (Nat.le_refl _) s

/-- On the frozen assignment accepted by the strict v4 checker, every
such policy agrees at every requested fuel cut. The trace checker supplies
no facts about host callbacks or memory prior to the frozen assignment. -/
theorem checked {q : CPlan.Table} {bs : CAssignments.Bindings} (pick : Pick q bs)
    {m : Store} {stop : Address} {r : Registers} {rows : List Registers}
    (fuel : Nat) (ok : CStrict.check m stop r rows = true) :
    hybrid (dispatch pick .base stop) (Execution.Dispatch.registeredStep bs .base)
      stop fuel fuel ⟨r,m⟩ =
      ⟨CStrictChunks.before r (rows.take fuel), ⟨CStrict.lastReg r (rows.take fuel),m⟩,
        if rows.length ≤ fuel then .stop else .fuel⟩ := by
  have reference := CStrictChunks.checked_plan q bs fuel ok
  rw [hybrid_eq (CPlan.run_valid q bs .base stop) _ _ (Nat.le_refl _)] at reference
  rw [hybrid_eq (valid pick .base stop) _ _ (Nat.le_refl _)]
  exact reference

end CSchedule
