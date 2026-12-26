import lean_plan

/-!
The AP[-1] specialization snapshots a single word before filling a span.
Relate the one-snapshot Store update to the *registered* strict v4 CPU.
Only the initial stack and immutable code are inputs to the theorem.
-/
namespace CRepeat
open CairoVM CChunks CPlan

def feedback : Source := .stack .ap 32767

def advance (r : Registers) : Registers := afterCopy r feedback

def rows (r : Registers) : Nat → List Registers
  | 0 => []
  | n+1 => r :: rows (advance r) n

def writes (ap : Nat) (x : Value) : Nat → List (Address × Value)
  | 0 => []
  | n+1 => (⟨1,ap⟩,x) :: writes (ap+1) x n

/-- Each offset labels a *word* of the exact feedback instruction.
    There are no immediates to skip in this specialization. -/
def Covers (s : State) (stop : Address) (hint : Nat → Bool) (n : Nat) : Prop :=
  ∀ i < n, let pc : Address := ⟨0,s.regs.pc.offset+i⟩
    pc ≠ stop ∧ hint pc.offset = false ∧
    ∃ w : CairoVM.Felt, s.memory.read pc = some (.felt w) ∧ (copy feedback).encode = w.val

theorem feedback_address (r : Registers) (pos : 0 < r.ap) (small : r.ap < 2^63) :
    feedback.addr r = ⟨1,r.ap-1⟩ ∧ feedback.inBounds r = true := by
  have off : DecodedInstruction.signedOffset 32767 = -1 := by decide
  have h : CControl.index r .ap 32767 = ⟨1,r.ap-1⟩ := by
    change (⟨1,(((r.ap : Int) + DecodedInstruction.signedOffset 32767) % 2^64).toNat⟩ :
      Address) = _
    rw [off, Int.emod_eq_of_lt (by omega) (by omega)]
    congr 1
    omega
  simp [feedback, Source.addr, Source.inBounds, h, Nat.sub_lt pos Nat.one_pos]

/-- All supplied prefixes are executable. No assumption about intermediate
    register rows, Store writes, hint values or builtin answers is needed. -/
theorem run_registered (bs : CAssignments.Bindings) (profile : ExecutionProfile)
    (stop : Address) (hint : Nat → Bool) (cap n : Nat) (s : State) (x : Value)
    (small : cap < 2^63) (space : s.regs.ap+n ≤ cap)
    (code : s.regs.pc.segment = 0) (fits : s.regs.pc.offset+n < 2^64)
    (ready : Ready s) (fresh : Fresh s) (plan : Covers s stop hint n)
    (source : s.memory.read ⟨1,s.regs.ap-1⟩ = some x) :
    ∃ t : State, s.memory.writeMany (writes s.regs.ap x n) = .ok t.memory ∧
      Segment (Execution.Dispatch.registeredStep bs profile) stop
        (fun u => hint u.regs.pc.offset) s (rows s.regs n) t ∧
      t.regs = ⟨⟨0,s.regs.pc.offset+n⟩,s.regs.ap+n,s.regs.fp⟩ ∧ Fresh t := by
  induction n generalizing s with
  | zero =>
    refine ⟨s, rfl, .done, ?_, fresh⟩
    simp [← code]
  | succ n ih =>
    have live := plan 0 (by omega)
    have here : (⟨0,s.regs.pc.offset+0⟩ : Address) = s.regs.pc := by simp [← code]
    dsimp only at live
    rw [here] at live
    obtain ⟨away, clear, w, fetch, exactWord⟩ := live
    have cached : image s (copy feedback) = true := by simp [image, fetch, exactWord]
    have pos : 0 < s.regs.ap := lt_of_lt_of_le ready.2.1 ready.2.2.1
    obtain ⟨addr, input⟩ := feedback_address s.regs pos (by omega)
    have valid : s.regs.apAddr.Valid64 ∧ x.Valid64 :=
      ⟨by simp [Registers.apAddr, Address.Valid64]; omega, (Store.valid_of_read source).2⟩
    have writable : ∃ m, s.memory.write s.regs.apAddr x = .ok m := by
      have hole : s.memory.read s.regs.apAddr = none := fresh _ (Nat.le_refl _)
      simp [Store.write, valid, hole]
    obtain ⟨m, write⟩ := writable
    let u : State := ⟨advance s.regs,m⟩
    have hit : appendCell cap s feedback = some u := by
      have pc : s.regs.pc.offset + (copy feedback).size < 2^64 := by
        change s.regs.pc.offset + 1 < 2^64
        omega
      simp [appendCell, show s.regs.ap < cap by omega, cached, input, addr,
        source, write, u, advance]
      exact pc
    obtain ⟨probe,next,_⟩ := append_edge small ready hit
    have fresh' := (append_fresh small ready fresh hit).2.2
    have ap : u.regs.ap = s.regs.ap + 1 := rfl
    have pc : u.regs.pc.offset = s.regs.pc.offset + 1 := rfl
    have source' : u.memory.read ⟨1,u.regs.ap-1⟩ = some x := by
      change m.read _ = _
      rw [ap, Nat.add_sub_cancel]
      exact (Store.read_write write s.regs.apAddr).trans (if_pos rfl)
    have tail : Covers u stop hint n := by
      intro i hi
      have old := plan (i+1) (by omega)
      dsimp only at old ⊢
      rw [pc, show s.regs.pc.offset + 1 + i = s.regs.pc.offset + (i+1) by omega]
      obtain ⟨ne,free,y,atY,yEq⟩ := old
      refine ⟨ne,free,y,?_,yEq⟩
      change m.read _ = _
      rw [Store.read_write write, if_neg (by simp [Registers.apAddr])]
      exact atY
    obtain ⟨t, update, segment, regs, final⟩ :=
      ih u (by omega) code (by omega) next fresh' tail source'
    refine ⟨t, ?_, .next away clear (CAssignments.probe_registered probe) segment, ?_, final⟩
    · change s.memory.writeMany ((s.regs.apAddr,x) :: writes (s.regs.ap+1) x n) = _
      rw [Store.writeMany,write]
      exact update
    · rw [regs, pc, ap, show u.regs.fp = s.regs.fp by rfl]
      simp [Nat.add_assoc, Nat.add_comm 1]

end CRepeat
