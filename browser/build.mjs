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
copyFileSync('browser/index.html', out + 'index.html');
await build({
  entryPoints: ['browser/worker.mjs'],
  bundle: true,
  outfile: out + 'worker.js',
  alias: { 'compact-tree': resolve('browser/tree.mjs'), tstwo: root + '/packages' },
  nodePaths: [resolve('browser/node_modules')],
  inject: ['browser/buffer.mjs'],
  plugins: [
    {
      name: 'cairo-browser',
      setup(b) {
        b.onLoad({ filter: /stark\/merkle\.ts$/ }, ({ path }) => {
          const s = readFileSync(path, 'utf8');
          const loop = 'for (let l = log; l >= 0; l--)';
          const read = 'this.levels[l]!.length === 32 ?';
          if (!s.includes(loop) || !s.includes(read)) throw Error('Unexpected tree implementation');
          return {
            loader: 'ts',
            contents:
              "import {compactTree} from 'compact-tree';\n" +
              s
                .replace(
                  loop,
                  'if(log>19 && log<=25 && denseThrough===log && kind!=="poseidon252"){compactTree(this,rows);return;} ' +
                    loop,
                )
                .replace(read, 'this.openNode ? this.openNode(l,i) : ' + read),
          };
        });
        b.onLoad({ filter: /cairo\/schedule\.ts$/ }, ({ path }) => {
          const s = readFileSync(path, 'utf8');
          return {
            loader: 'ts',
            contents:
              s.slice(s.indexOf('import { compile'), s.indexOf('JSON.parse(')) +
              read('protocol/components.br') +
              ';\n' +
              s.slice(s.indexOf('const definitions')),
          };
        });
        b.onLoad({ filter: /cairo\/prove\.ts$/ }, ({ path }) => {
          const s = readFileSync(path, 'utf8');
          const call = 'expandWitness(adaptCairo(executeCairo(program)))';
          if (s.split(call).length !== 3) throw Error('Unexpected TStwo prover version');
          // Only substitute the prover input. Verification still runs the TS VM.
          return { loader: 'ts', contents: s.replace('root.equals(p.roots[0]!)','root.equals(Buffer.from(p.roots[0]!))').replace(call, 'expandWitness(adaptCairo(program))') };
        });
      },
    },
  ],
});
// Single-file version for local use without a server.
const assets = {};
for (const name of ['cases.json', 'proofs.json', 'cairo.wasm', 'stwo.wasm'])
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
  'LICENSE',root+'/LICENSE.md',
  ...['buffer','ieee754','base64-js','@scure/starknet','@noble/hashes','@noble/curves','assemblyscript']
    .map(name=>'browser/node_modules/'+name+'/LICENSE')
].map(file=>readFileSync(file,'utf8')).join('\n\n');
writeFileSync(out+'NOTICES.txt',notices);
const html='build/Cairo-Browser.html';
writeFileSync(html,readFileSync(html,'utf8').replace('</html>',()=>
  '<details style="max-width:790px;margin:auto"><summary>Licences</summary><pre>'+
  notices.replaceAll('&','&amp;').replaceAll('<','&lt;')+'</pre></details></html>'));
