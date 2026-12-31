import { build } from 'esbuild';
import { resolve } from 'node:path';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
const root = resolve(process.env.TSTWO || '../tstwo');
const pin = 'b034c828aea4c459acc919b18b56b6c9cbc27826';
if (execFileSync('git', ['rev-parse', 'HEAD'], { cwd: root, encoding: 'utf8' }).trim() !== pin)
  throw Error('Check out TStwo ' + pin);
const asc = resolve('browser/node_modules/.bin/asc');
const file = resolve('build/kernels.cjs');
const script = readFileSync(root + '/kernels/build.ts', 'utf8').replace(
  "'node_modules/.bin/asc'",
  JSON.stringify(asc),
);
await build({
  stdin: { contents: script, resolveDir: root + '/kernels', loader: 'ts' },
  platform: 'node',
  bundle: true,
  outfile: file,
  nodePaths: [resolve('browser/node_modules')],
});
execFileSync(process.execPath, [file], { cwd: root, stdio: 'inherit' });
