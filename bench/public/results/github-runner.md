Measured on 2026-12-27: Shared GitHub runner, AMD EPYC 7763 64-Core Processor, Linux 7.0.0-1020-azure, core 3 of 4, load 1.53 at the start.

## The portable build

* C: cc (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0, `-O3 -flto=auto`
* Rust: rustc 1.100.0 (0ef1bc386 2026-11-09), `no extra flags`, fat LTO

**C ran these calls 0.59 to 11.17 times as fast as cairo-vm 4.0.0. C is slower on: Pedersen and Poseidon.** Each program differed from itself by at most 0.6%.

| Call | Cairo steps | C | cairo-vm | Times as fast | 95% interval | With Rust's set-up | Instructions, C | Instructions, cairo-vm | Noise |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Integer arithmetic | 20,654 | 306.3 µs | 3.42 ms | 11.17 | 11.12 to 11.24 | 11.37 | 4,393,961 | 31,136,956 | 0.1% |
| Dictionary | 11,627 | 246.9 µs | 1.67 ms | 6.77 | 6.74 to 6.81 | 6.92 | 3,262,067 | 15,739,195 | 0.2% |
| Token transfer | 327 | 30.4 µs | 134.0 µs | 4.41 | 4.40 to 4.42 | 5.23 | 346,318 | 1,642,719 | 0.2% |
| Pedersen and Poseidon | 3,077 | 7.72 ms | 4.57 ms | 0.59 | 0.59 to 0.62 | 0.60 | 86,712,236 | 40,967,727 | 0.6% |
| Signature check | 204 | 584.2 µs | 826.8 µs | 1.42 | 1.41 to 1.42 | 1.46 | 6,591,630 | 8,452,606 | 0.2% |

## The tuned build

* C: cc (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0, `-O3 -flto=auto -march=x86-64-v3 -madx -DCVM_USE_INT128`
* Rust: rustc 1.100.0 (0ef1bc386 2026-11-09), `-C target-cpu=x86-64-v3 -C target-feature=+adx`, fat LTO

**C ran these calls 1.73 to 11.00 times as fast as cairo-vm 4.0.0.** Each program differed from itself by at most 0.5%.

| Call | Cairo steps | C | cairo-vm | Times as fast | 95% interval | With Rust's set-up | Instructions, C | Instructions, cairo-vm | Noise |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Integer arithmetic | 20,654 | 289.7 µs | 3.18 ms | 11.00 | 10.93 to 11.03 | 11.20 | 4,233,534 | 29,287,984 | 0.5% |
| Dictionary | 11,627 | 237.7 µs | 1.53 ms | 6.42 | 6.40 to 6.45 | 6.57 | 3,286,655 | 14,751,751 | 0.3% |
| Token transfer | 327 | 17.2 µs | 129.8 µs | 7.56 | 7.51 to 7.58 | 8.95 | 181,673 | 1,471,602 | 0.1% |
| Pedersen and Poseidon | 3,077 | 2.61 ms | 4.52 ms | 1.73 | 1.72 to 1.79 | 1.75 | 28,136,618 | 34,839,810 | 0.1% |
| Signature check | 204 | 193.2 µs | 827.5 µs | 4.29 | 4.26 to 4.32 | 4.42 | 1,822,773 | 7,185,236 | 0.4% |
