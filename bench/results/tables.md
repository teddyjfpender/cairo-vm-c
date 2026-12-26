# Results from the archived samples

Run `python3 -B bench/release.py` from `cairo-vm-c/` to regenerate this file.
See [the measurement notes](README.md) for the timing and cache boundaries.

## Distinct payment pairs

| Build | Workload | Unit | C p50 | C p95 | Rust p50 | Speedup |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| portable | OpenZeppelin | us/pay | 73.302 | 99.832 | 190.156 | 2.62× |
| portable | OpenZeppelin with selector | us/pay | 55.770 | 68.225 | 190.156 | 3.46× |
| portable | STRK | us/pay | 85.301 | 118.009 | 238.977 | 2.79× |
| portable | STRK with selector | us/pay | 68.316 | 85.180 | 238.977 | 3.66× |
| strict | OpenZeppelin | us/pay | 176.148 | 235.463 | 320.438 | 1.86× |
| strict | OpenZeppelin with selector | us/pay | 126.690 | 224.633 | 320.438 | 2.49× |
| strict | STRK | us/pay | 144.372 | 167.644 | 273.919 | 1.86× |
| strict | STRK with selector | us/pay | 111.355 | 133.913 | 273.919 | 2.42× |
| native | OpenZeppelin | us/pay | 58.275 | 89.844 | 186.797 | 3.23× |
| native | OpenZeppelin with selector | us/pay | 46.559 | 61.549 | 186.797 | 3.98× |
| native | STRK | us/pay | 63.369 | 104.101 | 200.847 | 3.13× |
| native | STRK with selector | us/pay | 45.083 | 59.475 | 200.847 | 4.33× |

## Thirty-two serial two-hop trades across eight routes

| Build | Workload | Unit | C p50 | C p95 | Rust p50 | Speedup |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| portable | No shared results | ms | 102.950 | 166.516 | 281.042 | 2.75× |
| portable | Empty pair cache | ms | 46.101 | 79.211 | 281.042 | 6.19× |
| portable | Empty pair and component caches | ms | 39.924 | 44.673 | 281.042 | 6.89× |
| strict | No shared results | ms | 128.265 | 146.698 | 250.917 | 1.97× |
| strict | Empty pair cache | ms | 50.493 | 57.841 | 250.917 | 5.01× |
| strict | Empty pair and component caches | ms | 43.084 | 54.544 | 250.917 | 5.89× |
| native | No shared results | ms | 59.120 | 117.062 | 179.828 | 3.06× |
| native | Empty pair cache | ms | 28.007 | 65.661 | 179.828 | 6.61× |
| native | Empty pair and component caches | ms | 27.255 | 60.821 | 179.828 | 6.61× |
| pgo-c89 | No shared results | ms | 102.382 | 112.348 | 181.332 | 1.80× |
| pgo-c89 | Empty pair cache | ms | 41.108 | 45.832 | 181.332 | 4.44× |
| pgo-c89 | Empty pair and component caches | ms | 33.885 | 37.874 | 181.332 | 5.33× |
| pgo-wide | No shared results | ms | 49.510 | 63.841 | 148.417 | 2.99× |
| pgo-wide | Empty pair cache | ms | 23.884 | 26.516 | 148.417 | 6.24× |
| pgo-wide | Empty pair and component caches | ms | 21.217 | 29.835 | 148.417 | 7.20× |

## Frequency of meeting the trade goals

Each row uses 20 paired eight-route samples with both caches cleared inside
the timer. The final column assumes a uniform reduction in C elapsed time
with all Rust timings fixed. The threshold is a 10× median paired ratio.

| Build | Faster than Rust | Under 35 ms | At least 10× | Further C time reduction |
| --- | ---: | ---: | ---: | ---: |
| portable | 20 | 3 | 0 | 31.1% |
| strict | 20 | 0 | 0 | 41.1% |
| native | 20 | 14 | 0 | 33.9% |
| pgo-c89 | 20 | 11 | 0 | 46.7% |
| pgo-wide | 20 | 19 | 0 | 28.0% |

## Other workloads in the portable build

| Build | Workload | Unit | C p50 | C p95 | Rust p50 | Speedup |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| portable | Fused additions | ns/step | 16.914 | 23.651 | 118.928 | 6.94× |
| portable | Fibonacci | ns/step | 29.971 | 39.290 | 164.061 | 5.63× |
| portable | Multiplication | ns/step | 97.596 | 110.659 | 183.117 | 1.87× |
| portable | Compiled recurrence | ns/step | 30.708 | 53.550 | 121.865 | 4.06× |
| portable | Signed Argent sequence | ms | 1.206 | 1.440 | 1.940 | 1.61× |
| portable | Trades via account | ms | 27.453 | 41.294 | 190.154 | 7.17× |
| portable | 64 alternating trades | ms | 73.496 | 94.422 | 552.899 | 7.69× |
| portable | Assigned visible frames | CPU ms | 50.763 | 59.428 | 404.824 | 7.97× |
| portable | Assigned visible frames with trace | CPU ms | 50.365 | 58.594 | 425.794 | 8.45× |
| portable | Assigned discarded frames | CPU ms | 9.037 | 10.571 | 64.422 | 7.13× |
| portable | Assigned discarded frames with trace | CPU ms | 9.116 | 10.808 | 67.476 | 7.40× |
