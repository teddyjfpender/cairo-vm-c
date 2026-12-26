# Serial execution by block size

Times pool two opposite workload orders and show median milliseconds on one core. Speedups are median paired wall-time ratios. Rust excludes image installation. The last column counts samples at or above 10×.

| Mix | Tx | Steps | Prior C | C | Rust | Rust with load | Prior/C | Rust/C | 10× hits |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| payments | 8 | 3,120 | 0.438 | 0.333 | 2.051 | 2.826 | 1.24× | 5.99× | 0/18 |
| payments | 32 | 12,480 | 1.577 | 1.219 | 8.394 | 11.273 | 1.31× | 7.08× | 0/18 |
| payments | 128 | 49,920 | 5.762 | 4.750 | 38.810 | 52.565 | 1.20× | 7.18× | 1/18 |
| mixed | 8 | 51,472 | 4.329 | 4.212 | 16.496 | 26.119 | 1.14× | 4.07× | 1/18 |
| mixed | 32 | 205,888 | 19.123 | 17.426 | 78.213 | 124.124 | 1.15× | 4.48× | 0/18 |
| mixed | 128 | 787,936 | 46.887 | 39.665 | 304.731 | 484.734 | 1.15× | 7.68× | 2/18 |
| swaps | 8 | 196,528 | 17.903 | 15.246 | 69.112 | 112.514 | 1.14× | 4.33× | 1/18 |
| swaps | 32 | 750,496 | 36.715 | 35.895 | 243.570 | 416.235 | 1.09× | 7.45× | 1/18 |
| swaps | 128 | 3,011,320 | 100.574 | 88.685 | 823.585 | 1356.537 | 1.11× | 9.89× | 8/18 |
| hot | 8 | 186,771 | 8.360 | 7.231 | 58.376 | 95.084 | 1.14× | 8.04× | 0/18 |
| hot | 32 | 760,567 | 30.563 | 30.597 | 265.406 | 457.630 | 1.10× | 9.45× | 6/18 |
| hot | 128 | 3,067,482 | 81.681 | 69.728 | 803.308 | 1327.521 | 1.15× | 11.19× | 14/18 |
| account | 8 | 206,720 | 17.211 | 15.999 | 67.458 | 102.662 | 1.13× | 4.09× | 1/18 |
| account | 32 | 791,264 | 39.329 | 38.370 | 277.120 | 442.142 | 1.07× | 7.37× | 2/18 |
| account | 128 | 3,174,392 | 128.556 | 132.853 | 1010.016 | 1622.904 | 1.13× | 9.31× | 1/18 |
| double | 8 | 397,568 | 23.277 | 20.593 | 128.643 | 224.156 | 1.10× | 6.02× | 0/18 |
| double | 32 | 1,569,496 | 47.647 | 39.977 | 380.458 | 603.401 | 1.12× | 9.50× | 0/18 |
| double | 128 | 6,385,848 | 265.888 | 244.150 | 2239.994 | 3619.826 | 1.12× | 10.01× | 10/18 |

## Cost of increasing density

The same prepared ledger serves all sizes. A 128-transaction block contains 16 times as many transactions as the eight-transaction prefix. Costs use median block times.

| Mix | Step growth | C time growth | Rust time growth | C µs/tx at 8 | At 32 | At 128 | C ns/step at 128 |
|---|---:|---:|---:|---:|---:|---:|---:|
| payments | 16.00× | 14.28× | 18.93× | 41.6 | 38.1 | 37.1 | 95.2 |
| mixed | 15.31× | 9.42× | 18.47× | 526.5 | 544.6 | 309.9 | 50.3 |
| swaps | 15.32× | 5.82× | 11.92× | 1905.7 | 1121.7 | 692.8 | 29.5 |
| hot | 16.42× | 9.64× | 13.76× | 903.9 | 956.2 | 544.8 | 22.7 |
| account | 15.36× | 8.30× | 14.97× | 1999.9 | 1199.1 | 1037.9 | 41.9 |
| double | 16.06× | 11.86× | 17.41× | 2574.2 | 1249.3 | 1907.4 | 38.2 |

## Run-to-run sensitivity at 128 transactions

Each column uses all samples in that run. CPU ratios use process time. Wall ratios include time spent waiting for the shared host.

| Mix | C ms forward | C ms reverse | Prior/C forward | Prior/C reverse | Rust/C forward | Rust/C reverse | Rust/C CPU pooled |
|---|---:|---:|---:|---:|---:|---:|---:|
| payments | 3.448 | 5.431 | 1.19× | 1.25× | 7.04× | 7.60× | 7.27× |
| mixed | 39.946 | 39.545 | 1.11× | 1.21× | 7.50× | 7.84× | 7.71× |
| swaps | 71.808 | 115.522 | 1.10× | 1.13× | 10.31× | 9.86× | 9.92× |
| hot | 68.914 | 71.322 | 1.15× | 1.17× | 11.43× | 10.95× | 11.23× |
| account | 75.789 | 136.371 | 1.14× | 1.13× | 9.57× | 9.16× | 9.35× |
| double | 144.587 | 250.022 | 1.15× | 1.10× | 10.29× | 9.82× | 10.06× |

## Work per 128-transaction block

| Mix | Calls | Syscalls | Writes | Distinct slots written | Events | Pair hits | Pair misses |
|---|---:|---:|---:|---:|---:|---:|---:|
| payments | 128 | 1,280 | 512 | 256 | 128 | 896 | 128 |
| mixed | 704 | 5,648 | 1,792 | 491 | 352 | 5,539 | 509 |
| swaps | 2,432 | 18,704 | 5,632 | 683 | 1,024 | 20,515 | 509 |
| hot | 2,432 | 18,698 | 5,632 | 536 | 1,024 | 20,824 | 188 |
| account | 2,560 | 19,472 | 5,632 | 683 | 1,024 | 20,515 | 509 |
| double | 4,992 | 38,688 | 11,264 | 1,195 | 2,048 | 41,523 | 525 |

## Cross-frame sharing at 32 transactions

Both C paths use the immutable table. Plain disables cross-frame result sharing. Fresh begins each block with empty pair and component caches. Times are milliseconds.

| Mix | Prior plain | Plain | Prior/plain | Fresh | Plain/fresh | Rust/plain | Rust/fresh |
|---|---:|---:|---:|---:|---:|---:|---:|
| payments | 4.406 | 3.063 | 1.44× | 1.594 | 1.95× | 3.95× | 7.59× |
| mixed | 40.713 | 35.422 | 1.18× | 25.795 | 1.34× | 3.24× | 4.32× |
| swaps | 68.941 | 57.796 | 1.19× | 22.601 | 2.54× | 3.21× | 8.16× |
| double | 204.477 | 171.437 | 1.19× | 64.769 | 2.64× | 3.27× | 9.09× |

## Callgrind work counts

The probe counts guest instructions between entering and leaving the C transaction loop. Per-step counts divide by executed Cairo instructions.

| Mix | Tx | Prior Ir | Current Ir | Change | Prior Ir/step | Current Ir/step |
|---|---:|---:|---:|---:|---:|---:|
| payments | 128 | 39,942,346 | 32,431,134 | -18.8% | 800.1 | 649.7 |
| double | 32 | 506,198,972 | 439,037,434 | -13.3% | 322.5 | 279.7 |

## Original 32-trade input

The original driver uses compact addresses and crosses into C for every transaction. It took 38.42 ms with both caches cleared per batch and 93.92 ms without sharing. Rust took 286.65 ms. The paired speedup with fresh caches was 7.29×. 0 of 10 C samples finished under 35 ms.

## Archived CPU replay by observed work

The four equal-sized groups rank the 100 blocks by visible steps. The final row covers only discarded frames. The visible and discarded transaction sets overlap. Times are milliseconds of warm CPU replay summed across each group, then median across samples.

| Frames | Blocks | Invokes | Steps per block | Total steps | C | Rust | Rust/C |
|---|---:|---:|---:|---:|---:|---:|---:|
| Visible Q1 | 25 | 25 | 1,718–1,718 | 42,950 | 0.91 | 5.67 | 6.25× |
| Visible Q2 | 25 | 45 | 1,718–7,834 | 117,810 | 2.56 | 14.78 | 5.77× |
| Visible Q3 | 25 | 91 | 7,834–47,545 | 572,866 | 11.29 | 74.29 | 6.58× |
| Visible Q4 | 25 | 213 | 52,127–309,326 | 2,895,437 | 64.97 | 361.22 | 5.56× |
| All visible | 100 | 374 | 1,718–309,326 | 3,629,063 | 79.47 | 455.64 | 5.73× |
| Discarded | 19 | 95 | 1,294–76,001 | 484,793 | 7.04 | 52.65 | 7.47× |
