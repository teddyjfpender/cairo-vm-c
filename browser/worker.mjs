import { execute } from './vm.mjs';
import {
  createCairoProver,
  enableParallelKernels,
  checkCairoExecution,
  enableProverKernels,
} from 'tstwo/cairo/browser';
const encode = (value) => new TextEncoder().encode(JSON.stringify(value));
const digest = async (data) =>
  Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', data)), (b) =>
    b.toString(16).padStart(2, '0'),
  ).join('');
const get = async (name) => (await fetch(name)).json();
let prover, module;
onmessage = async ({ data: { name, mode } }) => {
  try {
    const start = performance.now();
    const log = (msg) => postMessage({ msg, ms: Math.round(performance.now() - start) });
    if (!module) {
      module = await WebAssembly.compileStreaming(fetch('cairo.wasm'));
      let parallel = false;
      if (
        self.crossOriginIsolated &&
        navigator.hardwareConcurrency >= 2 &&
        self.location.protocol !== 'blob:'
      ) {
        const count = 2 ** Math.min(3, Math.floor(Math.log2(navigator.hardwareConcurrency)));
        try {
          await enableParallelKernels(
            new Uint8Array(await (await fetch('threads.wasm')).arrayBuffer()),
            'lane.js',
            count,
          );
          parallel = true;
          log('SIMD lanes · ' + count);
        } catch (error) {
          log('SIMD pool unavailable · ' + error.message);
        }
      }
      if (!parallel)
        enableProverKernels(new Uint8Array(await (await fetch('stwo.wasm')).arrayBuffer()));
    }
    const cases = await get('cases.json');
    const x = cases.find((x) => x.name === name);
    const expected = (await get('proofs.json'))[name];
    const before = performance.now();
    const vm = execute(module, x.program);
    const elapsed = performance.now() - before;
    if ((await digest(encode(vm))) !== x.vm) throw Error('VM mismatch');
    log(
      'VM matched Rust · ' + vm.relocatable_trace.length + ' rows · ' + elapsed.toFixed(1) + ' ms',
    );
    const required = mode === 'gpu';
    const warm = !!prover;
    prover ??= await createCairoProver(false, {
      frontier: new Uint8Array(await (await fetch('frontier.bin')).arrayBuffer()),
      required,
      threshold: mode === 'simd' ? Number.MAX_SAFE_INTEGER : 65536,
    });
    log((warm ? 'Reusing public data · ' : 'Preparing public columns · ') + mode);
    const previous = { ...prover.stats };
    const { json, bincode, stark } = await prover.prove(vm, { progress: log });
    for (const k of ['scan', 'air', 'quotient', 'fold'])
      log(k + ' GPU jobs · ' + (prover.stats[k] - previous[k]));
    log(
      'GPU readback · ' +
        ((prover.stats.readBytes - previous.readBytes) / 1048576).toFixed(1) +
        ' MiB · buffers · ' +
        (prover.stats.bufferBytes / 1048576).toFixed(1) +
        ' MiB',
    );
    const trees = prover.stats.trees - previous.trees;
    const transforms = prover.stats.transforms - previous.transforms;
    const failures = prover.stats.failures - previous.failures;
    log('WebGPU · ' + trees + ' trees · ' + transforms + ' transforms · ' + failures + ' failures');
    if (required && ((!trees && !transforms) || failures)) throw Error('WebGPU dispatch required');
    if (mode === 'simd' && (trees || transforms)) throw Error('Unexpected WebGPU dispatch');
    if (!trees && !transforms) log('WASM SIMD · CPU proving');
    const hash = await digest(bincode);
    if (hash !== expected.sha256 || bincode.length !== expected.bytes)
      throw Error('Proof mismatch ' + hash);
    log('Proof matched Rust · ' + bincode.length + ' bytes · ' + hash);
    checkCairoExecution(encode(x.program), json, {
      powBits: 8,
      queries: 18,
      pedersen: ['pedersen', 'all_builtins'].includes(name),
    });
    log('Verified · inner Stwo proof ' + stark.length + ' bytes');
    postMessage({ bincode });
  } catch (e) {
    postMessage({ error: e.stack || String(e) });
  }
};
