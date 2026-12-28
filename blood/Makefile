# Optional experiment. Nothing in the C build needs a Blood toolchain.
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
