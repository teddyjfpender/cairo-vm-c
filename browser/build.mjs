import { build } from 'esbuild';
import { readFileSync, writeFileSync, copyFileSync } from 'node:fs';
import { brotliDecompressSync } from 'node:zlib';
import { resolve } from 'node:path';
const root = resolve(process.env.TSTWO || '../tstwo');
const cairo = root + '/packages/cairo/';
const read = (path) => brotliDecompressSync(readFileSync(cairo + path)).toString();
const out = 'build/web/';
writeFileSync(out + 'cases.json', read('vectors/executions.json.br'));
copyFileSync(cairo + 'vectors/proofs.json', out + 'proofs.json');
copyFileSync(root + '/kernels/target/stwo.wasm', out + 'stwo.wasm');
copyFileSync(root + '/kernels/target/threads.wasm', out + 'threads.wasm');
await build({
  entryPoints: [root + '/packages/core/src/stark/lane-worker.ts'],
  bundle: true,
  minify: true,
  outfile: out + 'lane.js',
});
copyFileSync('browser/index.html', out + 'index.html');
await build({
  entryPoints: ['browser/worker.mjs'],
  bundle: true,
  outfile: out + 'worker.js',
  alias: { tstwo: root + '/packages' },
  nodePaths: [resolve('browser/node_modules')],
  minify: true,
  plugins: [
    {
      name: 'cairo-browser',
      setup(b) {
        b.onLoad({ filter: /cairo\/components\.ts$/ }, () => ({
          contents: read('protocol/components.br'),
          loader: 'json',
        }));
      },
    },
  ],
});
// Single-file version for local use without a server.
const assets = {};
for (const name of ['cases.json', 'proofs.json', 'cairo.wasm', 'stwo.wasm', 'frontier.bin'])
  assets[name] = readFileSync(out + name).toString('base64');
const loader = `const assets=${JSON.stringify(assets)};
const fetch=async name=>new Response(Uint8Array.from(atob(assets[name]),c=>c.charCodeAt(0)),{
 headers:{'Content-Type':name.endsWith('.wasm')?'application/wasm':'application/json'}
});\n`;
const body = Buffer.from(loader + readFileSync(out + 'worker.js', 'utf8')).toString('base64');
writeFileSync(
  'build/Cairo-Browser.html',
  readFileSync(out + 'index.html', 'utf8').replace(
    "new Worker('worker.js')",
    `new Worker(URL.createObjectURL(new Blob([Uint8Array.from(atob('${body}'),c=>c.charCodeAt(0))],{type:'text/javascript'})))`,
  ),
);

// Preserve redistribution notices in both builds.
const notices = [
  'LICENSE',
  root + '/LICENSE.md',
  ...['assemblyscript'].map((name) => 'browser/node_modules/' + name + '/LICENSE'),
]
  .map((file) => readFileSync(file, 'utf8'))
  .join('\n\n');
writeFileSync(out + 'NOTICES.txt', notices);
const html = 'build/Cairo-Browser.html';
writeFileSync(
  html,
  readFileSync(html, 'utf8').replace(
    '</html>',
    () =>
      '<details style="max-width:790px;margin:auto"><summary>Licences</summary><pre>' +
      notices.replaceAll('&', '&amp;').replaceAll('<', '&lt;') +
      '</pre></details></html>',
  ),
);
