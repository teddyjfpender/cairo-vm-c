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
