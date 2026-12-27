# Deploy and EvalCircuit

These measurements isolate two VM workloads. The impact on a whole block
depends on its number of deployments and the sizes of its circuits.

| Work per timed iteration | Base µs | Candidate µs | Paired speedup |
| --- | ---: | ---: | ---: |
| Deploy, 0 constructor arguments | 1116.49 | 48.63 | 23.05× |
| Deploy, 3 arguments | 1806.21 | 76.23 | 22.89× |
| Deploy, 16 arguments | 3985.55 | 168.78 | 24.57× |
| Modulus 17, 1 addition and 1 multiplication | 2.90 | 1.42 | 2.04× |
| Modulus 17, 32 additions and 32 multiplications | 77.75 | 33.97 | 2.30× |
| 384-bit modulus, 1 addition and 1 multiplication | 3.93 | 2.14 | 1.85× |
| 384-bit modulus, 32 additions and 32 multiplications | 109.00 | 46.40 | 2.35× |

[Raw samples](results/deploy_circuit.json) were taken on logical CPU 6 of
a shared Xeon Platinum 8573C guest with GCC 14.2. Each pair runs two fresh
processes on the same logical CPU, starting with the base in even-numbered
pairs (counting from zero) and the candidate in odd ones. Each time column
is a median. Speedup is the median of the within-pair ratios. Scheduling
noise is visible, especially in the wall times. All samples are included.

## What the drivers check

[Deploy](deploy.c) measures wall time per worker call, 30 calls per
process and 13 pairs per argument count. Both engines prepare the Pedersen
table, compile both classes and warm up once outside the timer. Only the
candidate uses that table inside the standard Deploy address calculation.
Each call runs the constructor. It checks the returned address against
the standalone address function, the child contract, call count, gas and
applied class write. The two sides must also agree on the address.

[EvalCircuit](circuit.c) uses thread CPU time and 11 pairs. Each process
runs all four cases in order. A case executes 32,768 circuits of two gates
or 1,024 circuits of 64 gates. Each iteration resets the VM, writes the
inputs and offsets of both chains, evaluates them, validates both builtin
segments, checks the stop pointers and samples the low word of the last
product. The checksums must agree. Allocation and reservation happen
outside the timer. In the JSON, the first number in a circuit name is
the modulus width in 64-bit words and the second counts gates per chain.

## Reproduce

Use Linux with x86-64-v3 and ADX, GCC, Python 3, Make, Git and tar.
Choose an allowed logical CPU. The default pair counts reproduce the
sampling plan. For a short check add `--pairs 1`.

The commits are on the branch of pull request 20 and not on `main`. Get them first:

```sh
git fetch https://github.com/teddyjfpender/cairo-vm-c refs/pull/20/head
```

```sh
mkdir -p build
python3 -IB bench/deploy_circuit_pairs.py --cpu 6 > build/deploy_circuit.json
```

The [script](deploy_circuit_pairs.py) extracts the sources of `8ba38cf`
into a temporary directory and builds both base drivers. It applies just
the library diff of `4e0b935` for Deploy, then adds `d544c05`, `36cb70f`
and `bb6bab2` for EvalCircuit. This reconstructs the measured sources without any other change. The circuit measurements predate the subsequent
single-subtraction optimization for canonical sums. All builds use
`-O3 -DCVM_USE_INT128 -march=x86-64-v3 -madx` and the baseline Makefile's
C89 warnings. The script reports medians in nanoseconds on standard
error and writes the raw pairs and checks to standard output.
