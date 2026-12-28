# Checking the live CPU loop

The timing harness runs the fast, untraced class dispatcher. It does not
consume a witness. These *separate* correctness passes check the dispatcher
against the scalar C interpreter, the pinned transaction journals and the
strict Lean CPU.

## Run the checks

Set up the [mainnet inputs](../bench/perseverance/results/window.md#reproduce)
and [signed swap inputs](../bench/contracts/signed_swaps.md#reproduce).
Use those same values of `oracle`, `constants` and `src`. Also set `STRICT` to
a separate cairo-vm-lean checkout of #238 at
`476aef720e958770ad52decc80134d40c7382894` with its pinned dependencies.
Keep this separate from both the historical Lean reference on this branch
and the checkout supplying the window. Run from `cairo-vm-c/`.

```sh
set -eu
make CC=clang-19 CFLAGS="-O3 -march=native -DCVM_USE_INT128" all build/routes.so build/window-meter.so
work=$(mktemp -d)
signed_cpu() {
    python3 -IB tests/live_cpu.py --constants "$constants" \
        --artifacts "$src/target/release" --openzeppelin build/erc20.casm.json \
        --account build/account.casm.json "$@"
}
window_cpu() {
    python3 -IB tests/live_cpu.py --constants "$constants" --fixtures "$oracle/fixtures" "$@"
}
signed_cpu --capture "$work/signed"
window_cpu --capture "$work/window"
dir=$PWD
(
    cd "$STRICT"
    lake build CairoVM.Execution.Dispatch
    lake env python3 -IB "$dir/tests/lean_axioms.py" --lean-bin lean --v4-only
    lake env python3 -IB "$dir/tests/live_lean.py" --signed "$work/signed" --window "$work/window"
)
signed_cpu --compare "$work/signed"
window_cpu --compare "$work/window"
signed_cpu --trace-fast --compare "$work/signed"
window_cpu --trace-fast --compare "$work/window"
for width in single mixed; do
    signed_cpu --slices "$width" --compare "$work/signed"
    window_cpu --slices "$width" --compare "$work/window"
done
make CC=clang-19 CFLAGS="-O3 -march=native -DCVM_USE_INT128" \
    all build/routes.so build/window-meter.so
signed_cpu --observe-class --compare "$work/signed"
window_cpu --observe-class --compare "$work/window"
# After building the historical Lean modules with make check-lean.
python3 -B tests/lean.py --stress --rounds 256 --contracts "$oracle/fixtures"
```

The captures take about 210 MB in total. Write them to new paths outside
the checkout. Reuse the same sealed captures when testing another build.
To compare new inputs, review and regenerate the reference results and
digests together. An incomplete or reordered stream fails the digest gate.

## Evidence and limits

| Workload | Program images | Frames | Strict Stone steps |
| --- | ---: | ---: | ---: |
| 100 blocks, heights 20,061,000–20,061,099 | 75 | 3,837 | 4,113,856 |
| 32 signed two-hop Ekubo swaps | 4 | 672 | 814,280 |

1. `--capture` executes each live frame with scalar C, including the
   children of reverted calls. The stream includes the loaded image once,
   then the transaction and call identity, start, stop, terminal registers,
   exact count, complete assigned segments (including holes and the cost
   pointer), and every pre-step register row in child-before-parent order.
   The host checks the expected journal and resource evidence. The Python
   driver pins the byte digest and counts for each corpus.
2. [The strict reader](../tools/lean_live.lean) reconstructs the final
   segmented store. It checks canonical felts, addresses, register bounds,
   the first row and return, then invokes `CStrict.check` at every step.
   [CStrict.dispatch_run](../tools/lean_v4.lean) links acceptance on the
   decoded store to the strict dispatcher for any fuel, including the
   first stop and fuel exhaustion. The reader also has negative tests for
   altered registers, instruction, stop, length, field encoding and stack.
3. `--compare` runs the live, untraced class dispatcher on fresh input and
   compares the final registers, exact count, every segment and the host
   evidence. `--observe-class` checks the register rows of
   the grouped loop itself, including the interior steps of append and
   indirect runs. It runs the copy of the loop that keeps rows
   (`src/touch.c`, from the same source file). A third copy there marks
   the touched cells for hole counting, which one loop for both would
   ask about at every step.
   `--trace-fast` asks `cvm_run_hinted` for the same rows. With a host, as
   here, that is now the same loop, so it checks the way in and no second
   dispatcher. The captured rows come from single steps. The
   normal loop passes a constant null observer and is checked again. These comparisons never drive C from
   expected memory.
   `--slices single` repeatedly gives the production loop exactly one
   instruction of fuel. It checks every resumption register row against
   the sealed trace. `--slices mixed` cycles through budgets of 1, 2, 3, 5,
   8, 13, 21 and 34 so grouped operations encounter different cuts. Both
   alternate a stop at the current PC and a zero-budget call before each
   resumption. The two workloads cover 4,928,136 single-step resumptions
   and 465,290 mixed ones. Memory comparison is at frame exit.

   [The resumption proof](../tools/lean_slices.lean) joins an arbitrary finite
   list of budgets, including zero. For a valid shortcut plan, resuming only
   on fuel exhaustion gives the scalar run at the sum of the budgets. It
   preserves the exact rows, state and first stop or failure. On checked
   stores this specializes to the registered plan and any trace prefix.
   Across slices the target and step relation must stay the same. The
   separate stop probes in the test are checked against the current PC.
4. `make check-lean` covers generated, malformed and short executions with
   the repository's historical Lean oracle. An empty hint table and a live
   host exercise the untraced class dispatcher alongside the plain fast and
   traced paths. A diagnostic build also compares the interior steps of
   these prefixes, including failed executions.
   [The chunk lemmas](../tools/lean_chunks.lean) require a
   successful shortcut to establish a sequence of scalar steps and preserve
   the observation boundaries. A declining shortcut must leave state intact.
   [Assignment lemmas](../tools/lean_assignments.lean) establish direct
   and inverse writes and the builtin request discipline on a partial store.
   [The strict bridge](../tools/lean_chunks_v4.lean) gives the registered
   hybrid runner's exact prefix, state and stop or fuel result at every
   limit on a checked, frozen store.
5. [Control proofs](../tools/lean_control.lean) cover the decoder,
   classification and execution of relative immediate CALL and jump, RET,
   immediate JNZ and immediate AP addition. They include fresh and assigned
   call frames, signed stack displacements and the four-limb zero test.
   Absolute calls and jumps, non-immediate jumps and non-immediate AP
   additions remain outside these shortcut lemmas. The independent
   [branch cases](../tests/branches.py) check actual prefix effects across
   budget cuts, stop addresses and hint boundaries.

Lean checks the CPU relation on the supplied final store. It does not show
that the compiled C implementation always refines Lean, that the production
binary visited every intermediate row of the diagnostic build, that each
host assignment was justified at its time of creation, or that the shared host implements every
Blockifier rule. The checks also rely on the adapters, the pinned inputs
and the execution of the Lean checker. Keep Rust authoritative.

## Rows of steps that run together

A trace has one row `(pc, ap, fp)` for each finished step, taken before it runs. An
immediate has no row, and neither has a refused instruction. A group of steps leaves
the same rows as single steps. Two things make them:

- The loop of a class writes the rows of mixed appends, equal copies and accesses
  through one pointer while it runs them.
- `group_rows` in [class_loop.h](../src/class_loop.h) makes the others afterwards, from
  the plan alone. In every group only the last instruction may jump, call or return.
  All others go to the next instruction and leave AP, raise it by one, or raise it by
  their own constant.

A group never has more steps than the budget has left, so the rows fit in the
caller's buffer. The class loop may use the slot of the next row before it knows
whether that step succeeds. Only the first `*done` rows have a meaning.

| Was off while a trace was recorded | Now |
| --- | --- |
| Generated modules, more than one step for each entry | On in both loops |
| Reads and writes through one pointer in `cvm_run` | On |
| Equal appends in `cvm_run` | On, also in front of a stop address |
| Up to eight or 16 BLAKE2s steps in vector builds, in both loops and while holes are counted | On |
| The class loop, for `cvm_run_hinted` with a host | On |

What still takes single steps, and why:

| Case | Reason |
| --- | --- |
| `fast` is zero, and `CVM_WORKER_CHECKED` | It is the reference for all others |
| `cvm_run_hinted` without a host | The class loop needs one. Generated modules, accesses through one pointer and BLAKE2s still run in groups there |
| Equal appends with a table of hints in the older loop, and in generated code with a stop or hints | The length of a group in the plan does not know where hints are. A trace does not matter for it |
| `cvm_assigned_only` | Each step only compares cells. The loop for it, `assigned.h`, always recorded its rows |
| Pointers into the program or the stack, other builtins, the third cell of a Pedersen instance | `indirect_run` declines them with and without a trace |
| A group of which only one step fits, or a guard that fails | The step runs alone, with its own error |

`tests/steps.c` and `tests/aot.c` compare every budget and every stop with single steps:
rows, registers, memory, step count, error, and what a system call sees. A guard value
lies behind each buffer. `python3 tests/groups.py` proves that the groups ran, and
`python3 tests/groups.py PROGRAM.c ARGUMENT...` counts them in another program.

## Check the actual plan bytes

With the same captures and inputs, run the following in the strict checkout.
The C inspector needs only the private headers and the built shared library.

```sh
lake env python3 -IB "$dir/tests/live_plans.py" \
  --signed "$work/signed" --window "$work/window" \
  --fixtures "$oracle/fixtures" --artifacts "$src/target/release" \
  --openzeppelin "$dir/build/erc20.casm.json" --account "$dir/build/account.casm.json"
```

**Not run for today's plans.** The expected bytes in the reader, the two digests in the adapter and the counts below
belong to an earlier table of operations. Since then fused comparisons, solved appends, calls that return at once
and adjustments with their jump have got tags of their own, and the numbers behind them moved. Whoever has the
model has to renew all three before this check can pass. `make check` only compiles the inspector. What checks
today's tags is `tests/steps.c`, `make check-source-reuse` and `make check-source-grouped`.

[The test-only inspector](../tests/plan.c) reads both the ordinary plan
and its hint-aware operation byte. It repacks every accepted instruction
including extension bits, checks the ordering and sentinel, and exposes
control arguments. [The adapter](../tests/live_plans.py) verifies the same
sealed captures and class images, compares hint boundaries at every PC,
and deduplicates identical inputs **together with** the corresponding C
outputs. Relative transfers retain the actual PC. Width-two instructions
retain the immediate or an out-of-field sentinel at the end of the image.

[The Lean reader](../tools/lean_plan_reader.lean) uses the strict decoder
and classifier to check both operation bytes, the plan kind and every
cached control argument. It also tests that removing a copy specialization,
changing its source register, hiding a hint, changing a branch target and
dropping an immediate are detected. This scans all image offsets, including
unexecuted data and potential entries in the middle of a fused block.

| Corpus | Image offsets | Hint barriers | Copy operations | JNZ operations |
| --- | ---: | ---: | ---: | ---: |
| Signed swaps | 78,544 | 2,655 | 18,488 | 2,447 |
| Mainnet window | 1,626,861 | 50,519 | 451,911 | 47,467 |

Before deduplication, Python checks the length at every entry to a group
of identical appends or consecutive indirect accesses. It reconstructs
the spans from the wire words, including changes in AP, immediate values
and signed displacement boundaries. It counts hint sites from the CASM
metadata, including immediate data. The Lean reader checks classifications
and control arguments, and reconstructs the repeated-copy byte independently
from the verified span, source and hint barriers. Copies from AP[-2] or
older cannot use the AP[-1] feedback shortcut.

The extended rows include two extra fields, the append span and whether
that span contains any hint. On the mainnet window alone the reader accepted
248,958 distinct rows. The canonical sorted rows had SHA-256
`8d009bf7e2585b46e9eb4e23d3e74ccf8ca321caec775f5a0a1161002136c0af`.
Of the 451,911 copy slots above, 15,941 select the repeated path. These are
static table counts. They do not measure dynamic frequency. The signed
counts in the table are inherited from the parent, whose original
nine-field combined witness has a different format. To reproduce the
window-only check, omit the signed arguments and keep `--window` and
`--fixtures`.

### Installed hint tags

The same command checks every hint in order, including multiple hints at
one PC. The inspector reads the private tag byte and the corresponding
PC and kind. The adapter independently obtains operand shapes and literal
values from the original CASM. A dereference does not provide a static
literal. The reader tests four valid controls and rejects six changes to
the shape, kind, literal or tag.

| Corpus | Hints | Compare with 2¹²⁸ | Divide by 2⁶⁴ | Divide by 2¹²⁸ |
| --- | ---: | ---: | ---: | ---: |
| Signed swaps | 2,668 | 467 | 242 | 234 |
| Mainnet window | 50,737 | 5,256 | 1,770 | 2,984 |

The 53,405 normalized rows have SHA-256
`f99be72c97892bc23bc2365afaba1ef639327874c66590ec7f241f91c5926c34`.
The combined run pins both digests. [The hint lemmas](../tools/lean_quick.lean)
cover the selector and displacement guard, exact power-of-two recognition
and equality of the specialized and scalar proposals for canonical inputs.
These claims assume a successful read of the indicated immediate. Address
availability, aliasing and assignment still need run-time checks. Hint
proposals remain untrusted inputs to CPU validation.

### Relation to execution

[The plan proof](../tools/lean_plan.lean) links checked copy, arithmetic
and branch rows to the registered v4 dispatcher. Each batch tests the frame once.
A copy reads the current state, so it can depend on a previous result.
The proof retains the exact successful prefix, including the state at
the first fault and the original error. Scalar ticks at hint boundaries
may update memory or fail. This is a model of the decoded transitions.
Its assumptions include consistency of decoded memory with the checked
image and correspondence of the C stores, host state and callbacks.

[The AP[-1] proof](../tools/lean_repeat.lean) specializes that result.
For any prefix of the exact one-word feedback instruction, it derives the
intermediate source reads from the first assigned value. Given the initial
frame guard, a fresh suffix, sufficient capacity, representable PCs and
a hint-free span that excludes the stop PC, one snapshot and one
`Store.writeMany` give the final memory of the registered v4 dispatcher.
The theorem also fixes all pre-step register rows, the final PC, AP and FP,
and freshness for the next instruction. It applies equally to a felt or
pointer source. It does not assume the intermediate steps succeed.

The strict audit also preprocesses the C fill routine. Set `CC` to the
desired C89 compiler (defaults to `cc`). The [source proof](../tools/lean_repeat_source.lean)
evaluates the resulting restricted program. The
[composition theorem](../tools/lean_repeat_refinement.lean) derives agreement
at all addresses, assuming the inputs decode to the initial stack.
See [source coverage](../formal/source/README.md#parsed-c-copy-to-the-strict-cpu)
for the precise C subset and remaining caller assumptions.
The 72 statements in this audit include the two standalone C fill theorems.

## Optional timing diagnostic

The published comparison retains the original timer. Its C interval starts
in Python just before the FFI call. The C syscall time is subtracted inside
the Python callback, leaving crossing overhead in the C measurement. The
Rust peer measures inside its native runner.

Build `build/window-clock.so` with the same compiler and flags as the VM
and add `--native-clock` to either live benchmark for a separate comparison.
[The shim](../bench/contracts/window_clock.c) measures inside C, subtracting
the entire callback on that thread. A child has a separate interval so its
work is included once. A failed clock read or inconsistent clock fails the
run. The diagnostic has a distinct profile suffix and records the shim
digest. Keep these samples separate from the default series. Neither
series measures end-to-end block execution.

## Grouped indirect writes

[The indirect model](../tools/lean_indirect.lean) starts with a decoded
image and a consistent partial store. A group writes a fresh suffix of
one ordinary or standard range-check segment. The pointer stays in the
same stack slot even if AP advances. `CIndirect.registered_edge` follows
the strict dispatcher's actual builtin requests and deduction registry.
Neither of these destinations produces an independent candidate.

`CIndirect.scan_eq` clips the scan to fuel, space and the stop. Pending
hints and failed input guards stop it earlier. `run_sound` shows why reading
from the original stack and then publishing the results together preserves
the register rows, extent and memory of the ordered steps. The remaining
budget and exact pre-state at a side exit are in `resume`. The separate
[guard lemmas](../formal/Guards.lean) cover the unsigned stop distance,
per-PC hint test, frame predecessor, register selection and dispatch range.

A failing range check leaves the offending cell untouched. The CPU error
type has no dedicated builtin rejection, so the proof takes that code as a
parameter. `range_check` applies the runner validator assuming a valid
earlier prefix and a matching final stop slot if present. Other runners,
stop-slot installation and callback behavior remain outside this proof.

## Direct equations

[The equation model](../tools/lean_equations.lean) keeps the three stack
addresses independent. They can name the same cell. A hit in
`CEquations.run_sound` agrees with the registered step, including the
updated extent. The model covers immediate and stack inputs, holes,
read-only memory, both inverse positions, pointer differences and a zero
quotient with a nonzero divisor. An assigned destination that disagrees
with the computed result fails with the original assertion error.
`append_hit` links fresh arithmetic and the checked pointer increment
to the mixed append loop. A refused shortcut leaves the general
interpreter responsible for deduction and errors.

## Mixing shortcuts in the same run

[The scheduler](../tools/lean_schedule.lean) can choose a different
shortcut at every turn using the live state and remaining budget.
It combines append and branch plans, relative CALL and jump, RET,
immediate AP updates, direct equations, indirect runs, assignments
and scalar fallback. A choice can carry facts about the decoded image,
segment ownership and store extents. It cannot supply a successor state.
Each shortcut computes its own result or declines without consuming fuel.

`CSchedule.valid` proves that all successful batches fit their budgets
and follow registered CPU steps up to the next hint or stop.
`scalar_eq` permits any fixed step function at blocked entries. Under the
same stop and step function it preserves every register row, final memory
and first error. On a frozen store accepted by `CStrict.check`, `checked`
specializes this result to every fuel cut. The selector, image and layout
must still correspond to the actual C data.
