# The independent Blood backend is optional for C-only builds.
CFLAGS ?= -O3
.PHONY: all drivers check stress bench peer check-peer bench-peer
all:
	mkdir -p ../build
	blood build --release --opt 3 -o ../build/blood-vm

drivers:
	$(MAKE) -C .. build/libcvm.so drivers

check: all drivers
	blood check
	blood lint
	blood test --timeout 90
	python3 -B parity.py
	python3 -B proof_parity.py
	python3 -B bench.py --blood fast ref --check-only

stress: check
	blood test --seeds 128
	python3 -B parity.py --stress

bench: all drivers
	python3 -B bench.py --blood fast ref $(BENCH)

# Needs a checkout of Perseverance. Keep that dependency opt-in.
peer:
	./build-peer.sh

check-peer: all peer
	python3 -B perseverance.py --check-only --outputs full
	python3 -B perseverance.py --check-only --outputs return

bench-peer: all peer
	python3 -B perseverance.py $(BENCH)

# The optional stack benchmark builds upstream Rust and C only as peers.
.PHONY: stack-peers check-stack bench-stack
stack-peers: all
	$(MAKE) -C ../blockifier all
	./stack/rust/build.sh
	./stack/rust/build-block.sh
	../build/sign-block 128 > ../build/signed128.words
	../build/sign-block 128 wide > ../build/wide128.words

check-stack: stack-peers
	python3 -B stack/compare.py --check-only
	python3 -B stack/compare.py --check-only --corpus ../build/signed128.words
	python3 -B stack/compare.py --check-only --corpus ../build/wide128.words

bench-stack: stack-peers
	python3 -B stack/compare.py $(BENCH)
	python3 -B stack/compare.py --corpus ../build/signed128.words $(BENCH)
	python3 -B stack/compare.py --corpus ../build/wide128.words $(BENCH)

.PHONY: formal
formal:
	python3 -B formal/check.py
	python3 -B formal/mutations.py -v

# Public checks use only this checkout, Python, Blood, C and Z3.
.PHONY: verify verify-mainnet verify-extended
verify: stress formal
	cd .. && python3 -B blood/stack/modern/chain_tests.py
	cd .. && python3 -B blood/stack/modern/window_tests.py
	cd .. && python3 -B blood/stack/modern/result_tests.py
	cd .. && python3 -B blood/stack/hint_parity.py
	cd .. && python3 -B blood/stack/circuit_parity.py

# Supply absolute paths for ORACLE (pinned inputs) and PEERS (executables).
# Run after building blockifier, the genesis peer and the paired oracle.
verify-mainnet: all
	test -d "$(ORACLE)/fixtures" && test -x "$(PEERS)/fees" && test -x "$(PEERS)/window_rust"
	cd .. && python3 -B blood/stack/genesis/compare.py "$(ORACLE)/fixtures/genesis.json.gz" --rust --check-only
	cd .. && python3 -B blood/stack/modern/chain.py "$(ORACLE)/fixtures" build/chain.words
	cd .. && python3 -B blood/stack/modern/chain_check.py "$(ORACLE)" --image build/chain.words \
	    --fees "$(PEERS)/fees" --json build/chain.json
	cd .. && python3 -B blood/stack/modern/window_compare.py "$(ORACLE)" "$(PEERS)" \
	    $(if $(CPU),--cpu "$(CPU)") --json build/window.json
	cd .. && python3 -B blood/stack/modern/verify_results.py build/chain.json build/window.json

# Untimed diagnostic on independent snapshots. A partial report exits 1.
verify-extended: all
	test -d "$(ORACLE)/fixtures/windows/accounts"
	cd .. && python3 -B blood/stack/modern/extended.py "$(ORACLE)/fixtures" --json build/extended.json

.PHONY: lib check-bindings check-lean cpu-peer
CAIRO_VM_LEAN ?= $(abspath ../../cairo-vm-lean)

lib:
	mkdir -p ../build
	blood build --release --opt 3 --emit staticlib --rt-prefix cairo_blood_rt \
	    --emit-header ../build/cairo_blood.h -o ../build/libcairo_blood.a

check-bindings:
	cargo test --locked --release --manifest-path rust/Cargo.toml

check-lean: all drivers
	cd "$(CAIRO_VM_LEAN)" && lake build CairoVM.Execution.Dispatch CairoVM.Trace.Types
	CAIRO_VM_LEAN="$(abspath $(CAIRO_VM_LEAN))" python3 -B lean_parity.py

cpu-peer:
	$(MAKE) -C .. build/libcvm.a
	$(CC) -std=c89 -DCPU_PEER_BASE -I../include $(CFLAGS) ../bench/perseverance/cpu_peer.c ../build/libcvm.a -o ../build/cpu_base

# Optional comparison against a separate C checkout with the compact API.
.PHONY: compact-peer
compact-peer:
	test -n "$(COMPACT_ROOT)" && test -f "$(COMPACT_ROOT)/include/compact.h"
	$(MAKE) -C "$(COMPACT_ROOT)" build/libcvm.a
	mkdir -p ../build
	$(CC) -std=c89 -I"$(COMPACT_ROOT)/include" $(CFLAGS) ../bench/perseverance/cpu_peer.c \
	    "$(COMPACT_ROOT)/build/libcvm.a" -o ../build/cpu_compact

.PHONY: check-host
check-host: all
	test -d "$(ORACLE)/fixtures"
	cargo build --locked --release --examples --target-dir ../build/blood-rust --manifest-path rust/Cargo.toml
	cd .. && python3 -B blood/stack/modern/host_check.py "$(ORACLE)/fixtures" build/blood-rust/release/examples
