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
git -C ../tstwo checkout b034c828aea4c459acc919b18b56b6c9cbc27826
python3 -m pip install ziglang==0.13.0 playwright
python3 -m playwright install chromium
npm ci --prefix browser
make browser-check
```

Set TSTWO to another checkout path or CHROMIUM to an installed executable.
`make wasm` builds just the VM with Python and Zig. `make browser` adds the
SIMD prover and bundles the UI. The kernel build writes under TStwo's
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
A pinned source transform also embeds AIR data and handles browser Buffer
conversion. Review these transforms before updating the TStwo revision.

Large dense BLAKE2s commitments retain levels 0 through 19. Aligned subtrees
are hashed in batches and missing nodes regenerated at opening time. A log-25
tree retains about 32 MiB of hashes instead of 2 GiB, excluding temporary
buffers and source columns. TStwo checks the canonical preprocessing root.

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
