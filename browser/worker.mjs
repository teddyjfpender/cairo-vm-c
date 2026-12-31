import { execute } from './vm.mjs';
import { createCairoProver, checkCairoExecution, enableProverKernels } from 'tstwo/cairo/browser';
const encode = value => new TextEncoder().encode(JSON.stringify(value));
const digest = async (data) =>
  Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', data)), b => b.toString(16).padStart(2, '0')).join('');
const get = async (name) => (await fetch(name)).json();
onmessage = async ({ data: {name, mode} }) => {
  let prover;
  try {
    const start = performance.now();
    const log = (msg) => postMessage({ msg, ms: Math.round(performance.now() - start) });
    const module = await WebAssembly.compileStreaming(fetch('cairo.wasm'));
    enableProverKernels(new Uint8Array(await (await fetch('stwo.wasm')).arrayBuffer()));
    const cases = await get('cases.json');
    const x = cases.find((x) => x.name === name);
    const expected = (await get('proofs.json'))[name];
    const before = performance.now();
    const vm = execute(module, x.program);
    const elapsed = performance.now() - before;
    if ((await digest(encode(vm))) !== x.vm) throw Error('VM mismatch');
    log('VM matched Rust · ' + vm.relocatable_trace.length + ' rows · ' + elapsed.toFixed(1) + ' ms');
    const required = mode === 'gpu';
    prover = await createCairoProver(false, {
      required, threshold: mode === 'simd' ? Number.MAX_SAFE_INTEGER : 65536,
    });
    log('Preparing public columns · ' + mode);
    const { json, bincode, stark } = await prover.prove(vm, { progress: log });
    const {trees, transforms, failures} = prover.stats;
    log('WebGPU · ' + trees + ' trees · ' + transforms + ' transforms · ' + failures + ' failures');
    if (required && (!trees && !transforms || failures)) throw Error('WebGPU dispatch required');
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
  } finally {
    prover?.close();
  }
};
