Measured on 2026-12-26: Shared GitHub runner, AMD EPYC 9V45 96-Core Processor, Linux 7.0.0-1020-azure, core 3 of 4, load 1.65 at the start.

## The portable build

* C: cc (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0, `-O3 -flto=auto`
* Rust: rustc 1.100.0 (0ef1bc386 2026-11-09), `no extra flags`, fat LTO

**C ran these calls 0.81 to 11.04 times as fast as cairo-vm 4.0.0. C is slower on: Pedersen and Poseidon.** Each program differed from itself by at most 0.6%.

| Call | Cairo steps | C | cairo-vm | Times as fast | 95% interval | With Rust's set-up | Instructions, C | Instructions, cairo-vm | Noise |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Integer arithmetic | 20,654 | 222.4 µs | 2.46 ms | 11.04 | 10.96 to 11.17 | 11.22 | 4,238,969 | 31,136,956 | 0.3% |
| Dictionary | 11,627 | 167.8 µs | 1.22 ms | 7.30 | 7.24 to 7.34 | 7.44 | 3,186,298 | 15,738,972 | 0.6% |
| Token transfer | 327 | 15.8 µs | 95.6 µs | 6.07 | 6.03 to 6.09 | 7.04 | 270,523 | 1,642,727 | 0.6% |
| Pedersen and Poseidon | 3,077 | 4.46 ms | 3.58 ms | 0.81 | 0.78 to 0.82 | 0.82 | 77,432,253 | 40,980,527 | 0.5% |
| Signature check | 204 | 357.2 µs | 617.7 µs | 1.72 | 1.71 to 1.73 | 1.76 | 6,149,906 | 8,707,302 | 0.1% |

## The tuned build

* C: cc (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0, `-O3 -flto=auto -march=x86-64-v3 -madx -DCVM_USE_INT128`
* Rust: rustc 1.100.0 (0ef1bc386 2026-11-09), `-C target-cpu=x86-64-v3 -C target-feature=+adx`, fat LTO

**C ran these calls 2.07 to 11.43 times as fast as cairo-vm 4.0.0.** Each program differed from itself by at most 0.4%.

| Call | Cairo steps | C | cairo-vm | Times as fast | 95% interval | With Rust's set-up | Instructions, C | Instructions, cairo-vm | Noise |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Integer arithmetic | 20,654 | 192.6 µs | 2.20 ms | 11.43 | 11.34 to 11.54 | 11.64 | 4,076,392 | 29,287,984 | 0.1% |
| Dictionary | 11,627 | 155.8 µs | 1.03 ms | 6.61 | 6.59 to 6.66 | 6.75 | 3,207,141 | 14,751,730 | 0.3% |
| Token transfer | 327 | 8.8 µs | 92.1 µs | 10.50 | 10.45 to 10.57 | 12.08 | 135,824 | 1,471,367 | 0.4% |
| Pedersen and Poseidon | 3,077 | 1.73 ms | 3.62 ms | 2.07 | 2.02 to 2.09 | 2.08 | 25,460,363 | 34,853,278 | 0.2% |
| Signature check | 204 | 133.4 µs | 615.9 µs | 4.63 | 4.60 to 4.65 | 4.75 | 1,716,223 | 7,397,846 | 0.2% |
