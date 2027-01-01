"""Exercise all pinned VM outputs inside Chromium."""
import json
import os
from pathlib import Path
from playwright.sync_api import sync_playwright

with sync_playwright() as p:
    browser = p.chromium.launch(executable_path=os.getenv('CHROMIUM'))
    page = browser.new_page()
    page.goto(Path('build/Cairo-Browser.html').resolve().as_uri())
    result = page.evaluate("""async ([src, bytes, cases]) => {
      const {execute} = await import(URL.createObjectURL(new Blob([src], {type:'text/javascript'})));
      const wasm = await WebAssembly.compile(new Uint8Array(bytes));
      return await Promise.all(cases.map(async x=>{
        const vm = execute(wasm, x.program);
        const data = new TextEncoder().encode(JSON.stringify(vm));
        const hash = new Uint8Array(await crypto.subtle.digest('SHA-256',data));
        const hex = Array.from(hash, b=>b.toString(16).padStart(2,'0')).join('');
        if (hex !== x.vm) throw Error(x.name);
        return [x.name,vm.relocatable_trace.length];
      }));
    }""", [Path('browser/vm.mjs').read_text(), list(Path('build/web/cairo.wasm').read_bytes()),
           json.loads(Path('build/web/cases.json').read_text())])
    assert len(result) == 9
    print(result)
    browser.close()
