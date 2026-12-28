# The executable links only C dependencies. Tests need Python 3.
STWO ?= $(CURDIR)/build/stwo
export STWO
OUT ?= build
VM := ..
CFLAGS ?= -O3 -DCVM_USE_INT128
PKGS := json-c libcrypto libcurl libisal minizip
.PHONY: all check FORCE
all: $(OUT)/snos-c

$(OUT)/snos-c: snos.c headers.c FORCE
	mkdir -p "$(OUT)"
	$(MAKE) -C "$(VM)" build/libcvm.a CFLAGS="$(CFLAGS)"
	$(CC) -pthread -std=c11 -Wall -Wextra -Werror $(CFLAGS) -I$(VM)/include $$(pkg-config --cflags $(PKGS)) $< headers.c $(VM)/build/libcvm.a $$(pkg-config --libs $(PKGS)) -o "$@"

check: all
	python3 check.py "$(OUT)/snos-c" $(CASES)

# Prune a private copy of the installed adapter lock to the VM dependency.
# Reject any new package before compiling the test-only reference.
.PHONY: benchmark
benchmark: all
	mkdir -p "$(OUT)/oracle"
	cp baseline.rs "$(OUT)/oracle/"
	cp Cargo.toml.in "$(OUT)/oracle/Cargo.toml"
	cp "$(STWO)/tools/stwo-cairo-vm-adapter-rs/Cargo.lock" "$(OUT)/oracle/"
	env -u MAKEFLAGS cargo metadata --format-version=1 --manifest-path "$(OUT)/oracle/Cargo.toml" > /dev/null
	python3 check.py lock "$(OUT)/oracle/Cargo.lock"
	env -u MAKEFLAGS CARGO_TARGET_DIR="$(abspath $(OUT))/cargo" cargo build --release --locked --manifest-path "$(OUT)/oracle/Cargo.toml"
	RUST_REPLAY="$(abspath $(OUT))/cargo/release/snos-replay-baseline" python3 check.py "$(OUT)/snos-c" $(CASES)

.PHONY: prove prove-live
prove prove-live: all
	@test -n "$(JOB)" -a -n "$(PINNED_DIGEST)" -a -n "$(DEST)" || \
	    { echo 'Supply JOB=... PINNED_DIGEST=... DEST=...'; exit 2; }
	python3 check.py $@ "$(OUT)/snos-c" "$(JOB)" "$(PINNED_DIGEST)" "$(DEST)"
