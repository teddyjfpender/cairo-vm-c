# What a prover needs, and what is here

A prover does not run a program. It takes the trace and the memory of a run and
proves that they obey the rules of Cairo. This page says what a caller needs from
a Cairo VM for that, as the sources stood in December 2026, and what this library
has. It is a list for [issue 21](https://github.com/teddyjfpender/cairo-vm-c/issues/21).
Nothing fetched for it was built or run: every statement about another project
comes from reading its source.

**In short.** There are two paths. Starknet's transaction prover uses the newer
one, for a prover named STWO. For that path this library makes the rows, the
memory and the list of public cells of a Cairo 0 program without hints. The
program may use every builtin of the two STWO layouts, Blake2s and QM31. CI
compares all of it with cairo-vm 4.0.0. What is missing there: hints, Cairo 1
executables, and the step from here into the prover. For the older path there is
a padded trace in the layouts `plain` and `small`. No proof has been made from
either yet.

## Versions read

| What | Version | Commit |
| --- | --- | --- |
| Rust cairo-vm | 4.0.2, which the next two rows use | [`06700cbd`][vm] |
| Provers: `vm_runner`, `adapter`, bootloader runner | main of 20 December 2026 | [`27d1eff8`][pr] |
| Starknet OS, aggregator and transaction prover | main of 22 December 2026 | [`8834bbc5`][sq] |
| Cairo compiler and its executable target | 2.23.0-rc.0, which the provers use | [`2016f778`][co] |
| This library | main | [`c3ac3cf`][me] |

* cairo-vm 4.1.0 came out on 16 December 2026. It
  [takes Pedersen out](https://github.com/starkware-libs/cairo-vm/commit/968fcdb2cac277c1356dd8ff41d391012977e5c8)
  of the layout `recursive_large_output`. Our table follows 4.0.2.
* The live tests here compare with cairo-vm 4.0.0 ([Cargo.toml](../bench/rust/Cargo.toml)).
  That one is built and run, in CI.
* Slices 1 and 4 below were added after the commit in the last row. What they
  changed links to a file instead of a line.
* The OS is Cairo 0 source. It is compiled at build time, so no compiled OS is in
  its repository. Its [program hashes][oshash] are.
* The transaction prover uses an older commit of the provers, `9ec459a7`.
  We read the newer one.
* The bootloaders are [compiled files][blreadme]. Their source is not in that repository.

## Two paths

**The padded path** gives the prover a finished execution table, whose length is
a power of two. The layout fixes how many builtin cells come with each step. If
the cells do not suffice, the VM repeats the last step until they do.

**The STWO path** takes the steps as they are. An adapter sorts them by opcode,
pads the builtin segments and gives each cell its final address.

| Rule | Padded path | STWO path |
| --- | --- | --- |
| Entry | `__start__` | The same |
| End | `__end__`, a jump to itself. The VM [runs it once][vmstep] | The same. The adapter [takes the last row as the final state][adlast] |
| First stack cells | [`fp`, then 0][vmentry], then a pointer for each builtin | The same |
| Builtin segments | [All of the layout][vmbuiltins], also unused ones | The same |
| Layouts | [15, one of them `dynamic`][vmlayouts] | [`all_cairo_stwo` or `stwo_no_ecop`][leaflayout] |
| Not allowed | What the layout lacks | [ECDSA and Keccak segments][adno] |
| Blake2s and QM31 instructions | No layout rule for them was found | [Yes][adext] |
| Padding of steps | [To a power of two, until all cells fit][vmpad] | [None][runnercfg] |
| Padding of builtins | By the number of steps | [The next power of two, at least 16 instances][adpad]. The adapter does it |
| Missing builtin outputs | [Filled by the VM][vmfill], if asked | Filled by the VM, `vm_runner` [asks for it][runnercfg]. The adapter [stops at a hole][adhole] |
| Other holes in memory | Counted, they need [spare cells][vmcells] | [Become zero][adzero] |
| Temporary segments | [Merged before the end of the run][vmend] | The same |
| Final addresses | Given by the VM | [Given by the adapter][adrel], once. The VM [must leave them alone][runnercfg] |
| Public memory | Program, first stack cells, [return values][vmreturn], output | [The same list][adapt], as offsets |
| Handed over | Trace, memory, [public and private input][vmair] | One [`ProverInput`][adinput] |

cairo-vm also has a mode for `cairo1-run` with [another first stack][vmentry].
The executables of the Cairo compiler do not use it: they
[start and stop][coproof] like Cairo 0 programs.

### Which path does Starknet use?

*Fact.* The prover for single transactions uses STWO. It runs a small OS, packs
the run as a Cairo PIE and hands it to [`privacy_recursive_prove`][sqprove]. That
runs [a bootloader with the PIE as its task][privtask], in proof mode,
[without step padding][leafrun].

*Fact.* The OS itself does not run in proof mode. The [OS runner][osrun] makes an
ordinary run in the layout `all_cairo` and returns a PIE. So do the aggregator
and the small OS. The bootloader that takes the PIE is what gets proven.

*Guess.* Whole blocks use STWO too. The release tags of the prover repository
carry the name of Starknet's proving service. But no source that we read shows
what that service runs.

*Fact.* The padded path is still offered, by [`cairo_program_runner`][cprair].

## The matrix

The four columns after the capability say who needs it: a Cairo 1 **exe**cutable,
a Cairo **0** program, the **boot**loader that is proven with a task inside, and
the Starknet **OS**. "Some" means that it depends on the program.

* **Works**: there, and tested in proof mode.
* **Code**: there, and tested outside proof mode or only in part.
* **Missing**: not there.
* **Refused**: there is a check that says no.

| Capability | Exe | 0 | Boot | OS | Here |
| --- | --- | --- | --- | --- | --- |
| Canonical start, end loop and end step | yes | yes | yes | no | **Works** ([proof.c][cproof], [tests/proof.py](../tests/proof.py)) |
| First stack and builtin segments of 14 layouts | yes | yes | yes | yes | **Code** ([runner.c][crunner]). In proof mode it is compared with the Lean model for all 14, but only four can run: two padded, two without padding |
| Layout `dynamic` | no | some | no | no | **Refused** ([runner.c][cnames]) |
| `plain` and `small`, padded | no | some | no | no | **Works** ([proof.c][cenough]) |
| Other layouts, padded | some | some | some | no | **Refused** ([proof.c][crefuse]) |
| Steps without padding, in `all_cairo_stwo` and `stwo_no_ecop` | yes | yes | yes | no | **Works** ([proof.h](../include/proof.h), [tests/proof.py](../tests/proof.py)) |
| Declared builtins besides output | yes | some | yes | yes | **Works** without padding, for all that the STWO layouts have. **Refused** with padding ([proof.c][crefuse]) |
| Builtin outputs filled at the end | yes | some | yes | no | **Works** without padding ([builtin.h](../include/builtin.h)). With padding only output is allowed, which has none |
| Blake2s instructions | some | some | yes | yes | **Works** without padding ([proof_blake.cairo](../bench/proof_blake.cairo)). **Refused** with padding ([proof.c][cext]) |
| QM31 instructions | some | some | yes | ? | **Works** without padding ([proof_qm31.cairo](../bench/proof_qm31.cairo)). **Refused** with padding ([proof.c][cext]) |
| Steps recorded while hints run | yes | some | yes | no | **Code** ([cpu.c][chinted], [tests/steps.c](../tests/steps.c)). The proof runner takes no hints |
| Loader for a Cairo 1 executable | yes | no | some | no | **Missing**. [casm.py](../tools/casm.py) reads contract classes |
| Core hints of Cairo 1 | yes | no | some | no | **Code**, all 30 ([hint.def](../include/hint.def)) |
| The 4 hints for executables | yes | no | some | no | **Refused** ([hint.def][crefusals]) |
| Hints of Cairo 0 | no | some | yes | yes | **Refused** ([run.py][cnohints]) |
| Segments made during the run | yes | some | yes | yes | **Code**. Their number and size are fixed before the run |
| Temporary segments and their merge | some | some | yes | yes | **Code** ([temporary.h](../include/temporary.h)). All rules come at the end, and no hint uses it |
| Check that hint scopes are closed | yes | some | yes | yes | **Missing**. `cvm_finish` does not look |
| Final addresses, trace and memory files | yes | yes | yes | no | **Works** ([encode.h](../include/encode.h)) for `plain`, `small` and the two STWO layouts. The adapter of STWO does not want them |
| List of public cells | yes | yes | yes | no | **Works** for the STWO layouts ([proof.h](../include/proof.h)). For `plain` and `small` only in Python ([run.py][cpublic]) |
| AIR private input | padded | padded | padded | no | **Missing** |
| `ProverInput` | STWO | STWO | STWO | no | **Missing**. Rows, cells and public cells are in memory after a run, but nothing hands them to the adapter |
| Make a Cairo PIE | some | some | no | yes | **Code**, [4 builtins, no extra segments](programs.md#cairo-pie-v11) |
| Run a Cairo PIE as a task | no | no | yes | no | **Missing**. [pie.py](../tools/pie.py) repeats a run, it does not load a task |

Notes on the columns:

* A program that is only a *task* needs no proof mode. It needs an ordinary run
  or a PIE. A Cairo 1 executable has [a second entry][coentry] for that.
* The PIE runner of cairo-vm [refuses proof mode][vmpie].
* The two simple bootloaders contain each of the two Blake2s instructions once.
  The leaf bootloader also contains one QM31 instruction. We found them by
  decoding `data`. We could not decode the OS, since no compiled file is there.

## Hints

### Cairo 1 executables

The [compiler's list][cohints] has 43 kinds in four enums. We compared the names
in each enum with the rows of [hint.def](../include/hint.def).

| Enum | Kinds | Here |
| --- | ---: | --- |
| `CoreHint` | 30 | All run |
| `DeprecatedHint` | 7 | All run |
| `StarknetHint` | 2 | `SystemCall` runs. `Cheatcode` is refused |
| `ExternalHint` | 4 | All refused |

The four refused kinds are what an executable has and a contract has not:

| Hint | When | What it does |
| --- | --- | --- |
| `WriteRunParam` | [In every executable][cowrite] | Writes the arguments, in new segments for arrays |
| `AddMarker` | [If the program can panic][comarker] | Keeps the panic data for the message. Writes no memory |
| `AddRelocationRule` | [With more than one dictionary][corule] | Merges the dictionaries into one segment |
| `AddTrace` | [Where the program calls `trace`][cotrace] | Keeps a backtrace. Writes no memory |

The Rust runner puts every dictionary after the first in a
[temporary segment][codict]. Ours puts each in an ordinary one ([dict.c][cdict]).
As we read it, an executable with two dictionaries would then fail its own check
that one starts where the other ends. It also builds its [dictionary arena][coarena] itself, with
`AllocSegment`. Nothing here tests that yet.

### Cairo 0: bootloaders

Cairo 0 hints are Python text. A VM knows each text by heart or cannot run it.
Two hints are the same kind here if their text is equal.

| Program | Places | Kinds | In cairo-vm | Only in the bootloader runner |
| --- | ---: | ---: | ---: | ---: |
| [`leaf_simple_bootloader`][blprog] | 50 | 47 | 19 | 28 |
| `privacy_simple_bootloader` | 42 | 39 | 15 | 24 |
| `aggregator_wrapper` | 33 | 30 | 16 | 14 |
| `simple_output` (test) | 6 | 6 | 3 | 3 |
| `concat_aggregator` (test) | 5 | 5 | 0 | 5 |

This library runs none of them. To count again, for a compiled file `p.json`:

```sh
python3 -c "import json; h = [x['code'] for v in json.load(open('p.json'))['hints'].values() for x in v]; print(len(h), len(set(h)))"
```

The three bootloader programs have 56 kinds together, by their names in the Rust
source. A star marks those that both simple bootloaders use.

* In cairo-vm, 22: `ADD_SEGMENT`\*, `ASSERT_NN`\*, `ASSERT_NOT_ZERO`,
  `BLAKE2S_UNPACK_FELTS`\*, `CAIRO_KECCAK_FINALIZE_V1`\*,
  `IS_LESS_THAN_63_BITS_AND_NOT_END`\*, `IS_QUAD_RESIDUE`, `MEMCPY_*`\* (2),
  `MEMSET_*`\* (2), `NONDET_ELEMENTS_OVER_*`\* (2), `RANDOM_EC_POINT`, `RECOVER_Y`,
  `RELOCATE_SEGMENT`\*, `RUN_P_CIRCUIT`, `SPLIT_FELT`, `SPLIT_INT`,
  `SPLIT_INT_ASSERT_RANGE`, `UNSIGNED_DIV_REM`\*, `VM_EXIT_SCOPE`\*.
* Only in the bootloader runner, 34: `BOOTLOADER_PROGRAM_HASH`\*, `DUMP_*` (4),
  `EXECUTE_TASK_*`\* (5), `INNER_SELECT_BUILTINS_SELECT_BUILTIN`\*, `LOAD_*_INPUT` (3),
  `LOAD_PROGRAM_SEGMENT`\*, `OUTPUT_HASH_FUNC_TO_AP`, `SELECT_BUILTINS_ENTER_SCOPE`\*,
  `SIMPLE_BOOTLOADER_*` (5), `SIMULATE_ECDSA_*` (3), `SIMULATE_EC_OP_*` (1),
  `SIMULATE_KECCAK_*`\* (8).

The last two columns come from looking up each text, without white space, in
[`hint_code.rs`][vmhints] and in [`codes.rs`][blhints]. A text in both counts for
the first.

### Cairo 0: the Starknet OS

We counted the entries of each enum in [`enum_definition.rs`][oshints]:

| Enum | Kinds | Used by |
| --- | ---: | --- |
| `OsHint` and `HintExtension` | 85 + 2 | The OS |
| `CommonHint` | 9 | The OS and the aggregator |
| `StatelessHint` | 62 | Either |
| `AggregatorHint` | 6 | The aggregator |
| `DeprecatedSyscallHint` | 18 | Old contracts that the OS runs |

So the OS and the aggregator have 164 kinds of their own. The OS alone has between
96 and 158. Both also use hints that cairo-vm has. We could not count those
without the compiled programs. This library runs none of either sort.

## The work, in slices

**Done: 1 and 4**, by one function, `cvm_proof_unpadded`. They cover programs
without hints only. The others are open.
[How to use it](programs.md#proof-runs-without-padding).

*These are conclusions, not facts.* Each slice ends in something that a user can
do. The STWO path comes first, because it is the one that Starknet's sources show
in use, and because it needs no layout arithmetic. Small means a change in one or
two places, medium a new part with its own tests, large several new parts.

| | A user can then | Work | Test | Needs | Size |
| --- | --- | --- | --- | --- | --- |
| 1, done | Get the unpadded run of a Cairo 0 program without hints, with any STWO builtin | An option for no padding, both STWO layouts, filled builtin outputs, the list of public cells | Trace, memory and public cells equal those of cairo-vm with padding off. A program that leaves an output unread | – | Small to medium: the rows and the setup exist, the filling does not |
| 2 | Prove that run with the upstream prover | A file with the raw parts, and a small Rust tool that makes a `ProverInput` of them | `ProverInput` equals the one of `vm_runner`. One proof made and verified. A changed cell is rejected | 1 | Medium: a second language, and a heavy build outside the normal checks |
| 3 | Prove a Cairo 1 executable without dictionaries | A loader, hints in the proof runner, `WriteRunParam`, `AddMarker`, `AddTrace`, arguments | The same comparison, for programs with arrays, a panic and each builtin. Wrong arguments are refused | 1, and 2 for the proof | Medium: the core hints and their dispatch exist |
| 4, done | The same with Blake2s and QM31 | Let the proof runner accept them | One program for each | 1 | Small: the instructions exist, and unpadded steps need no count of cells |
| 5 | The same with dictionaries | Temporary segments in the dictionary hints, `AddRelocationRule`, the arena | Programs with 0, 1, 2 and many dictionaries, one of them empty | 3 | Medium: the merge exists, but takes all rules at the end and reserves segments before |
| 6 | Prove a task inside a bootloader | The 51 hints of the two simple bootloaders, scopes, loading of programs and PIEs, PIEs with all builtins | The privacy bootloader with one PIE, then the leaf bootloader | 1, 4, 5 | Large: there is no Cairo 0 hint runner at all |
| 7 | Run the Starknet OS to a PIE | 158 hint kinds at most, those of cairo-vm, the state behind them | A stored block, compared with the PIE of the Rust runner | 6 for the hint runner | Large: more hints than all others together, and they read Starknet state |
| 8 | Use the padded path in other layouts | Cell counts for each layout, private input | The five programs of today in each layout, against cairo-vm | 1 | Medium to large: rules for 12 more layouts |

Slice 4 was done for Cairo 0. That a Cairo 1 executable with these instructions
runs too has to be shown with slice 3. Slice 1 is useful alone: it gives a
second opinion on the Rust trace. Slices 1 to 5 cover plain Cairo 1 programs. A
program could also skip slice 6 and leave the bootloader to Rust, once our PIEs
hold more than four builtins. Slice 8 should wait for a user who asks for it.

## Not known

* What Starknet runs in production for whole blocks: which path, which bootloader,
  which commit.
* How many cairo-vm hints the OS uses, and whether it contains QM31 instructions.
* How the applicative bootloader looks today. The newest prover commit has only
  `aggregator_wrapper` in that place.
* Whether a proof made from this library's trace verifies. We have not tried. We
  only know that the trace, the memory and the public cells of the test programs
  are those of cairo-vm 4.0.0.
* Whether the raw parts in slice 2 suffice. The adapter takes a
  [`CairoRunner`][adapt], which only cairo-vm can make. Its [parts][adrel] are
  public functions, and one tool of the provers reads [`ProverInput` from a
  file][prfile]. The tool would lean on both, and neither promises to stay.

[vm]: https://github.com/starkware-libs/cairo-vm/tree/06700cbdb710ba8dc59cdb194c20c648624d6a0d
[pr]: https://github.com/starkware-libs/proving/tree/27d1eff8e5cb5bc122382062a49d119fbee8e148
[sq]: https://github.com/starkware-libs/sequencer/tree/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6
[co]: https://github.com/starkware-libs/cairo/tree/2016f778dbff768878ef46aabe9f783f001e314b
[me]: https://github.com/teddyjfpender/cairo-vm-c/tree/c3ac3cfc60dd4202ca56b867750627cbaed92643
[oshash]: https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/apollo_starknet_os_program/src/program_hash.json
[blreadme]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/compiled_cairo_programs/README.md
[vmstep]: https://github.com/starkware-libs/cairo-vm/blob/06700cbdb710ba8dc59cdb194c20c648624d6a0d/vm/src/cairo_run.rs#L212-L216
[adlast]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/adapter/src/opcodes.rs#L320-L342
[vmentry]: https://github.com/starkware-libs/cairo-vm/blob/06700cbdb710ba8dc59cdb194c20c648624d6a0d/vm/src/vm/runners/cairo_runner.rs#L666-L715
[vmbuiltins]: https://github.com/starkware-libs/cairo-vm/blob/06700cbdb710ba8dc59cdb194c20c648624d6a0d/vm/src/vm/runners/cairo_runner.rs#L325-L440
[vmlayouts]: https://github.com/starkware-libs/cairo-vm/blob/06700cbdb710ba8dc59cdb194c20c648624d6a0d/vm/src/types/layout.rs#L44-L70
[leaflayout]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/leaf_prover/src/prove_leaf.rs#L79-L80
[adno]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/adapter/src/relocator.rs#L110-L112
[adext]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/adapter/src/opcodes.rs#L105-L106
[vmpad]: https://github.com/starkware-libs/cairo-vm/blob/06700cbdb710ba8dc59cdb194c20c648624d6a0d/vm/src/vm/runners/cairo_runner.rs#L992-L1010
[runnercfg]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/vm_runner/src/main.rs#L86-L101
[adpad]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/adapter/src/builtins.rs#L123-L189
[vmfill]: https://github.com/starkware-libs/cairo-vm/blob/06700cbdb710ba8dc59cdb194c20c648624d6a0d/vm/src/vm/vm_core.rs#L804-L928
[adhole]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/adapter/src/builtins.rs#L154-L165
[vmcells]: https://github.com/starkware-libs/cairo-vm/blob/06700cbdb710ba8dc59cdb194c20c648624d6a0d/vm/src/vm/runners/cairo_runner.rs#L1319-L1340
[adzero]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/adapter/src/relocator.rs#L67-L70
[vmend]: https://github.com/starkware-libs/cairo-vm/blob/06700cbdb710ba8dc59cdb194c20c648624d6a0d/vm/src/vm/runners/cairo_runner.rs#L984-L986
[adrel]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/adapter/src/relocator.rs#L20-L38
[vmreturn]: https://github.com/starkware-libs/cairo-vm/blob/06700cbdb710ba8dc59cdb194c20c648624d6a0d/vm/src/vm/runners/cairo_runner.rs#L1414-L1455
[adapt]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/adapter/src/adapter.rs#L11-L56
[vmair]: https://github.com/starkware-libs/cairo-vm/blob/06700cbdb710ba8dc59cdb194c20c648624d6a0d/vm/src/vm/runners/cairo_runner.rs#L1587-L1607
[adinput]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/adapter/src/lib.rs#L25-L38
[coproof]: https://github.com/starkware-libs/cairo/blob/2016f778dbff768878ef46aabe9f783f001e314b/crates/cairo-lang-execute-utils/src/lib.rs#L26-L48
[sqprove]: https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/starknet_transaction_prover/src/proving/prover.rs#L28-L52
[privtask]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/privacy_prove/src/lib.rs#L60-L98
[leafrun]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/leaf_prover/src/prove_leaf.rs#L136-L153
[osrun]: https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/starknet_os/src/runner.rs#L29-L88
[cprair]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/cairo-program-runner/src/bin/cairo_program_runner/main.rs#L40-L53
[cproof]: https://github.com/teddyjfpender/cairo-vm-c/blob/c3ac3cfc60dd4202ca56b867750627cbaed92643/src/proof.c#L87-L110
[crunner]: https://github.com/teddyjfpender/cairo-vm-c/blob/c3ac3cfc60dd4202ca56b867750627cbaed92643/src/runner.c#L33-L69
[cnames]: https://github.com/teddyjfpender/cairo-vm-c/blob/c3ac3cfc60dd4202ca56b867750627cbaed92643/src/runner.c#L16-L31
[cenough]: https://github.com/teddyjfpender/cairo-vm-c/blob/c3ac3cfc60dd4202ca56b867750627cbaed92643/src/proof.c#L53-L67
[crefuse]: https://github.com/teddyjfpender/cairo-vm-c/blob/c3ac3cfc60dd4202ca56b867750627cbaed92643/src/proof.c#L79-L85
[cext]: https://github.com/teddyjfpender/cairo-vm-c/blob/c3ac3cfc60dd4202ca56b867750627cbaed92643/src/proof.c#L30
[chinted]: https://github.com/teddyjfpender/cairo-vm-c/blob/c3ac3cfc60dd4202ca56b867750627cbaed92643/src/cpu.c#L307-L316
[crefusals]: https://github.com/teddyjfpender/cairo-vm-c/blob/c3ac3cfc60dd4202ca56b867750627cbaed92643/include/hint.def#L76-L79
[cnohints]: https://github.com/teddyjfpender/cairo-vm-c/blob/c3ac3cfc60dd4202ca56b867750627cbaed92643/tools/run.py#L104-L105
[cpublic]: https://github.com/teddyjfpender/cairo-vm-c/blob/c3ac3cfc60dd4202ca56b867750627cbaed92643/tools/run.py#L76-L97
[coentry]: https://github.com/starkware-libs/cairo/blob/2016f778dbff768878ef46aabe9f783f001e314b/crates/cairo-lang-executable/src/executable.rs#L38-L49
[vmpie]: https://github.com/starkware-libs/cairo-vm/blob/06700cbdb710ba8dc59cdb194c20c648624d6a0d/vm/src/cairo_run.rs#L279-L291
[cohints]: https://github.com/starkware-libs/cairo/blob/2016f778dbff768878ef46aabe9f783f001e314b/crates/cairo-lang-casm/src/hints/mod.rs#L82-L363
[cowrite]: https://github.com/starkware-libs/cairo/blob/2016f778dbff768878ef46aabe9f783f001e314b/crates/cairo-lang-runnable-utils/src/builder.rs#L506-L512
[comarker]: https://github.com/starkware-libs/cairo/blob/2016f778dbff768878ef46aabe9f783f001e314b/crates/cairo-lang-runnable-utils/src/builder.rs#L574
[corule]: https://github.com/starkware-libs/cairo/blob/2016f778dbff768878ef46aabe9f783f001e314b/crates/cairo-lang-runnable-utils/src/builder.rs#L612-L645
[codict]: https://github.com/starkware-libs/cairo/blob/2016f778dbff768878ef46aabe9f783f001e314b/crates/cairo-lang-casm-run/src/dict_manager.rs#L33-L43
[cdict]: https://github.com/teddyjfpender/cairo-vm-c/blob/c3ac3cfc60dd4202ca56b867750627cbaed92643/src/dict.c#L213-L225
[coarena]: https://github.com/starkware-libs/cairo/blob/2016f778dbff768878ef46aabe9f783f001e314b/crates/cairo-lang-runnable-utils/src/builder.rs#L446-L461
[blprog]: https://github.com/starkware-libs/proving/tree/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/compiled_cairo_programs/programs
[vmhints]: https://github.com/starkware-libs/cairo-vm/blob/06700cbdb710ba8dc59cdb194c20c648624d6a0d/vm/src/hint_processor/builtin_hint_processor/hint_code.rs
[blhints]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/cairo-program-runner-lib/src/hints/codes.rs
[oshints]: https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/starknet_os/src/hints/enum_definition.rs#L365-L585
[cotrace]: https://github.com/starkware-libs/cairo/blob/2016f778dbff768878ef46aabe9f783f001e314b/crates/cairo-lang-sierra-to-casm/src/invocations/trace.rs#L10-L20
[prfile]: https://github.com/starkware-libs/proving/blob/27d1eff8e5cb5bc122382062a49d119fbee8e148/crates/dev_utils/src/bin/prove.rs#L69
