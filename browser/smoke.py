"""Run the offline build and save the actual Chromium download."""
import hashlib
import os
from pathlib import Path
from playwright.sync_api import sync_playwright

with sync_playwright() as p:
    mode = os.getenv('MODE', 'auto')
    flags = ['--enable-unsafe-webgpu', '--use-angle=swiftshader'] if os.getenv('SWIFTSHADER') == '1' else []
    browser = p.chromium.launch(executable_path=os.getenv('CHROMIUM'), args=flags)
    page = browser.new_page()
    page.on('pageerror', lambda e: print(e, flush=True))
    page.on("console", lambda m: print(m.text,flush=True))
    page.goto(Path('build/Cairo-Browser.html').resolve().as_uri())
    page.select_option('#mode', mode)
    page.click('#run')
    page.evaluate("new MutationObserver(()=>console.log(document.querySelector('#log').innerText.trim().split('\\n').pop())).observe(document.querySelector('#log'),{childList:true})")
    page.wait_for_selector('#run:enabled', timeout=600000)
    print(page.inner_text('#log'), flush=True)
    assert page.is_visible('#save')
    with page.expect_download() as download:
        page.click('#save')
    proof = Path('build/all_opcode_components.bin')
    download.value.save_as(proof)
    assert proof.stat().st_size == 452350
    assert hashlib.sha256(proof.read_bytes()).hexdigest() == (
        '15d8d501399ca1b2a801827ff34cbf16545929daf2e331970e01368b29913886')
    browser.close()
