# The prover supplies the quotient and remainder

The fixture is Cairo 2.19.0's `u64_safe_divmod` followed by three stores
and a return. Inputs are an RC128 pointer, a `u64` dividend and a nonzero
`u64` divisor. The fast path in [quick.h](../src/quick.h) can use one
unsigned word division for the witness when the two inputs fit and the
divisor is nonzero. This optimization leaves every program check in place.

## What enforces the result

With AP and FP initially 5, the hint proposes stack cells 8 and 9. The C
test's hostile mode supplies those cells directly and runs an empty hint
table. Its honest mode uses the actual typed DivMod hint. Both execute the
same 13 program words in checked and fast strict-v4 mode. Acceptance
requires an 11-step return to (3,0), final AP 13 and FP 0, a valid RC128
segment with returned stop (2,3), and the two output cells at 11 and 12.

The first three assertions below use separate 128-bit range cells. Let
`P = 2^251 + 17·2^192 + 1`. Each row gives a wrong proposal that both C
engines accept if only that check is removed. For a removed range check the
mutant writes the small input `a` into that range cell, preserving the
builtin length and ABI. The last mutant checks `a = a`.

| Word PC | Required constraint | a | b | q | r |
|---|---|---:|---:|---:|---:|
| 0 | r fits | 1 | 2 | 1 | P−1 |
| 4 | (b−r−1) mod P fits | 5 | 3 | 0 | 5 |
| 5 | q fits | 1 | 2 | (P+1)/2 | 0 |
| 7 | a = (bq+r) mod P | 3 | 2 | 0 | 0 |

[Quint](Hints.qnt) chooses the two proposals independently and folds the
pure intervening computations into four successive checks. It uses the real
field modulus. The deterministic suite exhausts all 3,584 choices with
a, q and r in 0…7 and b in 1…7. The native [C suite](hints.c) exhausts
61,440 per engine over 0…15 with b positive. It checks the rejection class,
the four mutant witnesses, pointer substitutions, zero divisors and word
boundaries. Random simulation also includes field representatives and RC
boundaries. These counts describe different tests.

[Lean](Hints.lean) uses one typed instruction list for its straight-line
equations and the generated C input. `image_exact` pins every encoded word.
`divmod_unique` proves both that the slack equation cannot wrap and that
`b*q+r` stays below P. `sound` quantifies over arbitrary final assignments
to the felt slots and range cells. The ABI fixes the pointer segments and
saved registers. `complete` gives an accepting assignment on valid inputs.
`word_iff` proves that for unsigned 64-bit inputs and a nonzero divisor the
only proposals admitting any accepting completion are the Lean UInt64
quotient and remainder. `guard_iff` connects the integer predicates used in
the C checks below to existence of an accepting assignment. No assumption
is made about an honest prover.

## Source verification

`make check-source-hints` runs both drivers of this section. The
[first](source/hint.py) generates a fresh image header in a temporary directory. It uses the x86-64 LP64 model and
`-DCVM_PORTABLE_CARRY` to select the portable
carry and borrow code. CBMC does not implement the compiler-specific
`__builtin_addcl` and `__builtin_subcl` alternatives. The driver requires
all assertions, including safety and unwinding assertions, to succeed.
The second run requires every explicit cover point to be reachable,
including successful proposals, overflow guards and hostile inputs.
The loop limits 6, 14 and 34 cover fixed-size arrays and limb loops.

Three assumptions limit the inputs:

- `slot_guard` assumes the segment size that `cvm_new` enforces.
- `slot_guard` and `input_guard` assume that an operand was checked when the
  hint table was built. The handler no longer checks it at run time.
  `admission` proves this of `prepare_direct`, for every hint a caller can
  pass. [cpu.c](../src/cpu.c) calls the handler with the tag of the same row.
- `proposal` leaves out divisors that need general long division. A caller
  can pass them, so that case is **not** covered here, only by the tests.

The [harness](source/hint.c) compiles the same [inline handler](../src/quick.h)
and [arithmetic](../src/hint_word.h) used by the VM. An observer records
the argument and result limbs at the call boundary and forwards the call
to the production implementation. The checks compose at these interfaces.

| Entry point | Source property |
|---|---|
| `decode_image` | For the exact image, `cvm_decode` and `cvm_supported` accept all 11 instructions, consume all 13 words and match every signed offset, flag and immediate against a separate projection of the typed program. |
| `admission` | [prepare_direct](source/admit.c) grants the fast path only to a dereference with a register selector of 0 or 1 and a 16-bit offset, or to a canonical immediate. The tag names the hint's own operation. |
| [`fused_jump`](source/compare_branch.c) | On a four-cell stack, a successful comparison and branch have the same registers, extent and cells as `simple_hint` followed by `cvm_branch`. Refusing the fused path changes none of these. It marks the two cells that the branch reads, and none on refusal. That the branch reads the output of the hint is a condition of [`plan_ops`](../src/hints.c) and assumed here. Each of the three admitted comparison tags is checked separately with symbolic stack contents, register values and offsets. |
| [`appended_jump`](source/append_branch.c) | Given a five-cell stack after a guarded append, the value helper for a jump through `[ap-1]` agrees with the ordinary branch and the expected PC, AP and FP. A pointer to offset zero takes the jump. The model checks that marking the predicate again has no effect. |
| `tagged` | An immediate divisor 2^64 or 2^128 skips the numeric kernel. For every dividend it gets the same quotient and remainder. |
| `slot_guard` | For all capacities allowed by `cvm_new`, arbitrary register values, selectors and offsets, the combined guard requires AP and FP below 2^63 and matches a signed 128-bit address calculation. |
| `input_guard`, `alias_guard` | A symbolic expression on a one-cell stack selects exactly a canonical immediate or an available direct felt. Coincident destinations in a valid 5 / 3 call force an atomic fallback. |
| `arithmetic` | For all pairs of four-limb inputs, the numeric guard is exact. Outputs are zero-extended unsigned division and remainder or the bit slices for divisors 2^64, 2^123 and 2^128. |
| `proposal` | For this 13-cell frame, all tags and used lengths are symbolic. Numeric inputs cover word division, the three splits and zero divisors. The handler forwards cells 1 and 2 to the kernel. It publishes results in cells 8 and 9 only if 8 is vacant and 9 is vacant or already agrees. Success sets used length to max(old, 10). A miss preserves all cells and used length. Both preserve registers. |
| `range_slack` | The actual RC128 validator accepts precisely the felt values below 2^128. For any such remainder and word divisor, `felt_add`, `felt_sub` and RC128 accept the modular slack exactly when r < b. |
| `product_bound` | Actual `felt_mul` returns a value below 2^192 for every word and RC128 quotient. |
| `final_equation` | Given a product m below 2^192 and RC128 remainder r, `felt_add` and `cvm_equal` accept exactly m + r = a in natural arithmetic, including when the low word wraps. |

### Fast class runner

The [second driver](source/fast_hint.py) checks the [specialized helpers](source/fast_hint.c)
in [cpu.c](../src/cpu.c) and [specialize.h](../src/specialize.h). The harness
uses the same Lean-generated words and calls `cvm_decode`, `cvm_prepare` and the
function of [hints.c](../src/hints.c) that fills the table of hints. The parts of that table
are separate arrays here. That the one allocation of `cvm_plan_hints` has room for each of them,
without overlap, is the proof `room` in [width.c](source/width.c).
It asserts that the plan selects the expected instruction kinds, the prepared span that
begins at the hint, and the two-write span at PC 4. CBMC checks unwinding at 15 and the driver
separately requires 16 reachable cover points across four runs.

- `fast_ranges` starts just after proposal injection. It checks PC 0's
  indirect RC write, PC 1's increment including both carries, and PC 3's
  inverse deduction for every word divisor and RC128 remainder. The
  grouped writes at PCs 4 and 5 must commit the maximal valid prefix.
  A single-step retry must also refuse the failing cell. The harness
  reassigns constants only after asserting their values, keeping array
  indices concrete between steps.
- `fast_product` starts at PC 6 with arbitrary word inputs, an empty
  product slot and RC128 proposals. It checks both multiplication
  backends, the zero shortcut, operand selection and every result limb.
  The observer calls the real kernel and records its inputs and output.
- `fast_equality` starts at PC 7 with any product below 2^192 and any RC128
  remainder. It checks the fast zero shortcut and the four-limb comparison.
  The instruction advances exactly when their sum is the word dividend.

These are separate checks of the live slots at instruction boundaries.
The harness calls the helpers directly. It does not run the outer dispatcher
or the slow diagnostic path after a refusal. The native suite exercises
both paths and checks the final return.

### Exact PC 6 product

`make check-source-product` calls the production `felt_mul` with a word
divisor and a two-word quotient in either order, with distinct input objects
and an output separate or aliasing either input. The inputs may have equal
values. Both backends check all four output limbs.

- [Native](source/product.c) checks two exact unsigned 128-bit columns,
  including unsigned overflow checks. [Lean](Product.lean) proves both
  column bounds and reconstruction of the natural and Cairo field product.
- [Portable](source/portable.c) checks the radix-2^32 decomposition,
  the single-digit multiplier and the wrapping carry into limb two.
  [The driver](source/portable.py) sends CBMC's entire violation query to
  Z3 and requires unsatisfiability. It selects a simplification tactic
  before solving and omits post-query requests for a counterexample.
  Nine queries cover three destinations, the forward order and the
  reversed order partitioned by a zero or nonzero upper quotient limb.
  In Lean, `digit_bound` and `high_fits` bound the intermediate sums.
  `portable_exact` equates this arithmetic with the native columns.
- [CCheckedDiv.unique_proposal](CheckedDiv.lean) quantifies over both
  backends, both orders and arbitrary proposals. The composed checks accept
  exactly the unsigned quotient and remainder. `accept_iff` relates the
  same checks to existence of an accepting typed execution of the image.

The interface between CBMC bit vectors and the Lean arithmetic definitions
is transcribed by hand. Compiler-specific carry intrinsics are disabled in
these CBMC runs. The general long division
body is omitted from `proposal` and the checker rejects any reachable
call to it. Other inputs, the separate `Split` cap guard, transcription of
compiler output, compiler-specific carry instructions, dispatch, builtin
routing, generic fallback and compiler correctness remain outside these
source proofs. The native suite exercises the complete instruction sequence.

## Reproduce the source and image

The compiler's [unsigned dispatch](https://github.com/starkware-libs/cairo/blob/b6f31262d6e4524018fd84f3aa63bdd02bb0ddfd/crates/cairo-lang-sierra-to-casm/src/invocations/int/unsigned.rs#L151)
selects [build_div_rem](https://github.com/starkware-libs/cairo/blob/b6f31262d6e4524018fd84f3aa63bdd02bb0ddfd/crates/cairo-lang-sierra-to-casm/src/invocations/int/bounded.rs#L57-L179)
with the KnownSmallRhs algorithm. The [assembler](https://github.com/starkware-libs/cairo/blob/b6f31262d6e4524018fd84f3aa63bdd02bb0ddfd/crates/cairo-lang-casm/src/assembler.rs)
and [encoder](https://github.com/starkware-libs/cairo/blob/b6f31262d6e4524018fd84f3aa63bdd02bb0ddfd/crates/cairo-lang-casm/src/encoder.rs)
define the two immediate words, offsets and flags used in Lean.

This is the Sierra input used with the [v2.19.0 release](https://github.com/starkware-libs/cairo/releases/tag/v2.19.0)
Linux x86-64 `sierra-compile`. Save as `div.sierra` with a final newline.

```
type RangeCheck = RangeCheck;
type u64 = u64;
type NZ = NonZero<u64>;

libfunc divmod = u64_safe_divmod;
libfunc rc = store_temp<RangeCheck>;
libfunc store = store_temp<u64>;

divmod([0], [1], [2]) -> ([3], [4], [5]);
rc([3]) -> ([6]);
store([4]) -> ([7]);
store([5]) -> ([8]);
return([6], [7], [8]);

quotient@0([0]: RangeCheck, [1]: u64, [2]: NZ) -> (RangeCheck, u64, u64);
```

```sh
sierra-compile div.sierra div.casm
sha256sum div.sierra div.casm
# 5d9423e57c15b92add863759b19bec189b81b14c608162755d9ad1a5df4c2471  div.sierra
# d03a428faa41b91085abf9ae5cb05a6cfbc26aa1fcdeb79a90504e2b52fdb789  div.casm
```

The compiler emits text. The corresponding instructions are transcribed
in `CvmHint.program`. Running Lean exports the words checked by
`CvmHint.image_exact` directly into the C fixture.

```sh
make check-formal-lean     # the theorems, the image, and the C tests on it
make check-quint           # the model
build/formal-hints --bench
```

## Focused measurement

This historical comparison predates the wider DivMod fast paths on #232.
See the [integrated measurements](Measurements.md) for newer revisions.

With identical harnesses against #232 at `145f5e06` and the same tree
changing only `src/quick.h`, the median CPU time fell from **379.84 to
297.98 ns per call**. The median of paired baseline/new ratios was **1.32×**
and 17 of 19 pairs improved. Each process measured 250,000 calls via
`clock()`, pinned to logical CPU 6 on a shared AMD EPYC 9V74 host. The
order alternated per pair. GCC 14.2.0 used the default C89 `-O3` build.
The timed loop includes resetting the VM, generating inputs and expected
outputs, loading the frame, running untraced fast CASM, validating the RC
segment and checking outputs. Program setup is outside the timer. To
reproduce, link the same harness against each static library and alternate
the two binaries with `--bench`. This measures a targeted routine and
does not estimate the proportion of block execution spent in DivMod.
