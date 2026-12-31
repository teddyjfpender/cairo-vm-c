# Cairo Zero in a browser

The standalone HTML runs the C interpreter and TStwo in one Web Worker. Open
`build/Cairo-Browser.html` locally in desktop Chromium, choose **All opcode
components**, then **Execute & prove**. The download is the full Cairo bincode.
No server or Rust runtime is needed. The same page can be served from
`build/web` over HTTPS or localhost.

## Reproduce from the repository root

Use Node 24, Python 3, make and a clean sibling TStwo checkout.

```sh
git clone https://github.com/teddyjfpender/tstwo ../tstwo
git -C ../tstwo fetch origin refs/pull/70/head
git -C ../tstwo checkout 7359ec1518e09a5840869ede466ff3da30ff6be1
python3 -m pip install ziglang==0.13.0 playwright
python3 -m playwright install chromium
npm ci --prefix browser
make browser-check
```

Set TSTWO to another checkout path or CHROMIUM to an installed executable.
`make wasm` builds just the VM with Python and Zig. `make browser` adds the
hybrid WebGPU and SIMD prover and bundles the UI. The kernel build writes under TStwo's
ignored kernels/target directory. Browser tests need several GB of free RAM.

## Integration

```js
import { execute } from './vm.mjs';
const module = await WebAssembly.compileStreaming(fetch('./cairo.wasm'));
const vm = execute(module, compiledCairoZeroJson);
```

The generated wasm32 copy widens C long words and the associated compiler
intrinsics to 64 bits. Native sources stay unchanged. Each execution owns a
fresh instance. The C bridge calls cvm_step, records the terminal row, checks
builtin stops and exports segmented memory. JS serializes this to VmOutput.
The browser prover accepts VmOutput directly.
The verifier replays from compiled JSON using TStwo's separate TS interpreter.
The build embeds TStwo's AIR data without a Node runtime. The build does not rewrite the interpreter.

## Prover backend

This build pins [TStwo #70](https://github.com/teddyjfpender/tstwo/pull/70)
at 7359ec1, stacked on [#69](https://github.com/teddyjfpender/tstwo/pull/69)
at 98e31be. The build generates a 4 MiB public commitment frontier. Both
the build and the prover check the public root. Keep the worker alive for
repeat proofs. Changing mode, stopping, selecting **Free memory**, an error
or 120 seconds idle terminates it. Scratch buffers may retain sensitive
data. Terminate the worker between trust domains.

To enable shared WASM SIMD, run `python3 browser/serve.py` from the repo
root after building and open http://127.0.0.1:8052/ in desktop Chromium.
The isolated origin supports 2, 4 or 8 lanes depending on available cores.
The standalone HTML uses one lane.

- **Auto** skips known software adapters. CPU fallback handles unsupported jobs.
- **Require WebGPU** accepts software adapters and fails on dispatch errors
  or no tree and transform work. The smoke test also requires positive
  counts for table scans, AIR, quotients and FRI folding.
- **WASM SIMD** disables GPU dispatch via the job threshold.

The GPU runs eligible interpolation, extension, commitment, table prefix
sums, lookup composition, grouped quotients and packed FRI. The CPU still
handles sparse fractions, other AIR, transcript and openings. The UI reports
per-proof dispatch counts and readback volume, plus allocated GPU buffer
capacity. All timings start in the worker and include VM execution through
proof digest comparison. Verification is reported separately.

```sh
ISOLATED=1 MODE=simd RUNS=3 python3 browser/smoke.py
ISOLATED=1 MODE=gpu RUNS=3 python3 browser/smoke.py
node browser/compare.mjs
```

Set `MAX_SECONDS=8` to fail the run if any proof misses the target. Compare
the first run with a cold baseline and subsequent runs with a warm baseline.
The test downloads and checks every proof, including the warm runs.

On a headless Chromium test machine without hardware, set SWIFTSHADER=1
with MODE=gpu to request a software test adapter. This does not measure
physical GPU performance.

## All-opcode measurements

Chromium on a shared EPYC 9V74 host reported nine logical processors.
All runs used 1,495 rows and the same Rust digest. These are individual
observations. Hardware, host load and browser scheduling affect the times.

| Mode | Cold seconds | Subsequent seconds |
| --- | ---: | --- |
| Prior offline SIMD, TStwo c853400 | 80.02 | 52.16, 45.47 in a separate reuse trial |
| Isolated eight-lane SIMD, 7359ec1 | 38.03 | 29.71, 27.28 |
| Required WebGPU, SwiftShader, 7359ec1 | 180.80 | unmeasured |

Cold latency improved 2.10×. The 8-second target is unmet. SwiftShader
was slower than the prior 91.81 s software run. The new run dispatched
55 transforms, 3 trees, 8 scans and 6 jobs each for AIR, quotients and
folding with zero failures. It read back 1,087.3 MiB and allocated 350 MiB
in the buffer pool. A real GPU benchmark and fewer transfers between
transforms, commitments and quotient evaluation remain necessary.

## Evidence and limits

The tests compare all nine serialized VM outputs to pinned Rust digests in
Node and Chromium. The end-to-end test downloads the all-opcode proof, checks
its length and SHA-256, then compares every byte of the full proof and inner
Stwo proof against the archived Rust JSON re-encoded by the TStwo codec.
For a fresh native run, first build TStwo's pinned driver with its cairo:setup
command, then run `sh browser/native.sh` here after browser-check. This invokes
direct, compares both binaries and runs the Rust verify-bin command.

This is an experimental interoperability target. Test parameters are 8 PoW
bits and 18 queries. Use trusted compiled Cairo Zero programs with the exact
all_cairo_stwo builtin list, start PC 0 and end PC 4. Only the segment allocation
hint is supported on executed paths. Limits are 65,536 words, rows and
execution cells each, 4,096 cells per builtin and 245 extra segments of 256
cells each. The UI exposes seven non-Pedersen programs because canonical
Pedersen preprocessing requires much more memory. No Cairo 1 runner, Starknet
host, arbitrary Python hints or production security claim is included.
