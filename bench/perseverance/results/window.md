# Live CASM replay of 100 archived mainnet blocks

[Driver](../../contracts/window.py) · [Raw per-block evidence](window.json) ·
[Patricia updater adapter](../../contracts/window_roots.py) ·
[Negative controls](../../../tests/live_window.py)

On 26 December 2026, the median native execution time across mainnet
blocks 20,061,000 through 20,061,099 was **483.229 ms for C** and
**1,140.029 ms for Perseverance's cairo-vm**. The median of 5 paired
whole-window ratios was **2.36×**. C was faster in 496 of 500 block
pairs. These times cover execution between host callbacks. Node
throughput and end-to-end block processing remain unmeasured.

| Pass | First engine | C ms | Perseverance ms | Rust / C |
| ---: | --- | ---: | ---: | ---: |
| 1 | C | 610.423 | 1,229.420 | 2.014× |
| 2 | Rust | 469.698 | 1,130.206 | 2.406× |
| 3 | C | 419.362 | 1,026.424 | 2.448× |
| 4 | Rust | 499.600 | 1,140.029 | 2.282× |
| 5 | C | 483.229 | 1,140.437 | 2.360× |

Both processes were pinned to logical CPU 6 on an AMD EPYC 9V74 guest.
The builds used Clang 19.1.7 and rustc 1.94.0 with native code generation.
The raw report includes binary digests, block-level clock readings,
journal digests, cache counters and state checkpoints. Timing depends
on this machine and block mix. The earlier 5.73× result used assigned
memory, visible frames only and the stock Rust VM.

The [reuse-disabled control](window-off.json) reproduced all journal and
root digests on the same binaries. It took 604.844 ms in C and 1,405.009 ms
in the fork. This single pass checks semantics with caches disabled.
Use repeated interleaved samples to estimate the impact of reuse.

## What runs

Each pass starts two separate overlays at the captured parent. The
archive supplies signed transactions, block headers, delayed block
hashes, initial nonces, storage and class mappings, CASM images and
Sierra versions. The common Python host derives the top-level calls from
the envelopes and answers syscalls from the requesting engine's state.
The recorded traces, expected writes, step counts, hint outputs and
receipt gas quantities are excluded from the execution inputs. Fee
transfers use gas derived from that engine's live validation and execution.

Both VMs begin at fresh ABI stacks. Each executes its own instructions,
builtin deductions and CASM hints, including dictionary, modular circuit,
range-check and curve paths. The fork uses shared program data, direct
node hints and the same `run_until_pc` entry point as the
[serial comparison](../../rust/src/bin/live/blocks.rs). A fresh 64 KiB
Pedersen reuse budget per block gives 512 slots on this build. C clears
its 512-entry table each block, keeps read-only curve and Pedersen tables
and reuses reset VM arenas by class and builtin layout. The matched
budget applies to cross-call results only. C and Rust logged 4,989 and
5,339 misses respectively in each pass. C also counts final validation
lookups, so the hit counts have different denominators.

Nested frames come from actual syscall arguments. Constructor addresses
are derived from deployer, salt, class and calldata. Child failures restore
the enclosing journal, and an execution revert preserves nonce and fee
processing. The next transaction sees only that engine's committed state.

Each pass matched all 374 Invoke V3 transactions, including 95 reverts,
3,837 frames, 497 discarded frames, 4,113,856 instructions, 28,468 syscalls,
1,525 committed events and four constructor calls. The two logs compare
registers at syscall and return boundaries, requests, responses, allocated
host segments, ordered effects, frame results and panic data, gas, step
counts, builtin stops, memory hole counts and rollback positions. Each
engine separately checks the visible calls and committed effects against
the RPC record. The engines reconstruct the hidden bodies of failed
executions. The archive supplies their panic data and stack for comparison.
These checks cover observable boundaries. They do not establish equality
of every intermediate memory cell.

On pass one the common updater checks pinned sparse openings against
the parent root, including the execution reads and alias map. It consumes
equal live deltas once, derives the delayed block hash and new aliases,
and recomputes all 100 final roots. The last root is
`0x79aa40da8f9137d1225175322016328723d5b3dae2b584b9c107c491f45777c`.
The 374 intermediate before/after pairs are local checkpoints. Only the
block roots have independently recorded values. The class archive is
digest-pinned. This experiment does not rederive class commitments from
CASM images. Repeated passes must reproduce the journal and cache counts.

## What the clock and checks establish

Each clock sums per-frame thread CPU nanoseconds from the execution call
to the first stop. Each parent subtracts its complete syscall intervals,
including children. Each child contributes its own execution interval once.
Timers include builtin deduction and non-syscall hints. They exclude
preparation, cache creation or reset, VM installation, ABI seeding, host
policy and transport inside callbacks, final validation, state updates,
resource measurement after the stop, comparison and trie work. Small callback entry/exit costs and cache effects
can remain. The fork's additional hint evaluators are test code here. This
is a comparison of the two engines under this host, independent of full
Blockifier performance. Later samples alternate which VM runs first.

Both engines receive the signed L2 limit, block context and the same
pinned, public EC witness. The common host supplies only the syscalls in
this capture. It fails closed on unsupported requests, including an
insufficient entry or syscall budget. This workload checks the charges
for completed and reverted calls. It does not exercise gas exhaustion
during a syscall or implement the full set of admission, resource-limit
and post-execution rules. The [gas boundary tests](../../contracts/gas.py)
separately exercise syscall exhaustion on transfers.

The host implements one shared version of the fee rules. Its errors
could affect both engines. The independent checks are the recorded RPC
resources, fee transfers and state commitments. No claim is made about
historical witness identity, header finality, refinement or suitability
for consensus. Inputs must be trusted, local and immutable.

## Gas before the fee transfer

For each engine, after validation and execution or rollback, the host
compares pending writes with the transaction's parent state. It counts
each net storage change once, plus the payer's low STRK balance slot if
absent. It counts contract headers for the sender nonce, changed storage
owners and deployments, excluding the STRK header. The sequencer credit
and STRK header are amortized across the block. Only actual zero-to-nonzero
changes before the transfer incur the allocation charge. These rules follow
Blockifier's storage and header counting, DA length,
resource conversion and versioned allocation price.

For the pinned Invoke V3, all-resource, BLOB profile, each contract
header and storage update occupies two words. Each deployment adds one
word for the class hash. Each word costs 32 data gas, and each fresh key
adds 32 more. With no L1 handlers or outbound message syscalls and
computation and archival data priced in L2, L1 gas is zero. The host
rejects unsupported profiles. It compares all three derived fields with the
receipt and trace only after executing the transfer. All 374 vectors
matched, totaling 0 L1 gas, 155,968 L1 data gas and 1,745,175,571 L2 gas.
The result includes a digest of the ordered vectors used for pricing.

### Deriving L2 gas

[Pricing code](../../contracts/window_gas.py) follows the pinned
receipt calculation. It uses only validation and execution
to set the transfer amount. Their call trees used Cairo steps in 324
transactions, Sierra gas in 49 and both in one. Of the 95 reverted
invocations, 83 used steps and 12 used Sierra gas.

* **Sierra gas.** For eligible classes starting at Sierra 1.7,
  validation and execution use the smaller of the remaining signed L2
  amount and the phase cap. Each entry precharges 10,000.
  Syscalls debit the versioned price above the CASM base,
  including the linear constructor calldata cost. Root consumption includes
  nested Sierra calls. A CairoSteps frame uses the VM default budget and
  forces all its descendants into that mode. It returns its caller's
  post-syscall budget unchanged.
* **VM resources.** Each CairoSteps frame adds its CPU steps, memory
  holes, builtin instances and OS syscall work. The [C meter][meter]
  walks the completed write-once memory after the timer stops. It replays
  the exact step count without hints or deduction, verifies final registers
  and counts unique operand addresses. The fork uses its own runner's
  access tracking. Both apply the OS marks to the program, entry
  arguments and read-only segments. Builtin and wholly untouched segments
  contribute no holes. Each arena instance adds ten steps.
* **Reverts.** The revert receipt retains validation, actual
  execution VM steps and consumed Sierra gas. Execution events, state
  changes, VM holes, builtin and OS syscall resources are discarded.
* **Whole transaction.** Add the Invoke and KZG work including
  Poseidon hashing of the data segment. Round each weighted
  VM count up separately, take the maximum and convert to L2
  at 40,000 per rounded unit. Add Sierra consumption, 402,000 per fresh
  key and 5,120 per archival word. These words comprise calldata, the
  signature and surviving events, with event keys weighted twice.

As a separate postcondition, both engines reproduce all 3,340 visible
RPC call estimates, including fee transfers. Each estimate
covers a call subtree and its events. The estimates overlap and omit
transaction overhead. The host never sums them to determine a fee.

[meter]: ../../contracts/window_meter.c

## Reproduce

Use a CVM-216 checkout at `804f25e7be81934143bfda3439a732cf109b9023`
with its pinned sequencer submodule at `4e8183bccb0caf0691067b1e06ab185822268aab`.
Set `V4` to that checkout, `PERSEVERANCE` to the client at
`f358b43cd5554214ccc314d3e473b9a5781ae79b`, and `CPU` to an allowed logical CPU.
Run from `cairo-vm-c/` on Linux.

```sh
set -eu
out=$(mktemp -d)
vm="$PERSEVERANCE/third_party/vendor/registry/cairo-vm-4.0.0"
oracle="$V4/tools/oracle"
constants="$V4/upstream/sequencer/crates/blockifier/resources/blockifier_versioned_constants_0_14_4.json"
make CC=clang-19 CFLAGS="-O3 -march=native -DCVM_USE_INT128" all build/window-meter.so
cp -r bench/rust "$out/rust"
RUSTFLAGS="-Ctarget-cpu=native" CARGO_TARGET_DIR="$out/target" \
    cargo build --release --features perseverance,cairo-vm/pedersen-reuse \
    --config "patch.crates-io.cairo-vm.path='$vm'" \
    --manifest-path "$out/rust/Cargo.toml" --bin live
python3 -IB tests/live_window.py "$oracle/fixtures" --constants "$constants" --oracle "$oracle"
run_window() {
    python3 -IB bench/contracts/window.py "$oracle/fixtures" --constants "$constants" \
        --oracle "$oracle" --live "$out/target/release/live" --cpu "$CPU" "$@"
}
run_window --samples 5 --json "$out/matched.json"
run_window --samples 1 --no-reuse --json "$out/off.json"
```

Use `--oracle` for root checks. Omitting it produces an execution-only run.
The negative controls change returned gas, failure tag, step count, memory
holes, builtin stop, discarded write, rollback marker and syscall gas in the observed log.
They check the first divergent record, retry the first block with warm
arenas, and require a forged nonce to change the authenticated final root.
A two-load program checks the C meter on repeated indirect accesses,
initialized but unaccessed words, OS marks and invalid replay inputs.
Gas controls cover six pre-transfer state changes, step and hole rounding,
builtin costs, syscall prices, events and rollback. They reject an
unsupported DA mode, an unexpected message, a forged call estimate
and matching forgeries of receipt and trace for all three gas fields.
The L2 forgery is tested in both VM and Sierra modes. For each forgery
the entire transaction log through payment must remain identical to the
clean run before the postcondition rejects it.
