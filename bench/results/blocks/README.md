# How Cairo execution scales with block size

**Only the single-route 128-transaction block cleared 10× against Rust in
both workload orders.** The heaviest block, with an account executing two
two-hop swaps per transaction, reached 10.29× in the first run and 9.82×
in the second. Its pooled 10.01× is a borderline result. The new C engine
beat the prior C implementation in 95 of 108 paired samples
at 128 transactions.

[Full tables](tables.md) · [Reproduction](../../contracts/README.md#serial-block-scaling) ·
[Source revisions, binary and witness hashes](manifest.json)

## What to use as the benchmark

Use **eight routes** as the general swap comparison. It exercises 16 pools
and 24 tokens. Use **double** to stress nested calls and **hot** to quantify
what concentrating traffic on two pools buys. In each row below, each
transaction uses a different sender. The blocks share a fixed deployment
and initial balance snapshot. The transaction count varies independently
of the initial state size.

| 128 transactions | Cairo steps | C median | Prior C / C | Rust / C | ≥10× |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linked token payments | 49,920 | 4.750 ms | 1.20× | 7.18× | 1/18 |
| Three payments then one swap | 787,936 | 39.665 ms | 1.15× | 7.68× | 2/18 |
| Eight rotating two-hop routes | 3,011,320 | 88.685 ms | 1.11× | 9.89× | 8/18 |
| One repeated two-hop route | 3,067,482 | 69.728 ms | 1.15× | 11.19× | 14/18 |
| Account calling a two-hop route | 3,174,392 | 132.853 ms | 1.13× | 9.31× | 1/18 |
| Account calling two two-hop routes | 6,385,848 | 244.150 ms | 1.12× | 10.01× | 10/18 |

For the eight-route mix, stepping from 8 to 32 to 128 transactions raised
the paired speedup from **4.33× to 7.45× to 9.89×**. One reason is reuse
within the block. At eight transactions there were 389 misses among 1,344
Pedersen pair lookups. At 128 there were 509 misses among 21,024 lookups.
The single-route case had only 188 misses at 128 transactions. None of these
measurements carries a computed hash result across blocks.

At 32 transactions, disabling cross-frame result sharing reduced the
eight-route speedup to **3.21×** in the separate five-way comparison.
With sharing disabled, the new engine still ran 1.19× as fast as prior C
on that mix and 1.44× on payments. The original compact-address input
under its original per-transaction driver took **38.42 ms** with fresh
caches at **7.29×**. It missed the 35 ms goal in all ten samples. The
full-width, one-call driver recorded 35.895 ms on 32 eight-route swaps,
with eight of 18 samples below 35 ms. These inputs and drivers differ.

## What changed

- The field product splits high carries independently and splits the last
  correction across two columns. Three Lean identities cover the arithmetic
  of the change. The C tests also bound signed intermediates and compare
  products against unbounded integers.
- Signed 11-bit Pedersen windows trade about 2.77 MiB of immutable storage
  for fewer additions. The old 8-bit unsigned table used about 0.97 MiB.
  The new table is built in place. Preparation is outside the block clock.
  A frame can reuse a prefix on a cache miss. Range checks visit cells
  directly and dense builtin validation retains later computed outputs.
- Mutable VM segments share an allocation. The host seeds checked calldata
  and ABI cells in bulk, reads syscall spans in place and caches resolved
  entry points only after checking the complete address and selector.
  The journal saves prior values and presence, and rewind restores touched
  buckets. Rewind is excluded from both clocks. The VM still clears all
  previously used mutable memory.
- Untraced execution can copy a fresh stack prefix up to a hint, stop,
  budget or operand boundary. Traced execution checks the same program
  one instruction at a time.

[Callgrind](instructions.json) measured 18.8% less instruction work on
128 payments and 13.3% less on 32 double swaps. In the latter, the product
routine went from 51.80 to 39.92 million instructions, and the equation
routine from 80.85 to 46.41 million. The syscall routine alone rose from
3.48 to 3.57 million. Inlining changes symbol boundaries. The aggregate
counts of 650 and 280 instructions per step remain above the 15–25 target.
Callgrind counts repeated string operations and these estimates are
separate from the native wall measurements.

## How to read the results

The [first](scaling.json) and [reverse](confirm.json) sweeps each contain
nine samples per shape on logical CPU 8 of a shared Intel Xeon Platinum
8573C. Both C engines used GCC 14.2 with strict C89, `-O3`, LTO and no
native extensions. The independent peer used cairo-vm 4.0.0 and rustc
1.101.0 with release LTO. Both C revisions use the identical native block
driver. Each timing round rotates the three engines on one core. The
[sharing experiment](unshared.json) has five arms and ten rounds. Timing
peers wait for a release signal before preparing another case or serializing
receipts. No outlier was removed.

The tables show **median paired speedups**. Each ratio uses a Rust or
prior-C observation and the corresponding new-C observation from the same
round. A ratio of separately calculated medians can disagree, especially
on this machine. The 128-transaction double-swap median moved from 145 to
250 ms between runs. For account calls, the pooled C median was even higher
than the pooled prior-C median despite winning 16 of 18 pairs. Use the two
orders and the process-time column to assess stability. Avoid extrapolating
absolute throughput from these timings.

Each block starts with 128 seeded full-width wallets, 3,547 nonzero storage
slots, preloaded classes, reusable VM capacity and a prepared read-only
table. Within the clock, C clears the 1,024-pair and two 512-component
caches, then executes one native call. Rust runs all transactions in one
native loop. Both execute bytecode, builtins, hints, host calls, storage
changes, events and returns. The primary Rust clock subtracts per-frame
image installation. The inclusive column restores it. Deployment, input
encoding, state restoration, receipt comparison and IPC are outside both
clocks.

The contracts are pinned OpenZeppelin and Ekubo classes on a synthetic
ledger. The two account mixes exercise `__execute__` with synthetic
metadata. No signature validation, nonce and fee processing, block
construction, commitment calculation, SNOS or proof generation is timed.
These measurements describe one serial execution host. They do not predict
full Blockifier or Perseverance throughput.

## What the checks cover

- The untimed run compares **every receipt** against live Rust, including
  gas, per-call results, ordered writes and events. Both C revisions must
  match those receipt hashes. The state digest covers the final values of
  touched keys. Timed C repeats check all transaction counts, the final
  receipt, touched storage and cache counters. Rust checks final storage
  and the last receipt.
- For all six mixes at both 8 and 128 transactions, the independent Python
  host matched the receipt digest. Two more warmed native runs per mix and
  size made zero linked C heap calls. The failure test checks a transaction
  that writes before a bad dispatch, with a committed prefix and skipped
  suffix.
- Lean accepted **1,092 assigned frames and 1,249,456 steps** from the
  128-payment, eight-mixed, 32-swap and eight-double blocks. Both native C
  hosts matched the traced interpreter on terminal registers and memory.
  C replay reproduced each traced stream byte for byte. Rust agreed on
  all register rows. This establishes agreement on these witnesses.
  The hint and syscall implementations and C source remain outside the proof.
- The separate [visible](visible.json) and [discarded](discarded.json)
  data group reconstructed mainnet frames by height, preserving each raw
  timing sum. Visible frames from 374 invokes across 100 blocks reached
  **5.73×** on warm assigned CPU replay. The 25 blocks with the most
  visible steps reached **5.56×**. This replay starts with memory already
  supplied and excludes live builtins, hints and storage. It provides a
  separate check against the captured instruction mix.

Run `make check-results` to verify the recorded file digests, execution
shapes, cache controls, witness correspondence, sample counts and archive
sums, then regenerate and compare both sets of tables. Re-executing the
programs requires the pinned external classes and archives.
