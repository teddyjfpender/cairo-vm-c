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
git -C ../tstwo fetch origin refs/pull/69/head
git -C ../tstwo checkout c8534004cead90c43f9aee1a150c0fcbc355f5a1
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
The build plugin supplies that object directly to adaptCairo in the prover.
The verifier replays from compiled JSON using TStwo's separate TS interpreter.
The build embeds TStwo's AIR data without a Node runtime. Review the input
substitution in build.mjs before updating the pinned TStwo revision.

## Prover backend

This build pins [TStwo PR 69](https://github.com/teddyjfpender/tstwo/pull/69)
at c853400. Its browser API streams the public tree to level 20, retaining
about 64 MiB of digests. The worker creates a fresh prover for each run.

- **Auto** uses eligible WebGPU jobs with a 65,536-word or leaf threshold.
  Missing or known software adapters fall back to CPU and WASM SIMD.
- **Require WebGPU** allows software adapters and rejects missing devices,
  dispatch failures and proofs with zero GPU work. Read the tree and
  transform counts after proving. Software WebGPU can be slow.
- **WASM SIMD** sets the threshold above all supported jobs and checks
  that the WebGPU counters stay at zero.

GPU jobs cover eligible interpolation, extension and BLAKE2s commitment
trees. Cairo execution, public preprocessing, AIR, quotient and FRI
arithmetic, grinding and verification still run on the host. The page
runs a new worker for each proof. Test each mode sequentially after building.

```sh
MODE=simd python3 browser/smoke.py
MODE=gpu python3 browser/smoke.py
node browser/compare.mjs
```

On a headless Chromium test machine without hardware, set SWIFTSHADER=1
with MODE=gpu to request a software test adapter. This does not measure
physical GPU performance.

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
