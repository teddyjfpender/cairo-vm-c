# Definitions that a faster VM has to match

These Lean files say what a Cairo step, a field operation, Pedersen, EC_OP and
Blake2s are. They are written from public documents, not from the C code, so
that they can disagree with it. On top of them stand the theorems that a new
shortcut needs, and a program that answers questions from the same text.

```sh
make check-spec           # proofs, published answers, and the C library compared with the definitions
make check-spec-planted   # 46 planted mistakes, each has to be refused
```

Both need the Lean version of [lean-toolchain](../../lean-toolchain) and a C
compiler. On Linux x86-64 `make proof-tools TOOLS=lean` fetches Lean.

## You want to make something faster

| Your idea | What to do |
| --- | --- |
| Run several instructions at once | Prove one lemma: one iteration of your loop is one step. Copy `append` or `indirect` in [Shortcuts.lean](Shortcuts.lean), or one of [Groups.lean](Groups.lean). `loop_sound` and `mixed_eq` give the rest: exits, step limits and errors at the same step, next to any other shortcut |
| The same with a trace | The same lemma, and that the row made from your locals is that of the state they stand for. `Trace.loop_rows` then gives the rows of single steps |
| Reduce less often in a field formula | Write the formula as a list as in [Formulas.lean](Formulas.lean). `check` follows the bounds and refuses a step that could wrap |
| Another window or digit form for a multiple of a point | `windows`: if the parts add up to the scalar and each table entry is the multiple of its part, the sum is right. `digits_exact` does the arithmetic for signed digits, last carry included |
| Another walk for EC_OP | It must give P + mQ, and must decline when P is one of the points of `Hit`. `window_check` turns that into the comparisons for each window |
| Blake2s in lanes, or in another order | `lanes_rounds`, `rows_rounds`, `half_any_order` |
| One inversion for many divisions | `share_eq`. One zero turns all results into zero without a sign (`share_zero`), so take it out first, as `divideAll` does |

Then run `make check-spec`. A proof is about the Lean text. That the C code does
the same is compared on samples, not proven.

## The files

| File | Defines | Written from |
| --- | --- | --- |
| [Field.lean](Field.lean) | The field, inverse, shared inversion | Starknet documentation |
| [Reduce.lean](Reduce.lean) | Montgomery reduction and delayed reduction on 256-bit words | Montgomery, 1985 |
| [Curve.lean](Curve.lean) | Point addition, Pedersen, EC_OP | SEC 1, Starknet documentation, the parameters in `starkware-libs/cairo-lang`. Which inputs EC_OP refuses: `ec_op.rs` of cairo-vm 4.0.0 |
| [Blake.lean](Blake.lean) | Blake2s, and Starknet's hash of field elements | RFC 7693, Starknet documentation |
| [Step.lean](Step.lean) | One Cairo step, with every refusal | The Cairo paper, section 4, and cairo-vm 4.0.0 where the paper leaves a choice |
| [Block.lean](Block.lean), [Group.lean](Group.lean) | Fast blocks, and sums of multiples, in general | |
| [Trace.lean](Trace.lean) | Rows that a block writes into a buffer, in general | |
| [Formulas.lean](Formulas.lean), [Shortcuts.lean](Shortcuts.lean) | Worked examples from today's C code | |
| [Groups.lean](Groups.lean), [Class.lean](Class.lean) | The other shortcuts of the class loop, and all of them as one engine with rows | |
| [Finish.lean](Finish.lean) | The end of a proof run: end step, padding, unused cells, final addresses | [Padded proof traces](../../docs/programs.md#padded-proof-traces), cairo-vm 4.0.0 |
| [Known.lean](Known.lean) | Published answers. They are the only test of the definitions themselves | RFC 7693, the tests of cairo-lang and cairo-vm |
| [Oracle.lean](Oracle.lean) | The program | |

## The theorems, and what each one stops

[audit.py](../audit.py) lists all names and refuses any axiom beyond the three of
Lean's own logic. The ones to know:

| Theorem | Stops a shortcut that |
| --- | --- |
| `Block.mixed_eq` | reports another state, step count or error than single steps would, at any limit or exit |
| `Block.loop_sound` | runs over an exit or a hint, or publishes other registers than it computed with |
| `Block.traced_run` | returns more or fewer trace rows than steps |
| `Trace.loop_rows`, `rows_eq`, `Class.class_rows_eq` | writes another row for a step inside a block, or counts the row of a refused one |
| `Trace.loop_inside`, `Class.class_inside` | writes past the room that the caller gave for the rows, also when one shortcut follows another |
| `Finish.proof_rows`, `padded_run`, `unpadded_prefix` | pads with another row than that of the end loop, or by the wrong number |
| `Finish.cells_final`, `padding_holes`, `apart` | counts other unused cells than the steps left, or gives two cells one address |
| `Shortcuts.append_exact`, `indirect_exact` | writes to a cell that is taken, reads an empty one, or trusts a pointer that moved |
| `Reduce.formula` | lets a sum pass 2^256 or a difference go below zero |
| `Reduce.reduce_unique` | clears the bits in another order and gets another word |
| `Reduce.out_eq`, `zero_iff` | hands out P for 0, or tests a number that is not reduced against 0 only |
| `Formulas.join_words`, `twice_words` | uses a formula that is not the addition or doubling of points, or whose bounds do not hold again after it |
| `Formulas.shared_words`, `shared_fourth`, `clear_point`, `set_point`, `shared_collision` | changes the affine points or their same-x check when the dense EC_OP walk shares Z and carries Z⁴ between bits |
| `Formulas.signed_digit`, `signed_limb` | chooses the wrong Pedersen magnitude or sign for a table point's y coordinate |
| `Formulas.correction_schedule` | changes the order of inverse-table factors for a FieldSqrt power, or indexes outside the table |
| `Formulas.group_bounds`, `group_words`, `prefixes_nonzero`, `reverse_inverses`, `normalize_divide`, `xyzz_many` | exceeds the residue bounds in a group of finite points, produces a zero prefix product, or returns the wrong affine x from a shared inversion |
| `Group.windows`, `digits_exact`, `digits_small` | loses a carry of signed digits or reads the wrong table entry |
| `Group.walk_some`, `other_walk`, `window_check`, `Curve.ecOp_iff` | accepts an EC_OP input that the builtin refuses, because its own walk never met the equal x |
| `Curve.pedersen_windows` | groups the parts of the hash in a way that changes the sum |
| `Blake.half_any_order`, `rows_rounds`, `lanes_rounds` | mixes in an order that matters, or shuffles rows wrongly |
| `Field.divide_iff`, `share_eq`, `share_zero`, `divideAll_eq` | proposes a wrong quotient, or lets one zero spoil the other divisions |

The [Pedersen group model](Formulas.lean) takes any nonempty list of
finite points with independent denominators. It saves prefix products
of Z² and uses one inversion of the final product. The reverse pass
preserves the input order of the affine x coordinates. The model
assumes a successful inversion. It does not cover pointer validity,
API limits or the scalar fallback.

That P is prime is proven, not assumed.

## Traces

A trace has one row for each completed instruction: segment and offset of `pc`,
then `ap` and `fp`, taken before it runs. Immediate data gives no row, a refused
instruction gives none. `row_at` says this of the definition, and `class_rows_eq`
says that the engine of [Class.lean](Class.lean) delivers these rows: for every
program, budget and fixed stop address, and for hints that are functions of
registers and memory and act only where the plan marks one, whichever shortcuts
it takes. C writes a row before the hints of its
step. That is the same row if the hints leave `ap` and `fp` alone (`early`).

**What is said about each C function.**

- *Proven* is about the Lean definition of that name, for any size.
- *Tested*, by the parts `steps`, `groups` and `proof` of `make check-spec`: the C
  library gives the rows, memory, step count and first error of single steps. By
  `grouped_eq` the answer of the definitions is that of single steps, whichever
  shortcuts they take. So this test cannot see whether a guard here is the one in C.
- *Matched by reading only*: that a definition has the guards of its C function.
- The last column names the few places where a tool reads the C source.

| C | Lean definition | Its theorem | C source checked |
| --- | --- | --- | --- |
| Append group of `run_class` | `append`, `solve`, `group` | `group_exact`, `group_rows` | Only the addition of an immediate, `append_adjustment`, in `check-source-copy` |
| Copies in `OP_REPEAT` via `cvm_repeat` | `copy` | `copy_append`, `copy_rows`, `copy_slots` | `check-source-copy` covers copies at any length and their guards within bounds. It omits the row loop |
| Word additions in `cvm_progression` | `sum` | `sum_append`, `word_sum`, `sum_rows` | No |
| Repeated arithmetic in `cvm_append` | `append`, again and again | `append_exact`, `append_rows` | No |
| `indirect_run`, stores and loads | `indirect`, `load` | `indirect_rows`, `load_exact`, `load_rows` | No |
| `cvm_equation_with`, `cvm_equation_rest`, `cvm_append` for one step, `cvm_indirect` | `equation` and the loops above | `equation_exact` | No |
| Calls joined with their return, returns that find returns, an adjustment with its jump, in `run_class` | `follows`, `oneAfterAnother` | `chain_rows` | Within bounds: `check-source-grouped` |
| `cvm_call`, `cvm_ret`, `cvm_jump`, `cvm_branch`, `cvm_advance` | `call`, `ret`, `jump`, `branch`, `advance` | `call_exact` and so on, `one_exact` | No |
| `cvm_compare_branch` | `compareBranch` | `compare_branch_exact`, `compare_branch_run` | No, and `check-spec` has no hints |
| `run_class` with rows, `cvm_observe_hinted` | `classBlock`, `engine` | `class_rows`, `class_inside`, `class_rows_eq` | No |
| `cvm_proof_run` | `proof`, `padded`, `room` | `proof_rows`, `padding_holes` | No |
| `cvm_ranges`, `cvm_relocate_*` | `base`, `finalRow`, `finalMemory` | `apart`, `in_range` | Within bounds: `check-source-memory` |

For ordinary mutable programs with opcode tags, `cvm_run` uses the same fast
loop as `cvm_run_hinted` with a host. The `OP_REPEAT` tag covers copies and
arithmetic on `[ap-1]` with an immediate or `[ap-2]`. The span must be free of
hints. The loop limits it by the budget and stop address. When tracing or
metering, it records rows or marks accesses for the completed prefix.

**What has no theorem here, or only part of one:**

- That a shortcut of the C code which declines has changed nothing. In the
  definitions it cannot, in C it is tested by what follows.
- `compareBranch` and `sum` have their own theorems outside `classBlock`.
  The first also runs the hint. The oracle can group arithmetic as a series
  of appends, including when C keeps the running sum in a word.
- `cvm_blake_run`, several Blake2s instructions at once.
- `cvm_indirect` and `indirect_run` on the segment of a builtin, except the range
  check.
- Code made for one program (`module->dispatch`), and the replay of assigned
  memory (`assigned_run`).
- The metering form of the class loop, which marks cells and leaves out rows
  (`marks`, `omit`). `check-source-grouped` compares it within bounds.
- How hints compute their values. The theorems take a hint as any function of
  registers and memory. A hint that also depends on dictionaries, scopes, a cursor
  or the host is not such a function.
- A stop address that a syscall moves. The theorems have one fixed address, C reads
  it again after a syscall.
- The accessed cells of a run with hints. Without hints they follow from the rows
  and the final memory (`cells_final`). `class_rows_eq` does not speak of them.
- The accessed cells of a Blake2s step: [ap], its state, message and output.
  `cells` lists only the three operands. `proof` refuses such a run, as C does.
- C computes with words, remembers inverses and checks capacities in advance. The
  definitions compute in the field and check each write.

**The end of a proof run.** `proof` stops at the end loop, runs it once, counts the
unused cells and doubles the number of steps until they have room. `proof_rows`
says that its rows are those of a run of single steps without a stop, as many as
the smallest power of two with room. The first `used + 1` rows are the trace
without padding (`unpadded_prefix`). `cvm_proof_unpadded` returns only these, for the
layouts of STWO. It is not compared here, but with cairo-vm in
[tests/proof.py](../../tests/proof.py). Here C is compared on the padded form. The
layouts are `plain` and `small`, with output as the only builtin in use. Public memory, the witness of
builtins and what a prover does with all of it are not defined here.

## What is assumed

**The addition on the curve is associative.** It is the definition
`Curve.Associative`, and the theorems that use it take it as an argument:
`curve_sign`, `times_eq`, `pedersen_windows` and `ecOp_iff`. The rest of the
group law is proven: the sum stays on the curve, the order of two points does
not matter, every point has an opposite, and equal x means equal or opposite.

## What is left out

- Builtins that fill a cell when it is read, the QM31 instructions, temporary
  segments, gas and syscalls. `Step` refuses QM31 as an extension that is off.
- Hints are functions of registers and memory in the theorems. The program has none: put the cells that
  a hint would write into the segments.
- `limit` depends on the capacity that the caller chose, not on Cairo.
- `make check-spec` compares samples. Use `SEED=0x1f` for another set. It runs
  5,000 random programs and 2,500 made of groups, each six ways. It checks
  single steps, the fast VM and the class API with an empty hint table. Both
  fast paths run with and without rows. A sixth run omits both rows and the
  exit address. The samples also include 250 proof runs, 2,000 field operations,
  2,000 unreduced products, 60 hashes, about 415 EC_OP inputs in two ways and
  800 Blake2s inputs. Most EC_OP inputs are on or next to a refusal or have
  a base that shares one coordinate with one seen before.

## The program

`make build/oracle` compiles it. It reads one request per line and answers each
with one line. [Oracle.lean](Oracle.lean) lists every request.

```text
$ build/oracle
mul 3 0x10
ok 0x30
div 1 0
refused zero
run steps=2 trace=1 pc=0:0 ap=2 fp=2 seg=9/0x480680017fff8000,7,0x208b7fff7fff7ffe seg=9/1:2,0:2
ok done=2 error=none pc=0:2 ap=3 fp=2 trace=0,2,2;2,3,2 seg=0x480680017fff8000,0x7,0x208b7fff7fff7ffe seg=1:2,0:2,0x7
```

On an Apple laptop it takes 0.03 s for a run of 10,000 steps, 2 s for 100,000, and
about 70 ms for a Pedersen hash of large inputs, 35 ms for an EC_OP with a large m
and 0.02 ms for a Blake2s compression.
`lean --run` without compiling is two to thirty times slower.
