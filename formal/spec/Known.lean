import formal.spec.Curve
import formal.spec.Reduce
import formal.spec.Step

/-! Answers that were published by others. They test the definitions, which
nothing else here can do: a theorem about a wrong definition is still true.
Each line is evaluated when this file is compiled, and a wrong one is an error. -/
namespace Spec.Known
open Spec.Field

/-! ### The field -/

-- Starknet documentation, "The STARK field".
#guard P = 0x800000000000011000000000000000000000000000000000000000000000001
-- 2^256 mod P, the one of starknet-crypto's field in product form.
#guard Reduce.R % P = 576460752303422960 * 2^192 + 18446744073709551615 * 2^128 +
  18446744073709551615 * 2^64 + 18446744073709551585
#guard Reduce.out (Reduce.reduce ((Reduce.R % P) * (Reduce.R % P))) = 1
#guard divide 1 2 = some (Fin.ofNat P ((P + 1) / 2))
#guard divide 5 0 = none

/-! ### The curve

The generator and the order: Starknet documentation, "The STARK curve". -/

def generator : Curve.Point := .affine
  0x1ef15c18599971b7beced415a40f0c7deacfd9b0d1819e03d723d8bc943cfca
  0x5668060aa49730b7be4801df46ec62de53ecd11abe43a32873000c36e8dc1f
def order : Nat := 0x800000000000010ffffffffffffffffb781126dcae7b2321e66a241adc64d2f

#guard Curve.OnCurve generator
#guard Curve.times 252 order generator = .infinity
#guard Curve.times 252 (order - 1) generator = Curve.neg generator
#guard Curve.times 252 order (Curve.base 0) = .infinity

/-! ### Pedersen: starkware-libs/cairo-lang, signature_test_data.json, and the
hash of two zeros, which is the shift point -/

#guard Curve.pedersen 0x3d937c035c878245caf64531a5756109c53068da139362728feb561405371cb
  0x208a0a10250e382e1e4bbe2880906c2791bf6275695e02fbbc6aeff9cd8b31a =
  some 0x30e480bed5fe53fa909cc0f8c4d99b8f9f2c016be4c41e13a4848797979c662
#guard Curve.pedersen 0x58f580910a6ca59b28927c08fe6c43e2e303ca384badc365795fc645d479d45
  0x78734f65a067be9bdb39de18434d71e79f7b6466a4b66bbd979ab9e7515fe0b =
  some 0x68cc0b76cddd1dd4ed2301ada9b7c872b23875d5ff837b3a87993e0d9996b87
#guard Curve.pedersen 0 0 = some 0x49ee3eba8c1600700ee1b87eb599f16716b0b1022947733551fde4050ca6804

/-! ### EC_OP: the tests of ec_op.rs in cairo-vm -/

def g : Fp × Fp := (0x1ef15c18599971b7beced415a40f0c7deacfd9b0d1819e03d723d8bc943cfca,
  0x5668060aa49730b7be4801df46ec62de53ecd11abe43a32873000c36e8dc1f)
def p1 : Fp × Fp := (0x6f0a1ddaf19c44781c8946db396f494a10ffab183c2d8cf6c4cd321a8d87fd9,
  0x4afa52a9ef8c023d3385fddb6e1d78d57b0693b9b02d45d0f939b526d474c39)
def p2 : Fp × Fp := (0x68caa9509b7c2e90b4d92661cbf7c465471c1e8598c5f989691eef6653e0f38,
  0x79a8673f498531002fc549e06ff2010ffc0c191cceb7da5532acb95cdcb591)

def answers (e : Except Curve.Refusal (Fp × Fp)) (r : Fp × Fp) : Bool :=
  match e with | .ok s => s = r | .error _ => false
def refuses (e : Except Curve.Refusal (Fp × Fp)) (r : Curve.Refusal) : Bool :=
  match e with | .ok _ => false | .error s => s = r

#guard answers (Curve.ecOp p1 g 34)
  (1977874238339000383330315148209250828062304908491266318460063803060754089297,
   2969386888251099938335087541720168257053975603483053253007176033556822156706)
#guard answers (Curve.ecOp p2 g 34)
  (2778063437308421278851140253538604815869848682781135193774472480292420096757,
   3598390311618116577316045819420613574162151407434885460365915347732568210029)
#guard refuses (Curve.ecOp p1 p1 34) .sameX
#guard answers (Curve.ecOp p1 p1 0) p1
#guard refuses (Curve.ecOp (p1.1 + 1, p1.2) g 34) .curve
#guard refuses (Curve.ecOp p1 (g.1, g.2 + 1) 0) .curve

/-! ### Blake2s: RFC 7693, appendix B, with the work vector after rounds 1 and
10. Then the tests of blake2s_hash.rs in cairo-vm. -/

def abc : Array UInt8 := "abc".toUTF8.data

#guard Blake.digest abc = #[0x8C5E8C50, 0xE2147C32, 0xA32BA7E1, 0x2F45EB4E, 0x208B4537, 0x293AD69E, 0x4C9B994D, 0x82596786]
-- The hash of nothing, from the test vectors of the BLAKE2 authors.
#guard Blake.digest #[] = #[0x307a2169, 0x94809079, 0xd02111e1, 0x7c4a3542, 0x48b6551f, 0x1ea5a12c, 0xfd0d251b, 0xf9eed01e]

def list (v : Blake.Work) : List UInt32 :=
  [v.v0, v.v1, v.v2, v.v3, v.v4, v.v5, v.v6, v.v7, v.v8, v.v9, v.v10, v.v11, v.v12, v.v13, v.v14, v.v15]
def afterRounds (n : Nat) : List UInt32 :=
  let m := Blake.packBytes abc ++ Array.replicate 15 0
  list (Blake.rounds (Blake.start Blake.initial 3 true) m n)

#guard afterRounds 1 = [0x16A3242E, 0xD7B5E238, 0xCE8CE24B, 0x927AEDE1, 0xA7B430D9, 0x93A4A14E, 0xA44E7C31, 0x41D4759B,
  0x95BF33D3, 0x9A99C181, 0x608A3A6B, 0xB666383E, 0x7A8DD50F, 0xBE378ED7, 0x353D1EE6, 0x3BB44C6B]
#guard afterRounds 10 = [0xD9C994AA, 0xCFEC3AA6, 0x700D0AB2, 0x2C38670E, 0xAF6A1F66, 0x1D023EF3, 0x1D9EC27D, 0x945357A5,
  0x3E9FFEBD, 0x969FE811, 0xEF485E21, 0xA632797A, 0xDEEF082E, 0xAF3D80E1, 0x4E86829B, 0x4DEAFD3A]

/-! The self-test of RFC 7693, appendix E: one digest over 48 others, with and
without a key, for messages of up to 1024 bytes. Short messages leave most words
at zero, and then a wrong permutation goes unseen. -/

def sequence (n seed : Nat) : Array UInt8 :=
  let start : UInt32 × UInt32 × Array UInt8 := (0xDEAD4BAD * UInt32.ofNat seed, 1, #[])
  (n.fold (init := start) fun _ _ (a, b, out) => (b, a + b, out.push ((a + b) >>> 24).toUInt8)).2.2

def keyed (output : Nat) (key message : Array UInt8) : Array UInt8 :=
  let all := if key.isEmpty then message else key ++ Array.replicate (64 - key.size) 0 ++ message
  let words := Blake.hashWords (Blake.packBytes all) all.size (Blake.parameters output key.size)
  (words.flatMap fun (w : UInt32) => #[w.toUInt8, (w >>> 8).toUInt8, (w >>> 16).toUInt8, (w >>> 24).toUInt8]).extract 0 output

def selfTest : Array UInt32 := Blake.digest <|
  [16, 20, 28, 32].foldl (init := #[]) fun all output =>
    [0, 3, 64, 65, 255, 1024].foldl (init := all) fun all n =>
      all ++ keyed output #[] (sequence n n) ++ keyed output (sequence output output) (sequence n n)

#guard selfTest = #[0x081F416A, 0xCDAD25CE, 0xA6AB02FB, 0xEC1C4541, 0xB298C553, 0x87C74F4F, 0x7988DCFB, 0xFE1D4C7F]

def h : Array UInt32 := #[1795745351, 3144134277, 1013904242, 2773480762, 1359893119, 2600822924, 528734635, 1541459225]

#guard Blake.compress h (Array.replicate 16 0) 2 true =
  #[412110711, 3234706100, 3894970767, 982912411, 937789635, 742982576, 3942558313, 1407547065]
#guard Blake.compress h (#[1819043144, 1870078063, 6581362] ++ Array.replicate 13 0) 9 true =
  #[939893662, 3935214984, 1704819782, 3912812968, 4211807320, 3760278243, 674188535, 2642110762]

/-! ### Instructions: the tests of decoder.rs in cairo-vm -/

open Step in
def word (op0 op1 dst : Int) (dstReg op0Reg : Register) (source : Source) (result : Result)
    (jump : Jump) (bump : Bump) (opcode : Opcode) (extension : Extension := .none) : Option Instruction :=
  some {dst, op0, op1, dstReg, op0Reg, source, result, jump, bump, opcode, extension}

#guard Step.decode 0x04A7800080008000 = word 0 0 0 .fp .fp .imm .add .abs .add .nop
#guard Step.decode 0x0948800080008000 = word 0 0 0 .ap .ap .fp .mul .rel .one .nop
#guard Step.decode 0x4850800080008000 = word 0 0 0 .ap .ap .ap .mul .next .one .assertEq
#guard Step.decode 0x4200800080008000 = word 0 0 0 .ap .ap .op0 .op1 .jnz .none .assertEq
#guard Step.decode 0x0000800180007FFF = word 0 1 (-1) .ap .ap .op0 .op1 .next .none .nop
#guard Step.decode 0x208b7fff7fff7ffe = word (-1) (-1) (-2) .fp .fp .fp .op1 .abs .none .ret
#guard Step.decode 0x1104800180018000 = word 1 1 0 .ap .ap .imm .op1 .rel .none .call
#guard Step.decode 0x8813800180018001 = word 1 1 1 .fp .fp .ap .op1 .next .one .nop .blake
#guard Step.decode 0x1c048800180018001 = word 1 1 1 .ap .ap .fp .mul .next .none .assertEq .qm31
#guard [0x214a7800080008000, 0x294F800080008000, 0x29A8800080008000, 0x2968800080008000, 0x3948800080008000,
  0x2D48800080008000, 0x208b7fff7fff7fff, 0x1104800180018001, 0x9008800180018001, 0x8004800180018001,
  0x39104800180018000, 0x19108800180018001].all fun w => (Step.decode w).isNone

/-! ### A run: the recursive Fibonacci function that the Cairo documentation uses.
The known answer is the number. -/

def program (l : List Fp) : Step.Segment := ⟨(l.map fun n => some (.num n)).toArray, l.length, false⟩

def fibonacci : Step.Segment := program [
  0x480680017fff8000, 1, 0x480680017fff8000, 1, 0x480680017fff8000, 10,   -- push 1, 1, 10
  0x1104800180018000, 3, 0x208b7fff7fff7ffe,                              -- call fib; ret
  0x20780017fff7ffd, 4,                                                   -- fib: jmp body if n != 0
  0x480a7ffc7fff8000, 0x208b7fff7fff7ffe,                                 -- push b; ret
  0x480a7ffc7fff8000, 0x482a7ffc7ffb8000, 0x482680017ffd8000, -1,         -- body: push b, a + b, n - 1
  0x1104800180018000, -8, 0x208b7fff7fff7ffe]                             -- call fib; ret

def ran := (Step.machine {} (some (3, 0))).run 1000
  ⟨0, 0, 2, 2, #[fibonacci, ⟨#[some (.ptr 2 0), some (.ptr 3 0)], 1000, false⟩, ⟨#[], 0, false⟩, ⟨#[], 0, false⟩]⟩

#guard ran.error = none
#guard (ran.state.pcSegment, ran.state.pc) = (3, 0)
#guard Step.valueAt ran.state.mem 1 (ran.state.ap - 1) = some (.num 144)

/-! ### The Blake2s instruction, on a vector of blake2s_hash.rs -/

def cells (a : Array UInt32) : Step.Segment := ⟨a.map fun w => some (.num (Fin.ofNat P w.toNat)), 100, false⟩

/-- [ap] = blake2s(state = [fp - 5], message = [fp - 4], count = [fp - 3]), last block. -/
def hashed (count : Fp) (message : Array UInt32) := (Step.machine {} none).run 1
  ⟨0, 0, 4, 5, #[program [0x1000b7ffc7ffb7ffd],
    ⟨#[some (.ptr 2 0), some (.ptr 3 0), some (.num count), none, some (.ptr 4 0)], 9, false⟩,
    cells h, cells message, ⟨#[], 9, false⟩]⟩

#guard (hashed 2 (Array.replicate 16 0)).state.mem[4]? = some {cells
  #[412110711, 3234706100, 3894970767, 982912411, 937789635, 742982576, 3942558313, 1407547065] with cap := 9}
#guard (hashed 2 (Array.replicate 15 0)).error = some .missing
#guard (hashed (2^32) (Array.replicate 16 0)).error = some .operand

end Spec.Known
