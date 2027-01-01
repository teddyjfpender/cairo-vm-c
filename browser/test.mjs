import assert from 'node:assert/strict';
import { execute } from './vm.mjs';
import { readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
const module = new WebAssembly.Module(readFileSync('build/web/cairo.wasm'));
const vectors = JSON.parse(readFileSync('build/web/cases.json'));
assert.equal(vectors.length, 9);
for (const x of vectors) {
  const vm = execute(module, x.program);
  assert.equal(createHash('sha256').update(JSON.stringify(vm)).digest('hex'), x.vm, x.name);
  console.log('PASS', x.name, vm.relocatable_trace.length);
}
const p = vectors[0].program;
assert.throws(
  () => execute(module, { ...p, hints: { 0: [{ code: 'unsupported' }] } }),
  /VM error 11/,
);
assert.throws(() => execute(module, { ...p, data: [p.prime, ...p.data.slice(1)] }), /Invalid felt/);
assert.throws(() => execute(module, { ...p, builtins: [] }), /layout/);
