import Std

/-! Straight-line CASM for the Sierra u64_safe_divmod fixture in Hints.md.
The same instruction list generates the C fixture and the field equations.
All stack values below are on one final memory, independent of how a
witness was produced. This is a typed projection, not a general CPU. -/
namespace CvmHint

abbrev P : Nat := 2^251 + 17 * 2^192 + 1
abbrev W : Nat := 2^64
abbrev R : Nat := 2^128

/-- Initial AP = FP = 5. RC base [fp-5] is (2,0), saved FP and PC at
[fp-2], [fp-1] are (1,0), (3,0). The other stack slots are felts,
except the returned RC pointer at slot 10, in segment 2. -/
structure Witness where
  stack : Nat → Nat
  rc : Nat → Nat
  stop : Nat

inductive Insn where
  | range (dst : Int) (offset : Nat)
  | incr (dst src : Int)
  | sumToFP (dst x y : Int) (inc : Bool)
  | mulFP (dst x y : Int)
  | advance (delta : Nat)
  | copy (src : Int)
  | ret

open Insn

def program : List Insn :=
  [range 4 0, incr (-1) 3, sumToFP (-3) (-1) (-2) true,
   range (-2) 1, range (-1) 2, mulFP (-3) (-3) (-2),
   sumToFP (-4) (-3) (-1) false, advance 3, copy (-3), copy (-3), ret]

def word (flags : Nat) (dst op0 op1 : Int) : Nat :=
  (dst + 32768).toNat + (op0 + 32768).toNat * 2^16 +
    (op1 + 32768).toNat * 2^32 + flags * 2^48

/-- Stone AssertEq and Ret encodings, including the two immediate words. -/
def encode : Insn → List Nat
  | range d i => [word 0x4802 d (-5) i]
  | incr d x => [word 0x4824 d x 1, 1]
  | sumToFP d x y inc => [word (if inc then 0x4831 else 0x4031) d x y]
  | mulFP d x y => [word 0x4052 d x y]
  | advance n => [word 0x4826 0 (-5) 1, n]
  | copy x => [word 0x4812 0 (-1) x]
  | ret => [word 0x208b (-2) (-1) (-1)]

def image := program.flatMap encode

theorem image_exact : image =
    [0x480280007ffb8004, 0x4824800180037fff, 1, 0x48317ffe7fff7ffd,
     0x480280017ffb7ffe, 0x480280027ffb7fff, 0x40527ffe7ffd7ffd,
     0x40317fff7ffd7ffc, 0x482680017ffb8000, 3, 0x48127ffd7fff8000,
     0x48127ffd7fff8000, 0x208b7fff7fff7ffe] := by decide

def slot (w : Witness) (base : Nat) (off : Int) := w.stack (base + off).toNat

/-- The only indirect reads use the fixed RC base. Its output pointer is
checked independently of the three RC cells. All additions and products of
felts reduce modulo P, including the equation for b - (r + 1). -/
def steps (w : Witness) (ap : Nat) : List Insn → Prop
  | [] => False
  | range d i :: xs =>
    slot w ap d = w.rc i ∧ w.rc i < R ∧ steps w (ap+1) xs
  | incr d x :: xs =>
    slot w ap d = (slot w ap x + 1) % P ∧ steps w (ap+1) xs
  | sumToFP d x y inc :: xs =>
    slot w 5 d = (slot w ap x + slot w ap y) % P ∧
      steps w (if inc then ap+1 else ap) xs
  | mulFP d x y :: xs =>
    slot w ap d = (slot w 5 x * slot w ap y) % P ∧ steps w ap xs
  | advance n :: xs => ap = 10 ∧ w.stop = n ∧ steps w (ap+1) xs
  | copy x :: xs => w.stack ap = slot w ap x ∧ steps w (ap+1) xs
  | ret :: xs => xs = [] ∧ ap = 13

def Accept (code : List Nat) (a b : Nat) (w : Witness) : Prop :=
  code = image ∧ w.stack 1 = a ∧ w.stack 2 = b ∧ steps w 5 program

/-- Natural arithmetic follows from the three range checks and the field
equations, with no hypothesis that either proposed output was honest. -/
theorem divmod_unique {a b q r t u m : Nat}
    (hb : b < W) (hr : r < R) (hu : u < R) (hq : q < R)
    (ht : t = (r + 1) % P) (hd : b = (u + t) % P)
    (hm : m = (b * q) % P) (he : a = (m + r) % P) :
    0 < b ∧ a / b = q ∧ a % b = r := by
  have bound : b * q ≤ W * R := Nat.mul_le_mul (Nat.le_of_lt hb) (Nat.le_of_lt hq)
  unfold P W R at *
  rw [Nat.mod_eq_of_lt (by omega : r + 1 < 2^251 + 17 * 2^192 + 1)] at ht
  rw [Nat.mod_eq_of_lt (by omega : u + t < 2^251 + 17 * 2^192 + 1)] at hd
  rw [Nat.mod_eq_of_lt (by omega : b * q < 2^251 + 17 * 2^192 + 1)] at hm
  rw [Nat.mod_eq_of_lt (by omega : m + r < 2^251 + 17 * 2^192 + 1)] at he
  have pos : 0 < b := by omega
  refine ⟨pos, (Nat.div_mod_unique pos).mpr ?_⟩
  omega

theorem sound {code : List Nat} {a b : Nat} {w : Witness}
    (hb : b < W) (h : Accept code a b w) :
    0 < b ∧ w.stop = 3 ∧ w.stack 8 = a / b ∧ w.stack 9 = a % b ∧
      w.stack 11 = a / b ∧ w.stack 12 = a % b := by
  rcases h with ⟨_, rfl, rfl, h⟩
  change w.stack 9 = w.rc 0 ∧ w.rc 0 < R ∧
    w.stack 5 = (w.stack 9 + 1) % P ∧
    w.stack 2 = (w.stack 6 + w.stack 5) % P ∧
    w.stack 6 = w.rc 1 ∧ w.rc 1 < R ∧
    w.stack 8 = w.rc 2 ∧ w.rc 2 < R ∧
    w.stack 7 = (w.stack 2 * w.stack 8) % P ∧
    w.stack 1 = (w.stack 7 + w.stack 9) % P ∧
    10 = 10 ∧ w.stop = 3 ∧ w.stack 11 = w.stack 8 ∧ w.stack 12 = w.stack 9 ∧
    ([] : List Insn) = [] ∧ 13 = 13 at h
  obtain ⟨er, hr, ht, hd, eu, hu, eq, hq, hm, he, _, stop, oq, or', _⟩ := h
  rw [← er] at hr
  rw [← eu] at hu
  rw [← eq] at hq
  obtain ⟨pos, q, r⟩ := divmod_unique hb hr hu hq ht hd hm he
  exact ⟨pos, stop, q.symm, r.symm, oq.trans q.symm, or'.trans r.symm⟩

/-- A fast-path proposal using unsigned division is a complete witness.
Every nonpointer slot of this concrete ABI is filled here. -/
def honest (a b : Nat) : Witness :=
  let q := a / b
  let r := a % b
  { stack := fun i => match i with
      | 1 => a
      | 2 => b
      | 5 => r + 1
      | 6 => b - (r + 1)
      | 7 => b * q
      | 8 | 11 => q
      | 9 | 12 => r
      | _ => 0
    rc := fun i => match i with
      | 0 => r
      | 1 => b - (r + 1)
      | 2 => q
      | _ => 0
    stop := 3 }

theorem complete {a b : Nat} (ha : a < W) (hb : b < W) (pos : 0 < b) :
    Accept image a b (honest a b) ∧ a / b < W ∧ a % b < W := by
  have hq := Nat.div_le_self a b
  have hr := Nat.mod_lt a pos
  have he := Nat.div_add_mod a b
  change (_ ∧ _ ∧ _ ∧
    a % b = a % b ∧ a % b < R ∧
    a % b + 1 = (a % b + 1) % P ∧
    b = (b - (a % b + 1) + (a % b + 1)) % P ∧
    b - (a % b + 1) = b - (a % b + 1) ∧ b - (a % b + 1) < R ∧
    a / b = a / b ∧ a / b < R ∧
    b * (a / b) = (b * (a / b)) % P ∧
    a = (b * (a / b) + a % b) % P ∧
    10 = 10 ∧ 3 = 3 ∧ a / b = a / b ∧ a % b = a % b ∧
    ([] : List Insn) = [] ∧ 13 = 13) ∧ a / b < W ∧ a % b < W
  unfold W at ha hb
  have h₁ : a % b + 1 < P := by unfold P; omega
  have h₂ : b < P := by unfold P; omega
  have h₃ : b * (a / b) < P := by unfold P; omega
  have h₄ : a < P := by unfold P; omega
  rw [Nat.sub_add_cancel hr, he, Nat.mod_eq_of_lt h₁, Nat.mod_eq_of_lt h₂,
      Nat.mod_eq_of_lt h₃, Nat.mod_eq_of_lt h₄]
  unfold W R
  exact ⟨⟨rfl, rfl, rfl, rfl, by omega, rfl, rfl, rfl, by omega, rfl,
    by omega, rfl, rfl, rfl, rfl, rfl, rfl, rfl, rfl⟩, by omega, by omega⟩

/-- The only proposals with an accepting completion are the two unsigned
word operations used in the fast path. Both directions use the same image. -/
theorem word_iff (a b : UInt64) (nz : b ≠ 0) (q r : Nat) :
    (∃ w, Accept image a.toNat b.toNat w ∧ w.stack 8 = q ∧ w.stack 9 = r) ↔
      q = (a / b).toNat ∧ r = (a % b).toNat := by
  rw [UInt64.toNat_div, UInt64.toNat_mod]
  constructor
  · rintro ⟨w, h, rfl, rfl⟩
    obtain ⟨_, _, hq, hr, _⟩ := sound b.toNat_lt h
    exact ⟨hq, hr⟩
  · rintro ⟨rfl, rfl⟩
    have pos : 0 < b.toNat := Nat.pos_of_ne_zero fun h =>
      nz (UInt64.toNat_inj.mp (h.trans UInt64.toNat_zero.symm))
    exact ⟨honest a.toNat b.toNat, (complete a.toNat_lt b.toNat_lt pos).1, rfl, rfl⟩

/-- Interface to the C range, slack and reconstruction checks. The
    product here is mathematical multiplication of a word by an RC128. -/
theorem guard_iff (a b : UInt64) (nz : b ≠ 0) (q r : Nat) :
    (q < R ∧ r < R ∧ r < b.toNat ∧ b.toNat * q + r = a.toNat) ↔
      (∃ w, Accept image a.toNat b.toNat w ∧ w.stack 8 = q ∧ w.stack 9 = r) := by
  rw [word_iff a b nz, UInt64.toNat_div, UInt64.toNat_mod]
  have pos : 0 < b.toNat := Nat.pos_of_ne_zero fun h =>
    nz (UInt64.toNat_inj.mp (h.trans UInt64.toNat_zero.symm))
  constructor
  · rintro ⟨_, _, lt, eq⟩
    have h : a.toNat / b.toNat = q ∧ a.toNat % b.toNat = r :=
      (Nat.div_mod_unique pos).mpr (by omega)
    exact ⟨h.1.symm, h.2.symm⟩
  · rintro ⟨rfl, rfl⟩
    have hq := Nat.div_le_self a.toNat b.toNat
    have ha := a.toNat_lt
    have hb := b.toNat_lt
    have hr := Nat.mod_lt a.toNat pos
    unfold R
    exact ⟨by omega, by omega, hr, Nat.div_add_mod _ _⟩

/-- Independent expected decoder fields in CvmInsn order. Offsets are
signed and each flag is assigned directly from the typed operation. -/
def decoded : Insn → List Int
  | range d i => [d,-5,i, 0,1,0,0,0,2,4,0]
  | incr d x => [d,x,1, 0,0,1,1,0,2,4,0]
  | sumToFP d x y inc => [d,x,y, 1,0,4,1,0,if inc then 2 else 0,4,0]
  | mulFP d x y => [d,x,y, 0,1,4,2,0,0,4,0]
  | advance _ => [0,-5,1, 0,1,1,1,0,2,4,0]
  | copy x => [0,-1,x, 0,1,4,0,0,2,4,0]
  | ret => [-2,-1,-1, 1,1,2,0,1,0,2,0]

end CvmHint

#print axioms CvmHint.image_exact
#print axioms CvmHint.divmod_unique
#print axioms CvmHint.sound
#print axioms CvmHint.complete
#print axioms CvmHint.word_iff
#print axioms CvmHint.guard_iff

def main (args : List String) : IO Unit := do
  let [path] := args | throw (IO.userError "expected output header path")
  IO.FS.writeFile path ("static const CvmWord image[] = {\n" ++
    String.join (CvmHint.image.map (fun x => s!"    {x}UL,\n")) ++ "};\n" ++
    "#ifdef HINT_DECODER\nstatic const CvmInsn expected[] = {\n" ++
    String.join (CvmHint.program.map (fun op =>
      "    {" ++ String.intercalate "," ((CvmHint.decoded op).map toString) ++ "},\n")) ++
    "};\n#endif\n")
