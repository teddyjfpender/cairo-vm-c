#!/bin/sh
# Run against prebuilt peers. No checkout, dependency update or network access.
set -eu
cd "$(dirname "$0")/.."
: "${ORACLE:?Set ORACLE to the directory containing fixtures/}"
: "${PEERS:?Set PEERS to the directory containing fees and window_rust}"
out=${1:-build/blood-suite}
mkdir -p "$out"
export PYTHONDONTWRITEBYTECODE=1
export PYTHONUNBUFFERED=1
if [ "$(uname -s)" = Darwin ]; then
    # The macOS shell clears loader overrides at startup. The C clock
    # shim needs to resolve the build/genesis.so install name.
    export DYLD_LIBRARY_PATH="$PWD/blockifier/build${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}"
fi

# CPU is optional on hosts without Linux affinity controls.
run() {
    if [ -n "${CPU:-}" ]; then
        python3 "$@" --cpu "$CPU"
    else
        python3 "$@"
    fi
}

modern=blood/stack/modern
python3 "$modern/chain.py" "$ORACLE/fixtures" build/chain.words
python3 "$modern/chain_check.py" "$ORACLE" --image build/chain.words \
    --fees "$PEERS/fees" --json "$out/chain.json"
python3 "$modern/window_check.py" "$ORACLE" --all-isolated --json "$out/isolated.json"
set --
if [ -n "${BASELINE:-}" ]; then set -- --baseline "$BASELINE"; fi
run "$modern/chain_bench.py" build/chain.words "$out/chain.json" "$@" --runs 6 --json "$out/process.json"
set --
for i in 1 2 3 4 5; do
    run "$modern/window_compare.py" "$ORACLE" "$PEERS" --json "$out/full-$i.json"
    set -- "$@" "$out/full-$i.json"
done
python3 "$modern/verify_results.py" "$out/chain.json" "$@"
run "$modern/window_compare.py" "$ORACLE" "$PEERS" --warmup 1 --rounds 5 --json "$out/warm.json"
python3 "$modern/verify_results.py" "$out/chain.json" "$out/warm.json"
run blood/stack/genesis/compare.py "$ORACLE/fixtures/genesis.json.gz" --rust \
    --samples 6 --rounds 3 --warmup 1 --json "$out/genesis.json"

run blood/stack/compare.py --rounds 3 --samples 6 --json "$out/signed3.json"
for size in 128 512; do
    build/sign-block "$size" > "build/signed$size.words"
    run blood/stack/compare.py --corpus "build/signed$size.words" --rounds 3 --samples 6 \
        --json "$out/signed$size.json"
done
build/sign-block 128 wide > build/wide128.words
run blood/stack/compare.py --corpus build/wide128.words --rounds 3 --samples 6 --json "$out/wide128.json"
run blood/bench.py --steps 1000004 --samples 6 --json "$out/large.json"
set --
if [ -n "${BASELINE:-}" ]; then set -- --before-blood "$BASELINE"; fi
for outputs in return full; do
    run blood/perseverance.py --c build/cpu_vm "$@" --samples 5 --steps-per-sample 131072 \
        --outputs "$outputs" --json "$out/cpu-$outputs.json"
done
python3 blood/score.py "$out"
