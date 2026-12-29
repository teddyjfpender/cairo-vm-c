#!/bin/sh
# Run against prebuilt peers. No checkout, dependency update or network access.
set -eu
cd "$(dirname "$0")/.."
: "${ORACLE:?Set ORACLE to the directory containing fixtures/}"
: "${PEERS:?Set PEERS to the directory containing fees and window_rust}"
out=${1:-build/blood-suite}
mkdir -p "$out"
workers=${WORKERS:-1}
case "$workers" in
    [1-8]) ;;
    *) echo 'WORKERS must be between one and eight' >&2; exit 2 ;;
esac
if [ -n "${CPU:-}" ] && { [ "$workers" != 1 ] || [ "${SCALE:-0}" = 1 ]; }; then
    echo 'Unset CPU to benchmark multiple workers' >&2
    exit 2
fi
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
    --fees "$PEERS/fees" --workers 1 2 4 8 "$workers" --json "$out/chain.json"
python3 "$modern/window_check.py" "$ORACLE" --all-isolated --json "$out/isolated.json"
set --
if [ -n "${BASELINE:-}" ]; then set -- --baseline "$BASELINE"; fi
if [ -z "${CPU:-}" ]; then set -- "$@" --workers 1 2 4 8 "$workers"; fi
run "$modern/chain_bench.py" build/chain.words "$out/chain.json" "$@" --runs 6 --json "$out/process.json"
# Each width sees both process orders at every position in the first
# pass. Reverse the width order too for the two repeated-pass groups.
modern_trial() {
    phase=$1
    trial=$2
    shift 2
    for width do
        if [ "$width" = "$workers" ]; then dest=$out; else dest=$out/w$width; fi
        mkdir -p "$dest"
        position=$((position + 1))
        if [ "$phase" = warm ]; then warmup=1; rounds=5; else warmup=0; rounds=1; fi
        run "$modern/window_compare.py" "$ORACLE" "$PEERS" --workers "$width" --order "$((trial % 2))" \
            --warmup "$warmup" --rounds "$rounds" --sequence "$position" --json "$dest/$phase-$trial.json"
    done
}
position=0
if [ "${SCALE:-0}" = 1 ]; then
    modern_trial full 1 1 4 8
    modern_trial full 2 8 4 1
    modern_trial full 3 4 8 1
    modern_trial full 4 1 8 4
    modern_trial full 5 8 1 4
    modern_trial full 6 4 1 8
    modern_trial warm 1 1 4 8
    modern_trial warm 2 8 4 1
fi
case "${SCALE:-0}:$workers" in
    1:1|1:4|1:8) ;;
    *)
        for i in 1 2 3 4 5 6; do modern_trial full "$i" "$workers"; done
        for i in 1 2; do modern_trial warm "$i" "$workers"; done
        ;;
esac
for dest in "$out" "$out"/w[1-8]; do
    if [ -d "$dest" ]; then
        python3 "$modern/verify_results.py" "$out/chain.json" "$dest"/full-[1-6].json
        python3 "$modern/verify_results.py" "$out/chain.json" "$dest"/warm-[1-2].json
    fi
done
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
if [ -n "${COMPACT_C:-}" ]; then set -- "$@" --c "$COMPACT_C"; fi
for outputs in return full; do
    run blood/perseverance.py --base-c build/cpu_base "$@" --samples 5 --steps-per-sample 131072 \
        --outputs "$outputs" --json "$out/cpu-$outputs.json"
done
set --
if [ "${SCALE:-0}" = 1 ]; then set -- "$@" --require-rotation; fi
if [ -n "${COMPACT_C:-}" ]; then set -- "$@" --require-both-c; fi
python3 blood/score.py "$out" "$@"
