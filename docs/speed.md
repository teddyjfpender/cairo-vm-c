# Speed

![Times as fast as cairo-vm 4.0.0](images/speed.svg)

`make bench` compares the C VM with the Rust VM `cairo-vm` 4.0.0 on five contract calls. Everybody can
repeat it. [The measurement guide](../bench/MEASURING.md) explains it and
[the stored result](../bench/public/results/github-runner.md) has every number.

| Build | Speed of C, with Rust as 1 | Slower on |
| --- | --- | --- |
| Portable: strict C89, `-O3 -flto=auto` | 0.65 to 9.57 | Pedersen and Poseidon |
| Tuned for x86-64-v3, with 128-bit integers | 1.61 to 9.84 | nothing in this list |

Plain `make` uses `-O3` alone. To get what was measured, compile the C files together with your own:
`cc -O3 -flto=auto -Icairo-vm-c/include my_program.c cairo-vm-c/src/*.c`, and add
`-march=x86-64-v3 -madx -DCVM_USE_INT128` for the second row. Create the engine with `CVM_ENGINE_TABLES`,
as Rust's `Engine::new` does.

It ran on a shared GitHub machine, so on yours the ratios differ. They are for the call alone: a node
also reads its state, computes hashes of the trie and stores blocks, which this library does not touch. The Rust crate builds with 128-bit integers but without
flags for a certain CPU. That build was not measured.

The goal was ten times the speed on equal work, with correctness checked first. It is not reached.

## Against a tuned Rust VM

These earlier measurements compare with the VM of Perseverance, a Starknet node. It is not public, so
you can read the results but not repeat them. They ran the VM core with an earlier host, not
`cvm_worker_call`. A CPU replay with supplied witnesses, a contract entry from calldata, and a
complete signed transaction are different measurements.

The [latest paired comparison](../bench/perseverance/results/loop.md)
reached **2.93×** over the tuned Perseverance VM on 100 archived mainnet
blocks and **3.89×** on 32 signed two-hop Ekubo swaps. The corresponding
baseline ratios in the same experiment were 2.35× and 2.77×. The host
was busy and only the first full before/after batch is included.
The [instruction estimates](../bench/perseverance/results/ic/README.md)
show 29.5% and 31.2% fewer CPU-loop instructions respectively.

Both VMs executed the original mainnet CASM and matched the 374 fee
vectors, 95 reverts and 100 final state roots under the shared test host.
Installation, syscall callbacks, final validation, resource measurement
after execution and trie updates sit outside those clocks.

For synthetic blocks with 512 cross-call Pedersen slots per engine, C
reached 4.27× on 128 payments and 7.99× on 128 rotating two-hop swaps.
The [signed workload](../bench/contracts/signed_swaps.md) runs actual
OpenZeppelin account validation before each swap. An earlier 32-trader measurement
at `145f5e06` reached 3.62×.

[Timings of the main loop](../bench/perseverance/results/loop.md) ·
[Live mainnet checks](../bench/perseverance/results/window.md) ·
[Ekubo and payments](../bench/perseverance/results/blocks/README.md) ·
[All block samples](../bench/perseverance/results/blocks/tables.md) ·
[Curves, hashes and the method](../bench/perseverance/README.md)

## Older results

[Earlier stock Rust comparison](../bench/results/blocks/README.md) ·
[Historical scaling tables](../bench/results/blocks/tables.md) ·
[Earlier measurements](../bench/results/README.md) · [Validation](../bench/results/validation.md)

## The other benchmarks

See [the measurement guide](../bench/MEASURING.md) for the single-CPU suite,
full and load-excluded timings, cache policies, native flags, optional
profiles and corpus checks. For the Lean checks, first run
`git submodule update --init --recursive` and `lake exe cache get` in the
checkout of cairo-vm-lean.
