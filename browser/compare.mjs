// Re-encode the Rust driver's stored JSON with the pinned TStwo codec.
// The independent Rust binary digest rules out a common encoding error.
import { build } from 'esbuild';
import { readFileSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { brotliDecompressSync } from 'node:zlib';
import { resolve } from 'node:path';
import assert from 'node:assert/strict';
const cairo = resolve(process.env.TSTWO || '../tstwo', 'packages/cairo');
await build({
  entryPoints: [cairo + '/proof.ts'],
  bundle: true,
  platform: 'node',
  format: 'esm',
  nodePaths: [resolve('browser/node_modules')],
  outfile: 'build/codec.mjs',
});
const { encodeNativeCairoProof } = await import('../build/codec.mjs');
const [, rust] = JSON.parse(brotliDecompressSync(readFileSync(cairo + '/vectors/opcodes.json.br')));
const { stark, bincode } = encodeNativeCairoProof(Buffer.from(JSON.stringify(rust)));
const actual = readFileSync('build/all_opcode_components.bin');
assert.equal(
  createHash('sha256').update(bincode).digest('hex'),
  '15d8d501399ca1b2a801827ff34cbf16545929daf2e331970e01368b29913886',
);
assert.ok(actual.equals(bincode), 'full Cairo proof mismatch');
const inner = actual.subarray(actual.length - stark.length);
assert.ok(inner.equals(stark), 'inner Stwo mismatch');
writeFileSync('build/stwo.bin', inner);
console.log(
  'Matched full and inner proof',
  actual.length,
  inner.length,
  createHash('sha256').update(inner).digest('hex'),
);
