#!/bin/sh
# Compile the contract with Scarb 2.22.0 and rewrite bench/public/contract.json.
# Give --check to compare instead.
set -eu
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
scarb --offline --target-dir "$out" build
python3 - "$out/dev/bench_Bench.compiled_contract_class.json" > "$out/contract.json" <<'PY'
import json, sys
print(json.dumps(json.load(open(sys.argv[1])), separators=(",", ":")))
PY
if [ "${1:-}" = --check ]; then
    cmp "$out/contract.json" ../contract.json
    echo "contract.json is what Scarb makes of src/lib.cairo"
else
    mv "$out/contract.json" ../contract.json
fi
