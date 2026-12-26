CC ?= cc
AR ?= ar
CFLAGS ?= -O3
WARN = -std=c89 -pedantic-errors -Wall -Wextra -Werror
CPPFLAGS += -Iinclude
SRC = src/decode.c src/felt.c src/store.c src/repeat.c src/cpu.c src/blake.c src/opcode.c src/qm31.c src/poseidon.c src/plan.c src/curve.c src/keccak.c src/builtin.c src/natural.c src/hints.c src/frame.c src/modulo.c src/cache.c src/runner.c src/relocate.c src/temporary.c src/extra.c src/encode.c src/dict.c src/circuit.c
SRC += src/proof.c src/ec.c src/engine.c
HDR = $(wildcard include/*.h src/*.h)
OBJ = $(SRC:src/%.c=build/%.o)
TESTS = build/test-decode build/test-store build/test-builtin build/test-cache build/test-paths build/test-span build/test-fixed build/test-aot build/test-runner build/test-pie build/test-routes build/test-frame build/test-proof build/test-block build/test-ec build/test-engine build/test-clock
TESTS += build/formal-memory build/formal-dict

.PHONY: all clean check FORCE example check-lean check-rust check-c sanitize
all: build/libcvm.a build/libcvm.so

build:
	mkdir -p $@
# Refresh all dependent artifacts when switching between C89 and optional
# native flags. Keep the stamp untouched on a no-op rebuild.
FORCE:
build/.flags: FORCE | build
	@printf '%s\n' '$(CC)' '$(CPPFLAGS)' '$(CFLAGS)' '$(WARN)' > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
	@rm -f $@.tmp
build/%.o: src/%.c $(HDR) Makefile build/.flags | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIC -c $< -o $@
build/libcvm.a: $(OBJ)
	$(AR) rcs $@ $^
build/libcvm.so: $(OBJ)
	$(CC) $(CFLAGS) -shared $^ -o $@
build/test-clock: tests/clock.c build/libcvm.a bench/contracts/window_clock.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< build/libcvm.a -o $@
build/test-%: tests/%.c build/libcvm.a
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(WARN) $^ -o $@
check-c: $(TESTS)
	@set -e; for t in $(TESTS); do echo "$$t"; ./$$t; done
check: export FIELD_FLAGS = $(CFLAGS)
check: all check-c cli
	python3 -B tests/report.py
	python3 -B tests/bench.py
	python3 -B tests/field.py
	python3 -B tests/montgomery.py
	python3 -B tests/natural.py
	python3 -B tests/qm31.py
	python3 -B tests/curve.py
	python3 -B tests/ecdsa.py
	python3 -B tests/keccak.py
	python3 -B tests/poseidon.py
	python3 -B tests/blake.py
	python3 -B tests/assigned.py
	python3 -B tests/exports.py
	python3 -B tests/cli.py
	python3 -B tests/proof.py
	python3 -B tests/hints.py
	python3 -B tests/quick.py
	python3 -B tests/branches.py
	python3 -B tests/extra.py
	python3 -B tests/dict.py
	python3 -B tests/circuit.py
	python3 -B tests/modulo.py
clean:
	rm -rf build

build/emit: tools/emit.c build/libcvm.a
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(WARN) $^ -o $@

build/cvm_recur.c: bench/real.words build/emit
	build/emit cvm_recur < $< > $@.tmp && mv $@.tmp $@
build/cvm_%.c: bench/words.py build/emit
	python3 $< $* > build/$*.words
	build/emit cvm_$* < build/$*.words > $@.tmp && mv $@.tmp $@

build/speed: bench/speed.c build/cvm_sum.c build/cvm_fib.c build/cvm_mul.c build/libcvm.a
	$(CC) $(CPPFLAGS) -Isrc -DCVM_BENCH_AOT $(CFLAGS) $(WARN) $^ -o $@
build/real: bench/real.c build/cvm_recur.c build/libcvm.a
	$(CC) $(CPPFLAGS) -Isrc -DCVM_BENCH_AOT $(CFLAGS) $(WARN) $^ -o $@
.PHONY: drivers
drivers: build/speed build/real

build/meter.so: bench/contracts/meter.c build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -shared -fPIC $^ -o $@

build/cvm_pair.c: build/emit
	printf '%s\n' 0x480680017fff8000 3 0x480680017fff8000 3 | build/emit cvm_pair > $@.tmp && mv $@.tmp $@
build/test-aot: tests/aot.c build/cvm_pair.c build/cvm_block.c build/libcvm.a
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(WARN) $^ -o $@

ROUTE_HEADERS = bench/contracts/routes.h bench/contracts/route_journal.h bench/contracts/route_slot.h
build/routes.so: bench/contracts/routes.c $(ROUTE_HEADERS) build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -shared -fPIC bench/contracts/routes.c build/libcvm.a -o $@

build/test-routes: bench/contracts/test_routes.c bench/contracts/routes.c $(ROUTE_HEADERS) build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) bench/contracts/test_routes.c bench/contracts/routes.c build/libcvm.a -o $@

build/example: examples/basic.c build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@
build/echo: examples/echo.c build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@
example: build/example build/echo
	./build/echo
	./build/example

# Run separately from other targets as this changes the build flags.
# Clang rejects the linker flag -no-pie under -Werror when it only compiles.
SANFLAGS ?= -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie -Wno-unused-command-line-argument
sanitize:
	UBSAN_OPTIONS=halt_on_error=1 $(MAKE) check-c example CFLAGS="$(SANFLAGS)"

# Optional independent oracles. CAIRO_VM_LEAN is a checkout of cairo-vm-lean
# with its dependencies. Set CONTRACTS for the external fixtures.
export CAIRO_VM_LEAN ?= $(abspath ../cairo-vm-lean)
CONTRACT_ARGS = $(if $(CONTRACTS),--contracts "$(abspath $(CONTRACTS))")
check-lean: all
	cd "$(CAIRO_VM_LEAN)" && lake build CairoVM.Execution.Dispatch CairoVM.Execution.Base CairoVM.Trace.Types CairoVM.Builtins.Registry
	python3 -B tests/lean_axioms.py
	python3 -B tests/lean.py --stress --rounds 256 $(CONTRACT_ARGS)
	python3 -B tests/lean_trace.py $(CONTRACT_ARGS)
	python3 -B tests/lean_builtins.py
	python3 -B tests/lean_runner.py
	python3 -B tests/lean_history.py
	python3 -B tests/lean_assigned_errors.py
check-rust: all drivers
	cargo build --release --locked --manifest-path bench/rust/Cargo.toml
	python3 -B tests/rust.py --count 2048
	python3 -B tests/exports.py --live
	python3 -B tests/proof.py --live
	python3 -B bench/compare.py --check-only --engine ref fast aot

# Optional Linux/GNU linker instrumentation, separate from all timing runs.
WRAP = -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free
build/test-heap: tests/heap.c bench/heap.c build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ $(WRAP) -o $@
build/heap-routes.so: bench/contracts/routes.c $(ROUTE_HEADERS) bench/heap.c build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIC -shared bench/contracts/routes.c bench/heap.c build/libcvm.a $(WRAP) -o $@
.PHONY: check-heap
build/test-engine-heap: tests/engine.c build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -DFAIL_HEAP $^ $(WRAP) -o $@
check-heap: build/test-heap build/test-engine-heap
	./build/test-engine-heap
	./build/test-heap

build/cvm_block.c: build/emit
	printf '%s\n' 0x480680017fff8000 7 0x482480017fff8000 5 0x48127fff7fff8000 0x48307ffe7fff8000 | build/emit cvm_block > $@.tmp && mv $@.tmp $@

# Optional GCC training for the route host. Keep both training and trained
# binaries separate from the non-profiled default. Use exactly the same
# public 9-trader input as the Rust profile recipe.
.PHONY: profile-routes
profile-routes: all
	@set -eu; \
	test -d "$(EKUBO)" && test -f "$(ERC20)" || { echo "set EKUBO and ERC20"; exit 2; }; \
	dir=$$(mktemp -d build/profile.XXXXXXXX); \
	echo "Training profiles in $$dir"; \
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIC -shared -fprofile-generate=$$dir \
		$(SRC) bench/contracts/routes.c -o build/training.so; \
	CVM_ROUTE_BUILD=training python3 -B bench/contracts/trades.py "$(EKUBO)" "$(ERC20)" \
		--c-only --routes 8 --traders 9 --alternate --component-cache 512 --samples 1; \
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIC -shared -fprofile-use=$$dir \
		-fprofile-partial-training $(SRC) bench/contracts/routes.c -o build/training.so; \
	mv build/training.so build/profile-routes.so; \
	cp build/.flags build/profile.flags

# Only the optional instruction-counting probe uses Valgrind headers.
build/count.so: bench/contracts/count.c build/libcvm.so
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIC -shared $< -Lbuild -lcvm -Wl,-rpath,'$$ORIGIN' -o $@

# No observer field or callback in the timed host.
build/capture-routes.so: bench/contracts/routes.c $(ROUTE_HEADERS) build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -DCVM_CAPTURE -shared -fPIC bench/contracts/routes.c build/libcvm.a -o $@

# This audit needs only Python and the checked-in observations.
.PHONY: check-results
IC_RESULTS = bench/perseverance/results/ic
BENCH_RESULT = bench/public/results/github-runner.json
check-results:
	python3 -B bench/public/report.py $(BENCH_RESULT) --check
	python3 -IB tests/live_instructions.py
	python3 -IB tests/loop_report.py
	python3 -IB bench/live_instructions.py check \
		$(IC_RESULTS)/before-window.json $(IC_RESULTS)/before-signed.json \
		$(IC_RESULTS)/after-window.json $(IC_RESULTS)/after-signed.json \
		--timings bench/perseverance/results/loop.json
	python3 -B tests/report.py
	python3 -B tests/block_report.py
	python3 -B tests/window_report.py
	@set -eu; out=$$(mktemp); trap 'rm -f "$$out"' EXIT; \
		python3 -B bench/peer_report.py > "$$out"; diff -u bench/perseverance/results/blocks/tables.md "$$out"
	@set -eu; out=$$(mktemp); trap 'rm -f "$$out"' EXIT; \
		python3 -B bench/block_report.py > "$$out"; diff -u bench/results/blocks/tables.md "$$out"
	@set -eu; out=$$(mktemp); trap 'rm -f "$$out"' EXIT; \
		python3 -B bench/release.py > "$$out"; diff -u bench/results/tables.md "$$out"
	python3 -B bench/targets.py bench/results/portable bench/results/strict bench/results/native \
		--pgo bench/results/pgo-c89.json --pgo bench/results/pgo-wide.json

.PHONY: cli
cli: build/cairo-vm-c
build/cairo-vm-c: tools/main.c tools/compiler.c tools/compiler.h build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) tools/main.c tools/compiler.c build/libcvm.a -o $@

# The same batch driver can also link to an earlier route host for a
# matched comparison. Invoke from that checkout with BLOCK_DIR absolute.
BLOCK_DIR ?= bench/contracts
build/block.so: $(BLOCK_DIR)/block.c $(BLOCK_DIR)/block.h build/routes.so
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIC -shared $< -Lbuild -l:routes.so -Wl,-rpath,'$$ORIGIN' -o $@
build/heap-block.so: $(BLOCK_DIR)/block.c $(BLOCK_DIR)/block.h build/heap-routes.so
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIC -shared $< -Lbuild -l:heap-routes.so -Wl,-rpath,'$$ORIGIN' -o $@
build/count-block.so: $(BLOCK_DIR)/block.c $(BLOCK_DIR)/block.h build/routes.so
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -DCVM_COUNT_BLOCK -fPIC -shared $< -Lbuild -l:routes.so -Wl,-rpath,'$$ORIGIN' -o $@
build/test-block: tests/block.c bench/contracts/block.c bench/contracts/block.h bench/contracts/routes.c $(ROUTE_HEADERS) build/libcvm.a
	$(CC) $(CPPFLAGS) -Ibench/contracts $(CFLAGS) $(WARN) tests/block.c bench/contracts/block.c bench/contracts/routes.c build/libcvm.a -o $@

build/window-meter.so: bench/contracts/window_meter.c build/libcvm.so $(HDR)
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(WARN) -fPIC -shared $< -Lbuild -lcvm -Wl,-rpath,'$$ORIGIN' -o $@

build/window-clock.so: bench/contracts/window_clock.c build/libcvm.so $(HDR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIC -shared $< -Lbuild -lcvm -Wl,-rpath,'$$ORIGIN' -o $@

.PHONY: check-bindings check-metered
check-bindings: build/libcvm.a
	cargo test --offline --manifest-path bindings/rust/Cargo.toml
	cargo run --offline --manifest-path bindings/rust/Cargo.toml --example echo

check-metered: all
	@test -n "$(LEAN238)" && test -n "$(HC)" && test -n "$(CLASSES)" && test -n "$(SCARB)" || \
		{ echo 'Set LEAN238, HC, CLASSES and SCARB (see docs/embedding.md)' >&2; exit 2; }
	python3 -B tests/metered.py --linked "$(LEAN238)/tests/metered/linked.py" \
		--hc "$(HC)" --classes "$(CLASSES)" --scarb "$(SCARB)"

# Optional standalone sampling process on Linux x86-64 with GCC or Clang.
build/sample.so: bench/contracts/sample.c | build
	$(CC) $(WARN) -O2 -fPIC -shared $< -o $@

# C regressions run without the proof toolchain. The full gate also
# re-generates the witness oracles before comparing them to both engines.
LEAN ?= lean
QUINT ?= quint
FORMAL_SAMPLES ?= 1000
.PHONY: check-formal check-formal-lean check-quint verify-quint
# Optional JVM-backed bounded checks. Keep Apalache output below build/.
verify-quint: | build
	cd build && $(QUINT) verify ../formal/Memory.qnt --invariant=inv --max-steps=3
	cd build && $(QUINT) verify ../formal/Rules.qnt --invariant=inv --max-steps=3
	cd build && $(QUINT) verify ../formal/Dict.qnt --invariant=inv --max-steps=8
	cd build && $(QUINT) verify ../formal/Calls.qnt --invariant=inv --max-steps=4
	cd build && $(QUINT) verify ../formal/Hints.qnt --invariant=inv --max-steps=5

check-formal-lean: | build
	LEAN="$(LEAN)" python3 -B formal/audit.py
check-quint:
	@set -e; for name in Memory Rules Dict Calls Hints; do \
		file=formal/$$name.qnt; \
		$(QUINT) typecheck $$file; \
		$(QUINT) test $$file --backend=typescript; \
		$(QUINT) run $$file --backend=typescript --invariant=inv --seed=222 \
		    --max-steps=24 --max-samples=$(FORMAL_SAMPLES) --verbosity=1; \
	done
build/formal-hints: formal/hints.c build/libcvm.a check-formal-lean
	$(CC) $(CPPFLAGS) -Ibuild $(CFLAGS) $(WARN) $< build/libcvm.a -o $@
build/formal-calls: formal/calls.c bench/contracts/routes.c $(ROUTE_HEADERS) build/libcvm.a
	$(CC) $(CPPFLAGS) -Ibench/contracts $(CFLAGS) $(WARN) $< bench/contracts/routes.c build/libcvm.a -o $@
build/formal-%: formal/%.c build/libcvm.a
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(WARN) $^ -o $@
check-formal: all check-quint build/formal-memory build/formal-dict build/formal-hints build/formal-calls
	./build/formal-memory
	./build/formal-dict
	./build/formal-hints
	QUINT="$(QUINT)" python3 -B formal/memory.py
	python3 -B formal/chains.py
	QUINT="$(QUINT)" python3 -B formal/calls.py build/formal-calls

# Actual C translation units and included kernels. Separate from the
# language-model gate so a missing solver cannot look like success.
VERIFAST ?= verifast
CBMC ?= cbmc
Z3 ?= z3
VERIFY_C = CBMC="$(CBMC)" python3 -B formal/source/verify_c.py
VERIFY_HEAP = VERIFAST="$(VERIFAST)" python3 -B formal/source/verify_heap.py
.PHONY: check-assurance check-source check-source-copy check-source-calls \
        check-source-memory check-source-dict check-source-hints check-source-product
# Run serially to keep the symbolic engines within the available RAM.
check-assurance: check check-heap check-bindings check-formal
	$(MAKE) verify-quint
	$(MAKE) check-source
check-source:
	$(MAKE) -j1 check-source-copy check-source-calls check-source-dict check-source-hints \
		check-source-product check-source-memory
check-source-copy:
	CC="$(CC)" CPPFLAGS="$(CPPFLAGS)" CFLAGS="$(CFLAGS)" WARN="$(WARN)" \
		python3 -IB tests/lean_axioms.py --lean-bin "$(LEAN)" --copy-only
	$(VERIFY_HEAP) copy
	$(VERIFY_C) main=7 --64 -Iinclude -Isrc formal/source/append.c src/repeat.c src/decode.c \
		src/store.c --unwind 8 --unwinding-assertions --drop-unused-functions \
		--slice-formula --pointer-overflow-check
	$(VERIFY_C) main=4 --64 -Isrc --unsigned-overflow-check --unwinding-assertions formal/source/copy.c
check-source-calls:
	$(VERIFY_HEAP) calls
	$(VERIFY_C) gas=5,scenario=18 --64 -Iinclude -Ibench/contracts formal/source/calls_cbmc.c \
		--function nested --unwind 4 --unwinding-assertions --unsigned-overflow-check
	VERIFAST="$(VERIFAST)" python3 -B formal/source/calls_mutants.py
check-source-memory:
	$(VERIFY_C) main=7 --64 -Iinclude -Isrc formal/source/interval.c src/store.c --unwind 5 \
		--unwinding-assertions --drop-unused-functions --slice-formula --unsigned-overflow-check
	$(VERIFY_C) main=6 --64 -Iinclude -Isrc formal/source/rules.c src/store.c --unwind 4 \
		--unwinding-assertions --slice-formula --drop-unused-functions --unsigned-overflow-check
	$(VERIFY_C) observe=6,addresses=5,main=5 --64 -Iinclude -Isrc formal/source/export.c src/relocate.c \
		--unwind 7 --unwinding-assertions --slice-formula --drop-unused-functions --unsigned-overflow-check
	CBMC="$(CBMC)" python3 -B formal/source/memory.py
check-source-dict:
	$(VERIFY_HEAP) dict
	CBMC="$(CBMC)" python3 -B formal/source/dict.py
check-source-hints:
	LEAN="$(LEAN)" CBMC="$(CBMC)" python3 -B formal/source/fast_hint.py
	LEAN="$(LEAN)" CBMC="$(CBMC)" python3 -B formal/source/hint.py
PRODUCT_CHECK = $(VERIFY_C) main=4 --64 -Iinclude -Isrc -DCVM_USE_INT128 -DCVM_PORTABLE_CARRY \
	formal/source/product.c src/felt.c --unwind 10 --unwinding-assertions \
	--drop-unused-functions --slice-formula --unsigned-overflow-check \
	--pointer-overflow-check --sat-solver cadical
check-source-product:
	$(PRODUCT_CHECK)
	$(PRODUCT_CHECK) -DREVERSED
	CBMC="$(CBMC)" Z3="$(Z3)" python3 -B formal/source/portable.py

# The public benchmark against cairo-vm 4.0.0. bench/MEASURING.md explains it.
# "tuned" is a CPU level that can be shipped, not whatever this machine has.
BENCH_CARGO = $(CURDIR)/build/bench/cargo
BENCH_C_portable = -O3 -flto=auto
BENCH_RUST_portable =
ifeq ($(shell uname -m),x86_64)
BENCH_C_tuned = -O3 -flto=auto -march=x86-64-v3 -madx -DCVM_USE_INT128
BENCH_RUST_tuned = -C target-cpu=x86-64-v3 -C target-feature=+adx
else
BENCH_C_tuned = -O3 -flto=auto -mcpu=native -DCVM_USE_INT128
BENCH_RUST_tuned = -C target-cpu=native
endif
.PHONY: bench bench-programs check-speed
build/bench/%/c: bench/public/drive.c $(SRC) $(HDR) Makefile
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(BENCH_C_$*) $(WARN) bench/public/drive.c $(SRC) -o $@
build/bench/%/rust: FORCE
	@mkdir -p $(@D)
	cd bench/public/rust && RUSTFLAGS="$(BENCH_RUST_$*)" CARGO_TARGET_DIR="$(BENCH_CARGO)-$*" \
		cargo build --release --locked
	cp "$(BENCH_CARGO)-$*/release/cairo-vm-bench" $@
	printf '{"cc": "%s", "cflags": "%s", "rustc": "%s", "rustflags": "%s"}\n' \
		"$$($(CC) --version | head -n 1)" "$(BENCH_C_$*)" "$$(cd bench/public/rust && rustc --version)" \
		"$(BENCH_RUST_$*)" > $(@D)/flags.json
bench-programs: all build/bench/portable/c build/bench/tuned/c build/bench/portable/rust build/bench/tuned/rust
# For example BENCH="--build portable --pairs 6" for a quick look.
bench: bench-programs
	python3 -B bench/public/measure.py $(BENCH)
check-speed: all build/bench/portable/c build/bench/tuned/c
	python3 -B bench/public/count.py --compiler "$$($(CC) --version | head -n 1)" $(if $(UPDATE),--update)
