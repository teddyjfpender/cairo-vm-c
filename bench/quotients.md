# Deducing a missing multiplier

The [driver](quotients.c) repeats 400 Cairo assertions in each VM run.
For a product `x = q * y`, it initializes `x` and `y` and leaves `q` empty.
The VM must deduce and write every quotient. These tests measure instruction
sequences in isolation. The proportion of such sequences in a block
determines their effect on block execution.

| Inputs | Portable CPU ns/step | Speedup | Native CPU ns/step | Speedup |
| --- | ---: | ---: | ---: | ---: |
| Same large divisor, previous output as numerator | 2594.15 → 162.53 | 15.75× | 1807.33 → 124.75 | 14.41× |
| Last two outputs used as the next numerator and divisor | 2859.62 → 245.05 | 11.81× | 2008.22 → 179.20 | 11.45× |
| Equal inputs, both 2^128 | 309.39 → 21.28 | 14.68× | 124.03 → 23.98 | 5.15× |
| Exact integer division, 1200 / 3 | 102.19 → 22.76 | 4.37× | 112.76 → 24.93 | 4.50× |
| Unrelated full-width inputs | 3015.88 → 2890.50 | 1.05× | 2036.58 → 1949.90 | 1.02× |

[Raw observations](results/quotients.json) come from 15 process pairs per
build on logical CPU 5 of a shared Xeon Platinum 8573C guest with GCC 14.2.
Each pair changes which side goes first. Times are medians of each side,
speedups are medians of the paired ratios. The unrelated inputs provide
a control for misses. Their native ratios ranged from 0.88× to 1.12×,
so treat the small median difference cautiously.

The process CPU clock includes resets, seeding the stack, dispatch and
execution. It excludes program preparation and checking the output vector.
Each process uses the checked interpreter for an untimed reference run,
compares all 400 results at the end, and samples one result per run into a
checksum. The two builds must agree on step counts and checksums. The
[Python differential tests](../tests/quick.py) independently compute
quotients with modular arithmetic and compare cuts at every step and stop.

## Scope and safety

The script builds both programs from `8ba38cf` and replaces only the five
files listed in the JSON under `overlay` with their versions at `8eee4fa`. This
isolates CPU execution from all other changes. The
driver uses the class loop without collecting a trace or counting holes.

The loop retains at most two pairs of field values in local storage.
Each lookup compares all four limbs. On a miss, it computes the inverse
of the divisor. When it also knows the inverse of the numerator, it can
save the inverse of the quotient as `y * (1/x)`. Only nonzero field
elements enter this path. Before the stack write, the VM checks the
quotient is canonical and verifies `q * y = x`. Any failed check leaves
the instruction for the checked path. The nonzero divisor makes the
solution unique. Zero divisors still go through the checked path.
No remembered data survives a return from the loop.

## Repeat on Linux

The commits are on the branch of pull request 20 and not on `main`. Get them first:

```sh
git fetch https://github.com/teddyjfpender/cairo-vm-c refs/pull/20/head
```

Run from the repository root. The native build uses x86-specific tuning
flags. Choose an available CPU.

```sh
mkdir -p build
python3 -IB bench/quotient_pairs.py --cpu 5 --pairs 15 > build/quotients.json
```
