# Repeating the experiment

Run `python3 -IB bench/crypto/round3/report.py` at the PR head to check the
committed samples and print all the rows. This does not require a network
connection, fixtures, a rebuild or a timing run.

## Matched builds

Run the following from the repository root with Bash, GNU Make, Clang 19,
GCC, Rust with Cargo, Python 3.11+, Z3 and the Python blake3 module. The native comparison
requires the same CPU features on both sides. Here the target was an Intel
Xeon Platinum 8573C guest with AVX-512 and SHA extensions. CPU numbers are
illustrative. Do not distribute a native binary to other CPUs without
checking compatibility first.

```sh
git worktree add --detach ../base c977953
git worktree add --detach ../before 252001b
git worktree add --detach ../stage 8195d3e
git worktree add --detach ../release 184cfb1
flags="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD -mprefer-vector-width=512"
b=bench/crypto
d="$PWD/$b/round3"
for tree in ../base ../before ../stage ../release; do
    make -C "$tree" -s -j3 CC=clang-19 CFLAGS="$flags" all \
        build/window-meter.so build/window-clock.so build/routes.so build/frame.so
done
```

The instrumented instruction profile has its own compiler flags. The script
records them in its output. Its count excludes host callbacks, probes and
external code. Do not substitute timing-build binaries into this measurement.

## Calls and blocks

```sh
for label in stage release; do
    if [ "$label" = stage ]; then
        cpu=3
        seed=371832
        confirm=371895
    else
        cpu=4
        seed=381091
        confirm=381956
    fi
    (cd "../$label" && taskset -c "$cpu" python3 -IB "$b/measure.py" \
        ../base --cc clang-19 --pairs 31 --seed "$seed" >build/call.json &&
        taskset -c "$cpu" python3 -IB "$b/measure.py" ../base --cc clang-19 \
        --pairs 100 --seed "$confirm" --drivers public >build/public.json)
done
for cpu in 0 6; do
    taskset -c "$cpu" python3 -IB "$d/contract_pairs.py" ../base ../release \
        >"../release/build/confirm-$cpu.json" &
done
wait
for pair in "base 144978" "before 194876"; do
    set -- $pair
    (cd ../stage && taskset -c 0 python3 -IB "$b/round3/blake_sizes.py" \
        "../$1" --cc clang-19 --pairs 25 --seed "$2" >"build/sizes-$1.json")
done
```

Set FIXTURES to the absolute path to the [pinned archive and Patricia
openings](../../perseverance/results/window.md#reproduce), including the
matching constants file. The fixture data stays outside Git. A JSONL window
contains one ordered pair per line followed by a summary. The files here
store the ordered pairs as a JSON array, dropping just the derived summary.
Append the second release run after the first, preserving each run's order.

```sh
for label in base stage release; do
    (cd "../$label" && CPATH="$PWD/include${CPATH:+:$CPATH}" \
        python3 -IB bench/live_instructions.py window --commit "$(git rev-parse HEAD)" \
        --source . --cpu 7 --constants "$FIXTURES/constants.json" \
        --fixtures "$FIXTURES" --json build/instructions.json)
done
for label in stage release; do
    pairs=6
    cpu=2
    if [ "$label" = release ]; then
        pairs=3
        cpu=5
    fi
    (cd "../$label" && taskset -c "$cpu" python3 -IB "$b/window_pair.py" \
        "$FIXTURES" "$FIXTURES/constants.json" --baseline ../base \
        --pairs "$pairs" --oracle "$FIXTURES" >build/window.jsonl)
done
(cd ../release && taskset -c 0 python3 -IB "$b/window_pair.py" \
    "$FIXTURES" "$FIXTURES/constants.json" --baseline ../base \
    --pairs 3 --oracle "$FIXTURES" >build/window-second.jsonl)
```

## Byte APIs

Use the PR head's controls.c with the stage libraries. The output columns
are the workload, reference nanoseconds and candidate nanoseconds. Group
the last two columns by workload in their original order. The 60 samples
alternate which side goes first. The BLAKE2s controls in both files compare
the complete libraries from base and stage. Only the byte reference changes.

```sh
(cd ../stage && clang-19 -O3 -std=c99 -pedantic-errors -Wall -Wextra -Werror \
    -Iinclude "$d/../controls.c" -ldl -o build/controls &&
    clang-19 -O3 -march=native -DCVM_USE_INT128 -mprefer-vector-width=512 \
        -std=c89 -pedantic-errors -Wall -Wextra -Werror -Iinclude -fPIC -shared \
        src/blake3.c src/sha3.c src/keccak.c -o build/scalar.so &&
    taskset -c 0 build/controls ../base/build/libcvm.so ../before/build/libcvm.so \
        build/libcvm.so >build/controls.txt &&
    taskset -c 0 build/controls ../base/build/libcvm.so build/scalar.so \
        build/libcvm.so >build/scalar.txt)
for cc in clang-19 gcc; do
    (cd ../release && "$cc" $flags -std=c89 -pedantic-errors -Wall -Wextra \
        -Werror -fPIC -shared -Iinclude src/sha3.c src/keccak.c \
        "$d/many.c" -o build/many.so &&
        taskset -c 6 python3 -B "$d/many.py" build/many.so --pairs 51 \
        >"build/many-$cc.json")
done
```

## Extra correctness checks

Use the PR head for the current drivers and rebuild the library here.
Both replay modes use the unmodified base shared library as the reference.
Use a disposable checkout for the sanitizer target because it cleans the build.

```sh
make -s -j3 CC=clang-19 CFLAGS="$flags" check check-heap check-stack
make -s -j2 CC=clang-19 CFLAGS="$flags" check-faults check-results check-bindings
cc -O2 -std=c89 -pedantic-errors -Wall -Wextra -Werror -Isrc -Iinclude \
    "$b/blake_replay.c" -ldl -o build/blake-replay
for mode in '' chain; do
    build/blake-replay ../base/build/libcvm.so build/libcvm.so 100000 3983129 $mode
done
for name in worker_reuse sha_calls; do
    clang-19 -std=c89 -O3 -pedantic-errors -Wall -Wextra -Werror -DCHECK_SHA_FAULTS \
        -Iinclude -Itests -Iexamples "$b/$name.c" tests/contract.c tests/shown.c \
        build/libcvm.a -o "build/check-$name"
done
build/check-worker_reuse
build/check-sha_calls 4096
python3 -B "$b/verify.py" --blake3 --seed 787874
python3 -B "$b/byte_windows.py" build/libcvm.so
python3 -B "$d/digest_edges.py" build/libcvm.so
python3 -B "$d/blake_tails.py"
python3 -B "$d/many.py" build/libcvm.so
python3 -B "$b/ec_oracle.py" build/libcvm.so --seed 9731368
python3 -B "$b/ecdsa_oracle.py" --seed 165543 --baseline ../base/build/libcvm.so build/libcvm.so
python3 -IB "$b/control_edges.py"
python3 -IB "$d/limbs.py"
z3 "$b/add_reduction.smt2"
z3 "$d/corrections.smt2"
make -s -j2 sanitize CC=clang-19 \
    SANFLAGS="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie -Wno-unused-command-line-argument -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD"
```
