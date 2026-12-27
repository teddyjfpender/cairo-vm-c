Measured on 2026-12-27: Shared GitHub runner, Intel(R) Xeon(R) Platinum 8370C CPU @ 2.80GHz, Linux 7.0.0-1020-azure, core 3 of 4, load 1.44 at the start.

## The portable build

* C: cc (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0, `-O3 -flto=auto`
* Rust: rustc 1.100.0 (0ef1bc386 2026-11-09), `no extra flags`, fat LTO

**C ran these calls 0.65 to 9.57 times as fast as cairo-vm 4.0.0. C is slower on: Pedersen and Poseidon.** Each program differed from itself by at most 0.8%.

| Call | Cairo steps | C | cairo-vm | Times as fast | 95% interval | With Rust's set-up | Instructions, C | Instructions, cairo-vm | Noise |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Integer arithmetic | 20,654 | 296.2 µs | 2.84 ms | 9.57 | 9.55 to 9.62 | 9.76 | 4,375,057 | 31,139,488 | 0.1% |
| Dictionary | 11,627 | 212.9 µs | 1.40 ms | 6.58 | 6.57 to 6.61 | 6.74 | 3,072,603 | 15,739,195 | 0.8% |
| Token transfer | 327 | 29.0 µs | 120.6 µs | 4.16 | 4.16 to 4.17 | 4.93 | 348,790 | 1,642,719 | 0.2% |
| Pedersen and Poseidon | 3,077 | 7.12 ms | 4.60 ms | 0.65 | 0.63 to 0.68 | 0.65 | 86,722,564 | 40,980,853 | 0.1% |
| Signature check | 204 | 540.0 µs | 808.9 µs | 1.50 | 1.50 to 1.50 | 1.54 | 6,594,188 | 8,452,570 | 0.1% |

## The tuned build

* C: cc (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0, `-O3 -flto=auto -march=x86-64-v3 -madx -DCVM_USE_INT128`
* Rust: rustc 1.100.0 (0ef1bc386 2026-11-09), `-C target-cpu=x86-64-v3 -C target-feature=+adx`, fat LTO

**C ran these calls 1.61 to 9.84 times as fast as cairo-vm 4.0.0.** Each program differed from itself by at most 0.4%.

| Call | Cairo steps | C | cairo-vm | Times as fast | 95% interval | With Rust's set-up | Instructions, C | Instructions, cairo-vm | Noise |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Integer arithmetic | 20,654 | 270.2 µs | 2.66 ms | 9.84 | 9.81 to 9.89 | 10.07 | 4,211,314 | 29,293,761 | 0.4% |
| Dictionary | 11,627 | 213.2 µs | 1.29 ms | 6.06 | 6.05 to 6.11 | 6.23 | 3,114,261 | 14,751,751 | 0.2% |
| Token transfer | 327 | 16.6 µs | 113.0 µs | 6.78 | 6.77 to 6.80 | 8.13 | 184,054 | 1,471,360 | 0.1% |
| Pedersen and Poseidon | 3,077 | 2.67 ms | 4.30 ms | 1.61 | 1.60 to 1.64 | 1.63 | 28,138,312 | 34,851,296 | 0.4% |
| Signature check | 204 | 190.0 µs | 790.3 µs | 4.16 | 4.14 to 4.17 | 4.28 | 1,824,745 | 7,185,224 | 0.1% |
