CC ?= cc
AR ?= ar
CFLAGS ?= -O3
WARN = -std=c89 -pedantic-errors -Wall -Wextra -Werror
CPPFLAGS += -Iinclude
SRC = $(sort $(wildcard src/*.c))
HDR = $(wildcard include/* src/*.h)
OBJ = $(SRC:src/%.c=build/%.o)
TESTS = build/test-decode build/test-store build/test-builtin build/test-cache build/test-paths build/test-span build/test-fixed build/test-aot build/test-runner build/test-pie build/test-routes build/test-frame build/test-proof build/test-block build/test-ec build/test-engine build/test-calls build/test-syscalls build/test-given build/test-clock build/test-full build/test-steps build/test-reuse build/test-sha
TESTS += build/test-pedersen_rows build/test-poseidon_rows build/test-reverts build/test-legacy build/formal-memory build/formal-dict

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
# Threads share engines and classes, so no file may cast a const away.
build/%.o: src/%.c $(HDR) Makefile build/.flags | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Wcast-qual -fPIC -c $< -o $@
build/libcvm.a: $(OBJ)
	$(AR) rcs $@ $^
build/libcvm.so: $(OBJ)
	$(CC) $(CFLAGS) -shared $^ -o $@
build/test-clock: tests/clock.c build/libcvm.a bench/contracts/window_clock.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< build/libcvm.a -o $@
build/test-%: tests/%.c build/libcvm.a
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(WARN) $^ -o $@
FRAME = bench/contracts/frame.c
build/test-frame: tests/frame.c $(FRAME) bench/contracts/frame.h build/libcvm.a
	$(CC) $(CPPFLAGS) -Isrc -Ibench/contracts $(CFLAGS) $(WARN) $< $(FRAME) build/libcvm.a -o $@
ENGINE_TEST = tests/contract.c tests/shown.c examples/revert_text.c build/libcvm.a
build/test-engine build/test-calls build/test-given: build/test-%: tests/%.c tests/contract.h tests/shown.h examples/starknet_0_14_4.h $(ENGINE_TEST)
	$(CC) $(CPPFLAGS) -Iexamples $(CFLAGS) $(WARN) $< $(ENGINE_TEST) -o $@
build/test-syscalls: tests/syscalls.c bench/contracts/window_meter.c tests/contract.h tests/shown.h examples/starknet_0_14_4.h $(ENGINE_TEST)
	$(CC) $(CPPFLAGS) -Iexamples -Isrc $(CFLAGS) $(WARN) $< bench/contracts/window_meter.c $(ENGINE_TEST) -o $@
# Checks that came with the experiments in bench/crypto.
build/test-reuse: bench/crypto/worker_reuse.c tests/contract.h examples/starknet_0_14_4.h $(ENGINE_TEST)
	$(CC) $(CPPFLAGS) -Itests -Iexamples $(CFLAGS) $(WARN) $< $(ENGINE_TEST) -o $@
build/test-sha: bench/crypto/sha_calls.c tests/contract.h examples/starknet_0_14_4.h $(ENGINE_TEST)
	$(CC) $(CPPFLAGS) -Itests -Iexamples $(CFLAGS) $(WARN) -DCHECK_SHA_FAULTS $< $(ENGINE_TEST) -o $@
# What a program copies from examples/ to load classes and to write error texts.
COPIED = examples/read_class.c examples/revert_text.c
build/test-reverts: tests/reverts.c examples/revert_text.c examples/revert_text.h build/libcvm.a
	$(CC) $(CPPFLAGS) -Iexamples $(CFLAGS) $(WARN) $< examples/revert_text.c build/libcvm.a -o $@
# Public Cairo 0 classes, made into C tables, and divisions that Python worked out.
build/legacy_cases.h: tests/legacy/compile.py $(wildcard tests/legacy/*.json tests/legacy/fixtures/*.json) | build
	python3 -B $< > $@.tmp && mv $@.tmp $@
build/test-legacy: tests/legacy.c build/legacy_cases.h examples/starknet_0_14_4.h examples/revert_text.c examples/revert_text.h build/libcvm.a
	$(CC) $(CPPFLAGS) -Ibuild -Iexamples $(CFLAGS) $(WARN) $< examples/revert_text.c build/libcvm.a -o $@
build/starknet: tests/starknet.c $(COPIED) $(COPIED:.c=.h) examples/starknet_0_14_4.h build/libcvm.a
	$(CC) $(CPPFLAGS) -Iexamples $(CFLAGS) $(WARN) $< $(COPIED) build/libcvm.a -o $@
build/play: tests/play.c $(COPIED) $(COPIED:.c=.h) examples/starknet_0_14_4.h build/libcvm.a
	$(CC) $(CPPFLAGS) -Iexamples $(CFLAGS) $(WARN) $< $(COPIED) build/libcvm.a -o $@
build/writes: tests/writes.c $(COPIED) $(COPIED:.c=.h) examples/starknet_0_14_4.h build/libcvm.a
	$(CC) $(CPPFLAGS) -Iexamples $(CFLAGS) $(WARN) $< $(COPIED) build/libcvm.a -o $@
build/edges: tests/edges.c build/libcvm.a
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(WARN) $^ -o $@
# Ask the reference about the limits of each rule again, and store what it says.
.PHONY: record-edges
record-edges: build/edges
	CARGO_TARGET_DIR=build/edges-reference cargo build --locked --manifest-path tests/edges/reference/Cargo.toml
	python3 -B tests/edges.py --record build/edges-reference/debug/edges
# tests/live_plans.py loads this file, but needs a model that is not public. It has to compile.
build/plan-inspector.o: tests/plan.c $(HDR) build/.flags | build
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(WARN) -fPIC -c $< -o $@
check-c: $(TESTS) build/plan-inspector.o
	@set -e; for t in $(TESTS); do echo "$$t"; ./$$t; done
check: export FIELD_FLAGS = $(CFLAGS)
check: all check-c cli build/starknet build/play build/writes build/edges
	python3 -B tests/edges.py
	CC="$(CC)" python3 -B tests/compiles.py
	python3 -B tests/report.py
	python3 -B tests/links.py
	CC="$(CC)" python3 -B tests/host_doc.py
	python3 -B tests/bench.py
	CC="$(CC)" python3 -B tests/groups.py
	python3 -B tests/starknet.py
	python3 -B tests/play.py
	python3 -B tests/writes.py
	python3 -B tests/field.py
	python3 -B tests/montgomery.py
	python3 -B tests/natural.py
	python3 -B tests/qm31.py
	python3 -B tests/curve.py
	python3 -B tests/ecdsa.py
	python3 -B bench/crypto/ec_oracle.py --seed 1 build/libcvm.so
	python3 -B bench/crypto/ecdsa_oracle.py --seed 1
	python3 -B tests/keccak.py
	python3 -B tests/poseidon.py
	python3 -B tests/blake.py
	python3 -B bench/crypto/verify.py --seed 1
	python3 -B bench/crypto/round3/blake_tails.py
	python3 -B bench/crypto/round3/many.py build/libcvm.so
	python3 -B tests/assigned.py
	python3 -B tests/exports.py
	python3 -B tests/cli.py
	python3 -B tests/proof.py
	python3 -B tests/hints.py
	python3 -B tests/kinds.py
	python3 -B tests/classes.py
	python3 -B tests/legacy.py
	python3 -B tests/compilers.py reader
	python3 -B tests/quick.py
	python3 -B tests/branches.py
	python3 -B tests/extra.py
	python3 -B tests/dict.py
	python3 -B tests/circuit.py
	python3 -B tests/modulo.py
clean:
	rm -rf build

# What a C program needs: the library, its headers, a table of prices, and a file that
# tells pkg-config about them. The library is static, because the structs change with
# its version. bindings/rust/Cargo.toml has that version.
PREFIX ?= /usr/local
VERSION = $(shell sed -n 's/^version = "\(.*\)"/\1/p' bindings/rust/Cargo.toml)
INSTALLED = $(addprefix include/,engine.h builtin.h curve.h cvm.h decode.h encode.h felt.h hints.h hint.def proof.h runner.h) examples/starknet_0_14_4.h
.PHONY: install
install: build/libcvm.a
	mkdir -p "$(DESTDIR)$(PREFIX)/include/cairo-vm-c" "$(DESTDIR)$(PREFIX)/lib/pkgconfig"
	cp $(INSTALLED) "$(DESTDIR)$(PREFIX)/include/cairo-vm-c"
	cp build/libcvm.a "$(DESTDIR)$(PREFIX)/lib"
	printf '%s\n' 'prefix=$(PREFIX)' 'Name: cairo-vm-c' 'Description: A Cairo VM for Starknet contract calls' \
		'Version: $(VERSION)' 'Cflags: -I"$${prefix}/include/cairo-vm-c"' 'Libs: -L"$${prefix}/lib" -lcvm' \
		> "$(DESTDIR)$(PREFIX)/lib/pkgconfig/cairo-vm-c.pc"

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
build/test-aot: tests/aot.c build/cvm_pair.c build/cvm_block.c build/cvm_mixed.c build/libcvm.a
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(WARN) $^ -o $@

ROUTE_HEADERS = bench/contracts/routes.h src/journal.h src/slot.h src/gas.h
build/routes.so: bench/contracts/routes.c $(ROUTE_HEADERS) build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -shared -fPIC bench/contracts/routes.c build/libcvm.a -o $@

build/test-routes: bench/contracts/test_routes.c bench/contracts/routes.c $(ROUTE_HEADERS) build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) bench/contracts/test_routes.c bench/contracts/routes.c build/libcvm.a -o $@

build/example: examples/basic.c build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@
build/unpadded: examples/unpadded.c build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@
build/echo: examples/echo.c examples/starknet_0_14_4.h build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< build/libcvm.a -o $@
# The same files as C and as C++: a host can be written in either.
TRANSACTION = examples/transaction.c $(COPIED)
build/transaction: $(TRANSACTION) $(COPIED:.c=.h) examples/starknet_0_14_4.h build/libcvm.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(TRANSACTION) build/libcvm.a -o $@
build/transaction-cpp: $(TRANSACTION) $(COPIED:.c=.h) examples/starknet_0_14_4.h build/libcvm.a
	$(CXX) $(CPPFLAGS) $(CFLAGS) $(patsubst -std=c89,-std=c++98,$(WARN)) -x c++ $(TRANSACTION) -x none build/libcvm.a -o $@
example: build/example build/unpadded build/echo build/transaction build/transaction-cpp
	./build/echo
	./build/example
	./build/unpadded
	./build/transaction examples/account.class
	./build/transaction-cpp examples/account.class > /dev/null

# Run separately from other targets as this changes the build flags.
# Clang rejects the linker flag -no-pie under -Werror when it only compiles.
SANFLAGS ?= -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie -Wno-unused-command-line-argument
# SANBUILD chooses another build, for example "-DCVM_USE_INT128".
sanitize:
	UBSAN_OPTIONS=halt_on_error=1 $(MAKE) check-c example CFLAGS="$(SANFLAGS) $(SANBUILD)"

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
# The part of check-rust that needs nothing outside of this repository: whole runs,
# with and without a proof.
.PHONY: check-proof-rust
check-proof-rust: all
	cargo build --release --locked --manifest-path bench/rust/Cargo.toml --bin export
	python3 -B tests/exports.py --live
	python3 -B tests/proof.py --live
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
build/test-engine-heap: tests/engine.c tests/contract.h tests/shown.h examples/starknet_0_14_4.h $(ENGINE_TEST)
	$(CC) $(CPPFLAGS) -Iexamples $(CFLAGS) $(WARN) -DFAIL_HEAP -DCVM_USE_MMAP $< src/store.c $(ENGINE_TEST) $(WRAP) -Wl,--wrap=mmap -o $@
# Fifty nested calls, among much else, on a stack of 512 KiB.
.PHONY: check-stack
check-stack: build/test-calls
	ulimit -s 512 && ./build/test-calls
# Plant faults in what the caller gives: some test must notice each.
.PHONY: check-faults
check-faults: build/libcvm.so build/cvm_pair.c build/cvm_block.c build/cvm_mixed.c
	CC="$(CC)" python3 -B tests/faults.py
check-heap: build/test-heap build/test-engine-heap
	./build/test-engine-heap
	./build/test-heap

build/cvm_block.c: build/emit
	printf '%s\n' 0x480680017fff8000 7 0x482480017fff8000 5 0x48127fff7fff8000 0x48307ffe7fff8000 | build/emit cvm_block > $@.tmp && mv $@.tmp $@
build/cvm_mixed.c: build/emit
	printf '%s\n' 0x480680017fff8000 7 0x480680017fff8000 7 0x480680017fff8000 7 0x40780017fff7fff 2 \
		0x48127ffb7fff8000 0x402b800080008001 0x480280007ffe8000 0x480280017ffe8000 0x480280027ffe8000 \
		0x1104800180018000 4 0x10780017fff7fff 0 0x480680017fff8000 5 0x208b7fff7fff7ffe \
		| build/emit cvm_mixed > $@.tmp && mv $@.tmp $@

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
build/count.so: bench/contracts/count.c $(FRAME) bench/contracts/frame.h build/libcvm.so
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(WARN) -fPIC -shared $< $(FRAME) -Lbuild -lcvm -Wl,-rpath,'$$ORIGIN' -o $@

# The driver that bench/contracts/native.py loads.
build/frame.so: $(FRAME) bench/contracts/frame.h build/libcvm.so
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(WARN) -fPIC -shared $< -Lbuild -lcvm -Wl,-rpath,'$$ORIGIN' -o $@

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

.PHONY: check-bindings
check-bindings: export CARGO_TARGET_DIR ?= $(CURDIR)/build/rust
check-bindings:
	cargo test --locked $(CARGOFLAGS) --manifest-path bindings/rust/Cargo.toml
	cargo run --locked $(CARGOFLAGS) --manifest-path bindings/rust/Cargo.toml --example hello
	cargo run --locked $(CARGOFLAGS) --manifest-path bindings/rust/Cargo.toml --example token

# Paste the quick start of README.md into an empty folder. It takes the last commit.
.PHONY: check-readme
check-readme:
	python3 -B tests/readme.py

# Compile the contracts of tests/starknet and ask Starknet's implementation again.
SCARB ?= scarb
STARKNET = tests/starknet
SCARB_OUT = build/scarb/dev/given
GIVEN = given.casm.json expected.txt play.casm.json play.txt writes.txt
COMPILED = hello.casm.json account.casm.json account.class
REFERENCE = CARGO_TARGET_DIR=build/reference cargo run --locked --manifest-path $(STARKNET)/reference/Cargo.toml --
HAND = build/hand/hand.casm.json build/hand/hand.json tests/legacy/fixtures/security.json build/hand/named.json build/hand/writes.cases
.PHONY: starknet-reference check-starknet update-starknet
starknet-reference: build/libcvm.so
	cd $(STARKNET) && SCARB_TARGET_DIR="$(CURDIR)/build/scarb" "$(SCARB)" build
	cp $(SCARB_OUT)_Given.compiled_contract_class.json build/given.casm.json
	cp $(SCARB_OUT)_Play.compiled_contract_class.json build/play.casm.json
	cp $(SCARB_OUT)_Hello.compiled_contract_class.json build/hello.casm.json
	cp $(SCARB_OUT)_Account.compiled_contract_class.json build/account.casm.json
	python3 -B tools/casm_text.py build/account.casm.json > build/account.class
	$(REFERENCE) build/given.casm.json > build/expected.txt
	$(REFERENCE) build/play.casm.json 60 1 > build/play.txt
	@mkdir -p build/hand
	python3 -B $(STARKNET)/writes.py build/hand
	$(REFERENCE) writes $(HAND) > build/writes.txt
# Then other random trees than those that are stored, and calls as large as Starknet
# allows. The latter need 4 GB of memory.
TREES ?= 2000
SEED ?= 2
check-starknet: starknet-reference build/play build/writes
	@set -e; for name in $(GIVEN); do cmp build/$$name $(STARKNET)/$$name; done
	$(REFERENCE) build/play.casm.json $(TREES) $(SEED) > build/trees.txt
	python3 -B tests/play.py build/trees.txt
	python3 -B $(STARKNET)/writes.py build/hand $(TREES) $(SEED)
	$(REFERENCE) writes $(HAND) > build/drawn.txt
	python3 -B tests/writes.py build/hand build/drawn.txt
	$(REFERENCE) build/play.casm.json 0 0 > build/large.txt
	python3 -B tests/play.py --large build/large.txt
	@set -e; for name in $(COMPILED); do cmp build/$$name examples/$$name; done
update-starknet: starknet-reference
	cp $(GIVEN:%=build/%) $(STARKNET)
	cp $(COMPILED:%=build/%) examples

# Optional standalone sampling process on Linux x86-64 with GCC or Clang.
build/sample.so: bench/contracts/sample.c | build
	$(CC) $(WARN) -O2 -fPIC -shared $< -o $@

# Proofs. formal/README.md says what each target proves. CI runs a job of the
# same name for each. Only check-formal-store needs the private Lean model.
# `make proof-tools` fetches the pinned tools; else they are taken from PATH.
tool = $(or $(wildcard $(CURDIR)/build/tools/bin/$(1)),$(1))
LEAN ?= $(call tool,lean)
QUINT ?= $(call tool,quint)
CBMC ?= $(call tool,cbmc)
VERIFAST ?= $(call tool,verifast)
Z3 ?= $(call tool,z3)
export LEAN QUINT CBMC VERIFAST Z3
NEED = @python3 -IB formal/toolchain.py need
.PHONY: proof-tools
proof-tools:
	python3 -IB formal/toolchain.py install $(TOOLS)

FORMAL_SAMPLES ?= 1000
.PHONY: check-formal check-formal-lean check-formal-store check-quint verify-quint
check-formal: check-formal-lean check-quint
check-formal-lean: build/libcvm.a
	$(NEED) lean
	python3 -B formal/audit.py
	$(CC) $(CPPFLAGS) -Ibuild $(CFLAGS) $(WARN) formal/hints.c build/libcvm.a -o build/formal-hints
	./build/formal-hints
# The definitions of formal/spec as a program, and the library compared with it.
# SEED=0x1f draws other inputs.
SPEC = Field Group Curve Reduce Blake Block Trace Step Shortcuts Groups Class Finish Oracle
build/oracle: $(wildcard formal/spec/*.lean) formal/audit.py lean-toolchain | build
	$(NEED) lean
	python3 -B formal/audit.py --spec
	"$$($(LEAN) --print-prefix)/bin/leanc" -O2 -o $@ $(SPEC:%=build/formal-lean/formal/spec/%.c)
.PHONY: check-spec check-spec-planted
check-spec: build/oracle build/libcvm.so
	python3 -B formal/spec/compare.py $(if $(SEED),--seed $(SEED))
check-spec-planted: build/oracle
	python3 -B formal/spec/planted.py
# The theorems about the memory model of cairo-vm-lean, which is not public.
check-formal-store: all build/formal-memory
	$(NEED) lean
	python3 -B formal/audit.py --store
	python3 -B formal/memory.py --store
check-quint: all build/formal-memory build/formal-dict build/formal-calls build/formal-reuse
	$(NEED) quint
	@set -e; for name in Memory Rules Dict Calls Hints Loop Reuse; do \
		file=formal/$$name.qnt; \
		"$(QUINT)" typecheck $$file; \
		"$(QUINT)" test $$file --backend=typescript; \
		"$(QUINT)" run $$file --backend=typescript --invariant=inv --seed=222 \
		    --max-steps=24 --max-samples=$(FORMAL_SAMPLES) --verbosity=1; \
	done
	./build/formal-memory
	./build/formal-dict
	python3 -B formal/memory.py
	python3 -B formal/chains.py
	python3 -B formal/calls.py build/formal-calls
	python3 -B formal/loop.py
	python3 -B formal/reuse.py build/formal-reuse
# Bounded checks with Apalache on the JVM. Quint looks for it below HOME.
APALACHE_RUN = cd build && HOME="$(CURDIR)/build/tools/home" "$(QUINT)" verify --invariant=inv
verify-quint: export JAVA_TOOL_OPTIONS ?= -Xmx1500m -XX:ActiveProcessorCount=2
verify-quint: | build
	$(NEED) quint apalache evaluator
	$(APALACHE_RUN) --max-steps=3 ../formal/Memory.qnt
	$(APALACHE_RUN) --max-steps=3 ../formal/Rules.qnt
	$(APALACHE_RUN) --max-steps=8 ../formal/Dict.qnt
	$(APALACHE_RUN) --max-steps=4 ../formal/Calls.qnt
	$(APALACHE_RUN) --max-steps=5 ../formal/Hints.qnt
	$(APALACHE_RUN) --max-steps=4 ../formal/Loop.qnt
	$(APALACHE_RUN) --max-steps=4 ../formal/Reuse.qnt
build/formal-calls build/formal-reuse: build/formal-%: formal/%.c examples/starknet_0_14_4.h build/libcvm.a
	$(CC) $(CPPFLAGS) -Iexamples $(CFLAGS) $(WARN) $< build/libcvm.a -o $@
build/formal-%: formal/%.c build/libcvm.a
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(WARN) $^ -o $@

# The C sources themselves, read by VeriFast, CBMC and Z3.
VERIFY_C = python3 -B formal/source/verify_c.py
VERIFY_HEAP = python3 -B formal/source/verify_heap.py
.PHONY: check-assurance check-source check-source-copy check-source-calls \
        check-source-memory check-source-dict check-source-hints check-source-product \
        check-source-given check-source-cache check-source-reuse check-source-grouped
# Everything that a public checkout can check.
check-assurance: check check-heap check-bindings check-formal
	$(MAKE) verify-quint
	$(MAKE) check-source
# Run serially to keep the symbolic engines within the available RAM.
check-source:
	$(MAKE) -j1 check-source-copy check-source-calls check-source-dict check-source-hints \
		check-source-product check-source-cache check-source-reuse check-source-grouped \
		check-source-given check-source-memory
check-source-copy:
	$(NEED) lean verifast cbmc
	CC="$(CC)" CPPFLAGS="$(CPPFLAGS)" CFLAGS="$(CFLAGS)" WARN="$(WARN)" \
		python3 -IB tests/lean_axioms.py --lean-bin "$(LEAN)" --copy-only
	$(VERIFY_HEAP) copy
	$(VERIFY_C) main=7 --64 -Iinclude -Isrc formal/source/append.c src/repeat.c src/decode.c \
		src/store.c --unwind 8 --unwinding-assertions --drop-unused-functions \
		--slice-formula --pointer-overflow-check
	$(VERIFY_C) main=4 --64 -Isrc --unsigned-overflow-check --unwinding-assertions formal/source/copy.c
	$(VERIFY_C) main=5 --64 -DCVM_PORTABLE_CARRY -Iinclude -Isrc formal/source/adjustment.c \
		src/felt.c --drop-unused-functions --slice-formula --pointer-overflow-check --unwinding-assertions
check-source-calls:
	$(NEED) verifast cbmc
	$(VERIFY_HEAP) calls
	$(VERIFY_C) gas=6,scenario=14 --64 -Iinclude -Isrc formal/source/calls_cbmc.c \
		--function nested --unwind 4 --unwinding-assertions --unsigned-overflow-check
	python3 -B formal/source/calls_mutants.py
check-source-memory:
	$(NEED) cbmc
	$(VERIFY_C) main=7 --64 -Iinclude -Isrc formal/source/interval.c src/store.c --unwind 5 \
		--unwinding-assertions --drop-unused-functions --slice-formula --unsigned-overflow-check
	$(VERIFY_C) main=6 --64 -Iinclude -Isrc formal/source/rules.c src/store.c --unwind 4 \
		--unwinding-assertions --slice-formula --drop-unused-functions --unsigned-overflow-check
	$(VERIFY_C) observe=6,addresses=5,main=5 --64 -Iinclude -Isrc formal/source/export.c src/relocate.c \
		--unwind 7 --unwinding-assertions --slice-formula --drop-unused-functions --unsigned-overflow-check
	python3 -B formal/source/memory.py
check-source-given:
	python3 -B formal/source/given.py
check-source-cache:
	$(NEED) cbmc
	python3 -B formal/source/cache.py
check-source-reuse:
	$(NEED) cbmc
	python3 -B formal/source/reuse.py
check-source-grouped:
	$(NEED) cbmc
	python3 -B formal/source/grouped.py
check-source-dict:
	$(NEED) verifast cbmc
	$(VERIFY_HEAP) dict
	python3 -B formal/source/dict.py
check-source-hints:
	$(NEED) lean cbmc
	python3 -B formal/source/fast_hint.py
	python3 -B formal/source/hint.py
PRODUCT_CHECK = $(VERIFY_C) main=4 --64 -Iinclude -Isrc -DCVM_USE_INT128 -DCVM_PORTABLE_CARRY \
	formal/source/product.c src/felt.c --unwind 10 --unwinding-assertions \
	--drop-unused-functions --slice-formula --unsigned-overflow-check \
	--pointer-overflow-check --sat-solver cadical
check-source-product:
	$(NEED) cbmc z3
	$(PRODUCT_CHECK)
	$(PRODUCT_CHECK) -DREVERSED
	python3 -B formal/source/portable.py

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
# These programs too are built again for another compiler or other flags.
build/bench/.flags: FORCE
	@mkdir -p $(@D)
	@printf '%s\n' '$(CC)' '$(CPPFLAGS)' '$(BENCH_C_portable)' '$(BENCH_C_tuned)' '$(WARN)' > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
	@rm -f $@.tmp
build/bench/%/c: bench/public/drive.c examples/starknet_0_14_4.h $(SRC) $(HDR) Makefile build/bench/.flags
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) -Iexamples $(BENCH_C_$*) $(WARN) bench/public/drive.c $(SRC) -o $@
# The tuned build with one object for each C file, to count by file. A function that
# only its file knows is renamed after it, for example ec.twice.
PARTS_C = $(filter-out -flto%,$(BENCH_C_tuned))
build/bench/parts/%.o: src/%.c $(HDR) Makefile build/bench/.flags
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(PARTS_C) $(WARN) -c $< -o $@
	nm $@ > build/bench/parts/$*.names
	awk '$$2 == "t" { print $$3, "$*." $$3 }' build/bench/parts/$*.names > build/bench/parts/$*.local
	objcopy --redefine-syms=build/bench/parts/$*.local $@
build/bench/parts/c: bench/public/drive.c examples/starknet_0_14_4.h $(SRC:src/%.c=build/bench/parts/%.o)
	$(CC) $(CPPFLAGS) -Iexamples $(PARTS_C) $(WARN) bench/public/drive.c $(filter %.o,$^) -o $@
build/bench/%/loops: bench/public/loops.c $(SRC) $(HDR) Makefile build/bench/.flags
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(BENCH_C_$*) $(WARN) $< $(SRC) -o $@
build/bench/%/rows: bench/public/rows.c $(SRC) $(HDR) Makefile build/bench/.flags
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(BENCH_C_$*) $(WARN) $< $(SRC) -o $@
# Trees of calls with every syscall, with the flags of the benchmark. research/costs.py
# counts them.
build/bench/%/play: tests/play.c $(COPIED) $(COPIED:.c=.h) examples/starknet_0_14_4.h $(SRC) $(HDR) Makefile build/bench/.flags
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) -Iexamples $(BENCH_C_$*) $(WARN) $< $(COPIED) $(SRC) -o $@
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
# Where the time goes in calls that are mixed like real blocks. Needs Valgrind.
.PHONY: mix
mix: all build/bench/parts/c
	python3 -B bench/public/mix.py $(if $(SEED),--seed $(SEED))
check-speed: all $(foreach build,portable tuned,build/bench/$(build)/c build/bench/$(build)/loops build/bench/$(build)/rows)
	python3 -B bench/public/count.py --compiler "$$($(CC) --version | head -n 1)" $(if $(UPDATE),--update)

# Judge a speed-up, or another change with JUDGE=--change. research/README.md is the guide.
# Its own test plants mistakes, and each must be refused by the stage that is meant for it.
.PHONY: judge check-judge
judge:
	python3 -B research/judge.py $(if $(BASE),--base $(BASE)) $(if $(SEED),--seed $(SEED)) \
		$(if $(ONLY),--only $(ONLY)) $(JUDGE)
check-judge:
	python3 -B research/planted.py $(PLANTED)

# Disassembly only. Requires x86-64 GCC, objdump and libz3.
.PHONY: check-adx
check-adx:
	python3 -IB formal/adx.py --cc "$(CC)"

.PHONY: check-ifma check-kernels
check-ifma:
	python3 -B formal/ifma.py --cc "$(CC)"
check-kernels: check-adx check-ifma

.PHONY: wasm browser browser-check
wasm:
	sh browser/compile.sh

browser: wasm
	node browser/kernels.mjs
	node browser/frontier.mjs
	node browser/build.mjs

browser-check: browser
	node browser/test.mjs
	python3 browser/vectors.py
	python3 browser/smoke.py
	node browser/compare.mjs
