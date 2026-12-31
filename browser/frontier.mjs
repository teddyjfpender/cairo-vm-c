// Move invariant hashing to the build. Only a 4 MiB level is shipped.
// TStwo authenticates the reconstructed root before starting each proof.
import { build } from 'esbuild';
import { resolve } from 'node:path';
import { readFileSync, writeFileSync } from 'node:fs';
const root = resolve(process.env.TSTWO || '../tstwo');
await build({
  stdin: {
    contents: `
export {preprocess} from './cairo/public';
export {enableProverKernels} from './core/src/stark/accelerator';
`,
    resolveDir: root + '/packages',
    loader: 'ts',
  },
  platform: 'node',
  format: 'esm',
  bundle: true,
  outfile: 'build/public.mjs',
});
const { preprocess, enableProverKernels } = await import('../build/public.mjs');
enableProverKernels(readFileSync(root + '/kernels/target/stwo.wasm'));
const { tree } = preprocess();
if (
  Buffer.from(tree.root).toString('hex') !==
  'bb1af3e6a51ad4390f6a24f8637c2e2a6f1d5dd8e6933cd1b2e22230125e93c2'
)
  throw Error('Unexpected public root');
writeFileSync('build/web/frontier.bin', tree.levels[17]);
