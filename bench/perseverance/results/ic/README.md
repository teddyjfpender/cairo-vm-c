# Instruction estimates for the live workloads

The [diagnostic](../../../live_instructions.md) compares `145f5e06` with
`e8bcc2d9` under Clang 19.1.7, x86-64 and the same native flags. Each
workload ran once per library. Each probe build checked the original
object bytes, journal digest, frame count and step count. The CPU rows
include inlined helpers in `src/cpu.c`. The VM rows include the CPU and
the other 25 translation units. Both include discarded frames.

| Workload | Module | Before | After | Fewer instructions | Per step before | Per step after |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 100 blocks | CPU | 577,799,762 | 407,625,868 | 29.5% | 140.45 | 99.09 |
| 100 blocks | All VM code | 2,712,455,324 | 1,491,280,689 | 45.0% | 659.35 | 362.50 |
| 32 signed swaps | CPU | 120,436,048 | 82,850,888 | 31.2% | 147.90 | 101.75 |
| 32 signed swaps | All VM code | 246,586,451 | 154,917,031 | 37.2% | 302.83 | 190.25 |

The CPU estimate remains well above 15–25 instructions per Cairo step.
On the window, `ec.c` and `curve.c` together account for about 51% of
the new VM estimate. The largest reduction came from `natural.c`, down
from 580.6 million to 27.7 million. Some arithmetic moved into callers,
including `circuit.c`, whose count rose from 37.8 to 63.2 million.
On signed swaps the CPU still accounts for about 53% of VM instructions.

These are dynamic estimates from compiler assembly. The probes change the
code layout. Counts exclude assembler padding, external code, linker stubs
and instrumentation. Elapsed time, cycles and retired instructions are
different quantities. Use the paired benchmark for speed comparisons.
