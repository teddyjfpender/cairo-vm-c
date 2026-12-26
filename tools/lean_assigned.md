# Checking assigned Cairo frames

An assigned request supplies original class words and a complete memory witness.
The CPU starts at an entry point, reads only assigned operands and stops on the
first return to a designated address. The request has no reference registers or
step count. The C driver checks image and request hashes over the exact JSONL
bytes, including the newline.

Run these optional checks from `cairo-vm-c`. The ordinary Lean checkout and
dependency pins stay unchanged. Build the Lean CPU in the checkout
named by `CAIRO_VM_LEAN` with its usual toolchain first.

```sh
(cd "$CAIRO_VM_LEAN" && lake build CairoVM.Execution.Dispatch)
make build/libcvm.so
work=$(mktemp -d)
# Set v4 to a separate checkout of cairo-vm-lean at
# 804f25e7be81934143bfda3439a732cf109b9023 with upstream/sequencer initialized.
fixtures="$v4/tools/oracle/fixtures"
constants="$v4/upstream/sequencer/crates/blockifier/resources/blockifier_versioned_constants_0_14_4.json"
```

## Fresh witnesses from the mainnet archives

[lean_archive.py](lean_archive.py) runs the C CPU with CASM hints, builtins and
a test host for the eight syscall kinds reached here. It verifies the hashes
of both compressed inputs and the syscall constants before use. This path
needs no RPC, retained Blockifier output or running node.

```sh
python3 -IB tools/lean_archive.py "$fixtures" --constants "$constants" \
  --output "$work/visible.jsonl"
python3 -IB tools/lean_archive.py "$fixtures" --constants "$constants" \
  --discarded --output "$work/discarded.jsonl"

for kind in visible discarded; do
  python3 -IB tests/lean_assigned.py --inputs "$work/$kind.jsonl" --save "$work/$kind"
done
```

For a short run add `--block 20061009 --transaction 2` to the two generation
commands. That transaction has two visible frames and three discarded frames.
The full window is blocks 20,061,000 through 20,061,099.

| Frame set | Transactions | Classes | Frames | CPU steps |
| --- | ---: | ---: | ---: | ---: |
| Visible | 374 | 73 | 3,340 | 3,629,063 |
| Discarded | 95 | 28 | 497 | 484,793 |

Visible execution uses archived top-level calls, deployment addresses, block
metadata and transaction-entry storage. The host checks call arguments, return
values, ordered events, deployments and storage changes. Only archived committed
diffs advance the prestate between transactions. The public trace omits failed
execution bodies. Private reconstruction starts at the account with the captured
calldata, rolls back failed children, and checks the reported panic data and
address, class and selector stack. No attempted effects enter committed state.

Gas is a fixed generous test budget. The host does not meter nested calls or
derive transaction fees. Random EC hints use a deterministic witness. A fresh
reconstruction can differ from the witness used on a historical node. This
experiment makes no claim of full transaction, fee or state-root verification.

The generated streams above have the following SHA-256 digests.

| File | SHA-256 |
| --- | --- |
| `visible.jsonl` | `8240c10d550a9aa25487869b4b2d26a72ec07e8fb5968461653142d7bc46f389` |
| `discarded.jsonl` | `9450c779be71ea5b53b536ea139b3a6510a8300092ebf8d189ab07cd62c036a6` |

## Rebinding the new traces to the original archive

This optional check invokes the external checkout's Python ABI and syscall
checkers on the new requests and C responses. The adapter recomputes the input
stream digest from the original class images and transaction metadata. The
visible history check covers storage and events. The recovered tree check covers
parent steps, response trailers and child rollback. Supply the same block and
transaction selection used for generation, if any.

```sh
python3 -IB tests/lean_archive_audit.py --source "$v4" \
  --requests "$work/visible.jsonl" --answers "$work/visible/answers.jsonl"
python3 -IB tests/lean_archive_audit.py --source "$v4" --discarded \
  --requests "$work/discarded.jsonl" --answers "$work/discarded/answers.jsonl"
```

This binds host data to the capture. The Lean step checks the register trace.

## Existing evidence from a separate producer

For a retained evidence directory and independently saved index digest, use
the original checkout's `scripts/check_perseverance_frames.py` through this
wrapper. Instructions to generate that directory live in the external
checkout's `docs/FRAME_VERIFICATION.md`. No retained archive is bundled.

```sh
python3 -IB tests/lean_assigned.py --source "$v4" --evidence "$evidence" \
  --expect-sha256 "$pin" --save "$work/retained"
```

Add `--discarded` for V2 recovered attempts and choose a new output directory.
The wrapper exports the original assigned requests and checks the C registers
against the retained trace. Both input modes compare the C reference and
optimized engines row for row and run [lean_assigned.lean](lean_assigned.lean).

The kernel-checked theorem `CAssigned.accepted_frame` characterizes acceptance
of the decoded witness. Every adjacent register pair must satisfy
`CairoVM.Execution.Base.Transition` over the same memory, and only the final
row may reach the stop address. `CAssigned.unique_frame` proves that a second
accepted transcript on the same inputs has exactly the same rows and length.
`CAssigned.dispatch_edge` and `CAssigned.dispatch_run` connect these rows to
the ordinary Lean dispatcher with deduction enabled. For any budget below the
transcript length it runs out of fuel. With enough fuel it returns the exact
terminal registers and the same store. The wrapper also exercises 17 controls
for incorrect cells, metadata, addresses and register sequences, including a
zero-step attempt with identical start and stop addresses.

The C implementation, JSON transport and origin of assigned cells remain
outside its scope.

## Comparing CPU time with Rust

```sh
make build/meter.so build/libcvm.so
cargo build --locked --release --manifest-path bench/rust/Cargo.toml --bin assigned
for kind in visible discarded; do
  python3 -IB bench/assigned_cpu.py "$work/$kind.jsonl" --samples 11 > "$work/$kind-times.json"
done
```

Each engine first records the entire trace. Every row, including the terminal
state, must match the other engine. The Rust peer also rejects any fill of
a memory hole or change in segment extent. It receives no successor rows.

Timed replays reuse loaded memory and decoded instructions. Native thread CPU
clocks start after register initialization and stop at the first ABI return.
Both implementations alternate traced and untraced order, check the terminal
registers and step count after each run, and check all traced rows. Parsing,
setup, memory loading, hint execution, register reset, allocation of trace
buffers and equality checks are outside the timed region.

The output includes whole-window sample totals in nanoseconds and the ratio of
their medians. It separately reports sums of per-frame medians to show the
impact of outliers. This measures warm assigned execution only. An end-to-end
transaction workload includes considerably more work.

## Current dispatcher bridge

The PR baseline and the v4 dispatcher have different domains. For the
historical checkout, use `make check-lean`. In a separate checkout at
`476aef720e958770ad52decc80134d40c7382894` build
`CairoVM.Execution.Dispatch` with the pinned Lean toolchain and dependencies.
Keep that checkout separate from the PR. From `cairo-vm-c` run

```sh
here="$PWD"
python3 -B tests/lean_decode.py --source "$LEAN238"
(cd "$LEAN238" && lake env python3 -B "$here/tests/lean_axioms.py" --lean-bin lean --v4-only)
```

[The strict checker](lean_v4.lean) tests the fetched v4 classifier on every
step. Its two bridge lemmas show that a successful check implies agreement
with the v4 deducing dispatcher on that fixed store, including exact fuel
exhaustion and the terminal registers. This excludes generic opcodes.
The decoder comparison checked 4,718,592 encodings across the selected
offsets, including 33,245 generic rejections and 4,333 supported encodings.
The proof is about decoded assigned traces. It does not give a C source
refinement or establish how the preassigned memory was produced.

The historical axiom audit also covers [field division and entry gas](lean_division.lean).
It checks the six-bit arithmetic identity, a matrix invariant over the
Cairo prime field, the terminal quotient assuming a final gcd of ±1 and
two gas identities. This leaves termination, limb ranges, memory safety
and the mapping from the C program to the equations as separate obligations.
The batch tests compare internal signed digits with an independent scalar
recurrence in both the 30-bit and 62-bit configurations.
