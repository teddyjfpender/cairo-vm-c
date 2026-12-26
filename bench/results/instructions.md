# Instructions per Cairo step

Callgrind 3.24.0, GCC 14.2.0, x86-64, `-O3` with the default C89 flags.
The VM source is pinned to cfe1786.
See [the reproduction commands](../MEASURING.md#host-instructions-per-cairo-step).
The counts are instrumented user-space estimates. Hardware performance
counters were unavailable on the test host.

| CPU program | Reference | Predecoded | Generated |
| --- | ---: | ---: | ---: |
| Addition | 1002.12 | 14.14 | 15.14 |
| Fibonacci | 1008.03 | 90.23 | 92.57 |
| Multiplication | 1466.80 | 551.92 | 554.29 |
| Compiled recurrence | 1014.66 | 209.32 | 175.07 |

Only the repeated addition workload met the 15–25 instruction target.
The predecoded path can append a whole sequence of additions after
checking that the destination region is fresh, the step is invariant
and the running sum fits in one word. The benchmark retains every
execution cell. Multiplication still uses full field operations.

| Five archived entries together | Ir | Ir per Cairo step |
| --- | ---: | ---: |
| Assigned memory | 1,120,620 | 123.29 |
| CPU deduction | 1,924,668 | 211.76 |
| Full isolated entry | 12,109,451 | 1,332.32 |

There are 9,089 Cairo steps in each row, including 7,755 in the swap
entry. The full entry includes input loading into a prepared instance,
hints, builtin computation, syscall handling and final checks. It uses
no shared result cache. Optimizing the CPU loop alone will leave most
of the counted instructions in this particular set of calls. Counts
from different binaries and workloads are not estimates of elapsed time.

Raw [CPU counts](cpu-ir.json) and [entry counts](archived-ir.json).
The SHA-256 digests of the non-LTO drivers follow.

| Driver | SHA-256 |
| --- | --- |
| speed | `4e3ddd71f974a450ab131c94312a57f106bdadb1d0f441abc532b249b1e05777` |
| real | `cef7e4b7642d19fb7bcb2096d57092207310089b888ed3e59592d91e9c96c513` |
