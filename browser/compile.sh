#!/bin/sh
set -eu
python3 browser/prepare.py
mkdir -p build/web
python3 -m ziglang cc -target wasm32-wasi -mexec-model=reactor -msimd128 -O3 -DCVM_PORTABLE_CARRY -Wl,--strip-all -Ibuild/wasm/include browser/bridge.c $(ls build/wasm/src/*.c | grep -Ev "/(engine|blake3|touch|call|syscall|legacy|repeat|rules|journal)\.c$") -o build/web/cairo.wasm
