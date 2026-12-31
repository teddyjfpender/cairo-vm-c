import { execute } from './vm.mjs';
import { proveCairoStandalone, checkCairoExecution } from 'tstwo/cairo/prove';
import { enableProverKernels } from 'tstwo/core/src/stark/accelerator';
const digest = async (data) =>
  Buffer.from(await crypto.subtle.digest('SHA-256', data)).toString('hex');
const get = async (name) => (await fetch(name)).json();
onmessage = async ({ data: name }) => {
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
    if ((await digest(Buffer.from(JSON.stringify(vm)))) !== x.vm) throw Error('VM mismatch');
    log('VM matched Rust · ' + vm.relocatable_trace.length + ' rows · ' + elapsed.toFixed(1) + ' ms');
    const { json, bincode, stark } = proveCairoStandalone(vm, { progress: log });
    const hash = await digest(bincode);
    if (hash !== expected.sha256 || bincode.length !== expected.bytes)
      throw Error('Proof mismatch ' + hash);
    log('Proof matched Rust · ' + bincode.length + ' bytes · ' + hash);
    checkCairoExecution(Buffer.from(JSON.stringify(x.program)), json, {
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
