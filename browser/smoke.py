"""Check each cold or warm Chromium download, optionally on an isolated origin."""
import hashlib
import os
import re
from threading import Thread
from functools import partial
from http.server import ThreadingHTTPServer
from serve import Handler
from pathlib import Path
from playwright.sync_api import sync_playwright

with sync_playwright() as p:
    mode = os.getenv('MODE', 'auto')
    flags = ['--enable-unsafe-webgpu', '--use-angle=swiftshader'] if os.getenv('SWIFTSHADER') == '1' else []
    browser = p.chromium.launch(executable_path=os.getenv('CHROMIUM'), args=flags)
    page = browser.new_page()
    page.on('pageerror', lambda e: print(e, flush=True))
    page.on("console", lambda m: print(m.text,flush=True))
    if os.getenv('ISOLATED') == '1':
        server = ThreadingHTTPServer(('127.0.0.1', 0), partial(Handler, directory='build/web'))
        Thread(target=server.serve_forever, daemon=True).start()
        page.goto(f'http://127.0.0.1:{server.server_port}/')
        assert page.evaluate('crossOriginIsolated')
    else:
        page.goto(Path('build/Cairo-Browser.html').resolve().as_uri())
    page.select_option('#mode', mode)
    runs = int(os.getenv('RUNS', '1'))
    assert runs >= 1
    timings = []
    for i in range(runs):
        page.click('#run')
        page.wait_for_selector('#run:enabled', timeout=600000)
        log = page.inner_text('#log')
        print(log, flush=True)
        assert 'Verified · inner Stwo proof 402580 bytes' in log
        timings.append(float(re.search(r'([0-9.]+) s +Proof matched Rust', log)[1]))
        if i:
            assert 'Reusing public data' in log
        if mode == 'gpu':
            for stage in ('scan', 'air', 'quotient', 'fold'):
                assert re.search(stage + r' GPU jobs · [1-9]', log)
        assert page.is_visible('#save')
        with page.expect_download() as download:
            page.click('#save')
        proof = Path('build/all_opcode_components.bin')
        download.value.save_as(proof)
        assert proof.stat().st_size == 452350
        assert hashlib.sha256(proof.read_bytes()).hexdigest() == (
            '15d8d501399ca1b2a801827ff34cbf16545929daf2e331970e01368b29913886')
    browser.close()
    print('Cold seconds', timings[0], 'warm seconds', timings[1:])
    if 'MAX_SECONDS' in os.environ:
        assert max(timings) <= float(os.environ['MAX_SECONDS']), timings
