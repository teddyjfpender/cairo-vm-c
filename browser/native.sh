#!/bin/sh
# Run after browser/smoke.py and TStwo's cairo:setup.
set -eu
t=$(realpath "${TSTWO:-../tstwo}")
ref="$t/packages/cairo/native/target/cairo-ref/stwo_cairo_prover"
driver="$ref/target/release/tstwo_cairo"
params="$t/packages/cairo/test-params.json"
program="$ref/test_data/test_prove_verify_all_opcode_components/compiled.json"
out=$(realpath build)
export RAYON_NUM_THREADS=${RAYON_NUM_THREADS:-4}
"$driver" direct "$program" "$out/rust" "$params"
cmp "$out/rust.full.bin" "$out/all_opcode_components.bin"
cmp "$out/rust.bin" "$out/stwo.bin"
"$driver" verify-bin "$out/all_opcode_components.bin" "$out/check" "$params"
