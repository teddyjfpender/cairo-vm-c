# The executable links only C dependencies. Tests need Python 3.
STWO ?= $(CURDIR)/build/stwo
export STWO
OUT ?= build
VM := ..
CFLAGS ?= -O3 -DCVM_USE_INT128
PKGS := json-c libcrypto libcurl libisal minizip libzstd
.PHONY: all check FORCE
all: $(OUT)/snos-c $(OUT)/snos-fetch $(OUT)/libsnos.a

vm: FORCE
	mkdir -p "$(OUT)"
	$(MAKE) -C "$(VM)" build/libcvm.a CFLAGS="$(CFLAGS)"

$(OUT)/snos-fetch: fresh.c fresh.h patricia.c patricia.h vm
	$(CC) -pthread -std=c11 -Wall -Wextra -Werror $(CFLAGS) -DSNOS_FETCH_MAIN -DSNOS_PATRICIA -I../include $$(pkg-config --cflags json-c libcurl) fresh.c patricia.c ../build/libcvm.a $$(pkg-config --libs json-c libcurl) -o "$@"

$(OUT)/snos-c: snos.c headers.c pack.c pack.h cell.h verify.h vm
	$(CC) -pthread -std=c11 -Wall -Wextra -Werror $(CFLAGS) -I$(VM)/include $$(pkg-config --cflags $(PKGS)) $< headers.c pack.c $(VM)/build/libcvm.a $$(pkg-config --libs $(PKGS)) -o "$@"

NATIVE := os dispatch pack casm load_class registry loader snapshot index bundle output access fresh patricia host host_json empty block
OBJS := $(NATIVE:%=$(OUT)/%.o)
$(OUT)/%.o: %.c $(wildcard *.h ../blockifier/*.h ../include/*.h) vm
	$(CC) -pthread -std=c11 -Wall -Wextra -Werror $(CFLAGS) -I../include -I../blockifier -DSNOS_PATRICIA $$(pkg-config --cflags $(PKGS)) -c $< -o "$@"

$(OUT)/libsnos.a: $(OBJS)
	# Replacing members in place would retain objects removed from NATIVE.
	rm -f "$@.tmp"
	$(AR) rcs "$@.tmp" $(OBJS)
	mv "$@.tmp" "$@"

$(OUT)/test-os: test_os.c $(OUT)/libsnos.a
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -I../include $< "$(OUT)/libsnos.a" ../build/libcvm.a -pthread -lisal -lminizip -o "$@"

check: all $(OUT)/test-os
	python3 check.py "$(OUT)/snos-c" $(CASES)

# Prune a private copy of the installed adapter lock to the VM dependency.
# Reject any new package before compiling the test-only reference.
.PHONY: benchmark oracle
$(OUT)/reference: snos.c headers.c pack.c pack.h cell.h verify.h vm
	$(CC) -pthread -std=c11 -Wall -Wextra -Werror -DSNOS_REFERENCE_CODEC $(CFLAGS) -I../include $$(pkg-config --cflags $(PKGS)) $< headers.c pack.c ../build/libcvm.a $$(pkg-config --libs $(PKGS)) -o "$@"

oracle: vm
	mkdir -p "$(OUT)/oracle"
	cp baseline.rs "$(OUT)/oracle/"
	cp Cargo.toml.in "$(OUT)/oracle/Cargo.toml"
	cp "$(STWO)/tools/stwo-cairo-vm-adapter-rs/Cargo.lock" "$(OUT)/oracle/"
	env -u MAKEFLAGS cargo metadata --format-version=1 --manifest-path "$(OUT)/oracle/Cargo.toml" > /dev/null
	python3 check.py lock "$(OUT)/oracle/Cargo.lock"
	env -u MAKEFLAGS CARGO_TARGET_DIR="$(abspath $(OUT))/cargo" cargo build --release --locked --manifest-path "$(OUT)/oracle/Cargo.toml"

benchmark: all $(OUT)/reference $(OUT)/test-os oracle
	REFERENCE_CODEC="$(abspath $(OUT))/reference" RUST_REPLAY="$(abspath $(OUT))/cargo/release/snos-replay-baseline" python3 check.py "$(OUT)/snos-c" $(CASES)

.PHONY: prove prove-live prove-memory prove-memory-live
prove prove-live prove-memory prove-memory-live: all
	@test -n "$(JOB)" -a -n "$(PINNED_DIGEST)" -a -n "$(DEST)" || \
	    { echo 'Supply JOB=... PINNED_DIGEST=... DEST=...'; exit 2; }
	python3 check.py $@ "$(OUT)/snos-c" "$(JOB)" "$(PINNED_DIGEST)" "$(DEST)"

.PHONY: vm check-input check-host
$(OUT)/test_patricia: test_patricia.c patricia.c patricia.h account.h test_walk.h vm
	$(CC) -pthread -std=c11 $(CFLAGS) -Wall -Wextra -Werror -I../include test_patricia.c patricia.c ../build/libcvm.a $$(pkg-config --cflags --libs json-c) -o "$@"

check-input: $(OUT)/snos-fetch $(OUT)/test_patricia
	"$(OUT)/test_patricia"
	python3 test_fresh.py "$(OUT)/snos-fetch" "$(OUT)/test_patricia"

BF := ../blockifier
BF_LIBS = $(BF)/build/libblockifier.a $(BF)/build/cvm/lib/libcvm.a -pthread -lcrypto -ljson-c
BF_FLAGS = -std=c11 $(CFLAGS) -Wall -Wextra -Werror -I$(BF) -I$(BF)/build/cvm/include/cairo-vm-c -I../include

.PHONY: decoder
decoder: vm
	mkdir -p "$(OUT)"
	$(MAKE) -C $(BF) build/libblockifier.a CFLAGS="$(CFLAGS)"
	$(CC) $(BF_FLAGS) -DSNOS_HOST_MAIN host_json.c fresh.c $(BF_LIBS) -lcurl -o "$(OUT)/snos-decode"

check-host: decoder
	$(MAKE) -C $(BF) build/play.class build/account.class CFLAGS="$(CFLAGS)"
	$(CC) $(BF_FLAGS) host.c host_json.c test_host.c $(BF)/read_class.c $(BF_LIBS) -o $(BF)/build/test-snos
	cd $(BF) && ./build/test-snos

.PHONY: execute
execute: decoder
	$(CC) $(BF_FLAGS) -DSNOS_FETCH_MAIN -DSNOS_PATRICIA -DSNOS_EXECUTE fresh.c patricia.c host.c host_json.c empty.c $(BF_LIBS) -lcurl -o "$(OUT)/snos-execute"

.PHONY: io-bench
io-bench: $(OUT)/snos-c
	SNOS_IO_BENCH=1 python3 check.py "$(OUT)/snos-c" $(CASES)

.PHONY: native smoke fixtures
native: all execute $(OUT)/snos-prepare

$(OUT)/snos-prepare: prepare.c $(OUT)/libsnos.a decoder
	$(CC) $(BF_FLAGS) $< "$(OUT)/libsnos.a" $(BF_LIBS) -lcurl -lisal -lminizip -lzstd -o "$@"

.PHONY: check-snapshot check-stream
check-stream: $(OUT)/test-mainnet $(OUT)/snos-prepare
	@test -n "$(ORACLE)" || { echo 'Supply ORACLE=/path/to/tools/oracle/fixtures'; exit 2; }
	python3 -B test_stream.py "$<" "$(OUT)/snos-prepare" "$(ORACLE)"

$(OUT)/test-index: test_index.c $(OUT)/libsnos.a decoder
	$(CC) $(BF_FLAGS) $< "$(OUT)/libsnos.a" $(BF_LIBS) -lcurl -lisal -lminizip -lzstd -o "$@"

check-snapshot: $(OUT)/test-mainnet $(OUT)/snos-prepare $(OUT)/test-index
	@test -n "$(ORACLE)" || { echo 'Supply ORACLE=/path/to/tools/oracle/fixtures'; exit 2; }
	python3 -B test_snapshot.py "$<" "$(OUT)/snos-prepare" "$(ORACLE)" "$(OUT)/test-index"
smoke: native check-transport check-classes $(OUT)/test_patricia
	$(CC) $(BF_FLAGS) test_block.c "$(OUT)/libsnos.a" $(BF_LIBS) -lcurl -lisal -lminizip -o "$(OUT)/test-block"
	"$(OUT)/test-block"
	python3 -B -c 'import json, test_fresh; print(json.dumps(test_fresh.empty_input("$(OUT)/test_patricia", True)))' > "$(OUT)/test-batch.json"
	"$(OUT)/test-block" "$(OUT)/test-batch.json"
	$(CC) $(BF_FLAGS) test_dispatch.c "$(OUT)/libsnos.a" $(BF_LIBS) -lcurl -lisal -lminizip -o "$(OUT)/test-dispatch"
	"$(OUT)/test-dispatch"
	$(CC) $(BF_FLAGS) test_dispatch_block.c "$(OUT)/libsnos.a" $(BF_LIBS) -lcurl -lisal -lminizip -o "$(OUT)/test-dispatch-block"
	"$(OUT)/test-dispatch-block" "$(OUT)/test-batch.json"

PIN := a0edecd5d56af894b039350716bdc2fb9f5996e2
# Network access is explicit. Never reset an existing checkout.
fixtures:
	@test ! -e "$(STWO)" || { echo "STWO already exists, pick another directory"; exit 2; }
	git clone --filter=blob:none --no-checkout https://github.com/starknet-innovation/stwo-zig "$(STWO)"
	git -C "$(STWO)" sparse-checkout set vectors/starknet/mainnet tools/stwo-cairo-vm-adapter-rs
	git -C "$(STWO)" checkout --detach $(PIN)

.PHONY: check-account-live
check-account-live: vm
	$(CC) -pthread $(CFLAGS) -std=c11 -Wall -Wextra -Werror -I../include -DSNOS_PATRICIA test_account.c fresh.c patricia.c ../build/libcvm.a $$(pkg-config --cflags --libs json-c libcurl) -o "$(OUT)/test-account"
	"$(OUT)/test-account"

# A relocatable static SDK. pkg-config resolves our three archives by
# absolute path so a system-wide VM cannot silently replace this build.
SDK = $(OUT)/sdk
SNOS_HEADERS := snos_sdk.h snos.h os.h dispatch.h casm.h load_class.h registry.h loader.h \
                snapshot.h index.h bundle.h output.h access.h fresh.h account.h empty.h host.h host_json.h patricia.h
VM_HEADERS := builtin.h curve.h cvm.h decode.h engine.h felt.h hint.def hints.h starknet_0_14_4.h
BF_HEADERS := parallel.h candidate.h blockifier.h tx.h fee.h bouncer.h state.h
SDK_TOOLS := snos-fetch snos-c snos-execute snos-decode snos-prepare
SDK_LIBS = $(OUT)/libsnos.a $(BF)/build/libblockifier.a $(BF)/build/cvm/lib/libcvm.a
.PHONY: sdk check-sdk
sdk: native
	mkdir -p "$(SDK)/include/snos" "$(SDK)/lib/pkgconfig" "$(SDK)/bin"
	cp $(SNOS_HEADERS) $(addprefix $(BF)/build/cvm/include/cairo-vm-c/,$(VM_HEADERS)) \
	   $(addprefix $(BF)/,$(BF_HEADERS)) "$(SDK)/include/snos/"
	cp $(SDK_LIBS) "$(SDK)/lib/"
	cp $(addprefix $(OUT)/,$(SDK_TOOLS)) "$(SDK)/bin/"
	cp snos-c.pc "$(SDK)/lib/pkgconfig/"

check-sdk: sdk
	cp test_block.c "$(SDK)/client.c"
	cd "$(SDK)" && export PKG_CONFIG_PATH="$$PWD/lib/pkgconfig:$$PKG_CONFIG_PATH" && \
	    $(CC) -std=c11 $(CFLAGS) -Wall -Wextra -Werror client.c $$(pkg-config --cflags --libs snos-c) -o client && ./client
	cp test_dispatch.c "$(SDK)/client.c"
	cd "$(SDK)" && export PKG_CONFIG_PATH="$$PWD/lib/pkgconfig:$$PKG_CONFIG_PATH" && \
	    $(CC) -std=c11 $(CFLAGS) -Wall -Wextra -Werror client.c $$(pkg-config --cflags --libs snos-c) -o client && ./client
	cp test_sdk.cpp "$(SDK)/client.cpp"
	cd "$(SDK)" && export PKG_CONFIG_PATH="$$PWD/lib/pkgconfig:$$PKG_CONFIG_PATH" && \
	    $(CXX) -std=c++17 $(CXXFLAGS) $(filter -fsanitize=% -fno-sanitize-recover=% -no-pie,$(CFLAGS)) -Wall -Wextra -Werror client.cpp $$(pkg-config --cflags --libs snos-c) -o client && ./client
	rm -f "$(SDK)/client.c" "$(SDK)/client.cpp" "$(SDK)/client"

.PHONY: check-transport
check-transport: vm
	$(CC) -std=c11 $(CFLAGS) -Wall -Wextra -Werror -I../include test_frozen.c ../build/libcvm.a -o "$(OUT)/test-frozen"
	"$(OUT)/test-frozen"
	$(CC) -pthread -std=c11 $(CFLAGS) -Wall -Wextra -Werror -I../include test_verify.c ../build/libcvm.a -o "$(OUT)/test-verify"
	"$(OUT)/test-verify"
	$(CC) -std=c11 $(CFLAGS) -Wall -Wextra -Werror -I../include $$(pkg-config --cflags libisal minizip) test_pack.c pack.c -pthread $$(pkg-config --libs libisal minizip) -o "$(OUT)/test-pack"
	"$(OUT)/test-pack"

.PHONY: check-classes check-mainnet check-mainnet-live check-window check-witness
check-classes: native $(OUT)/test-index
	$(CC) $(BF_FLAGS) test_output.c "$(OUT)/libsnos.a" $(BF_LIBS) -lzstd -o "$(OUT)/test-output"
	"$(OUT)/test-output"
	"$(OUT)/test-index"
	$(CC) $(BF_FLAGS) test_load_class.c "$(OUT)/libsnos.a" $(BF_LIBS) -o "$(OUT)/test-load-class"
	"$(OUT)/test-load-class" ../examples/hello.casm.json ../examples/account.casm.json
	$(CC) $(BF_FLAGS) test_loader.c "$(OUT)/libsnos.a" $(BF_LIBS) -lcurl -lisal -lminizip -o "$(OUT)/test-loader"
	"$(OUT)/test-loader"
	$(CC) $(BF_FLAGS) test_snapshot.c "$(OUT)/libsnos.a" $(BF_LIBS) -lcurl -lisal -lminizip -o "$(OUT)/test-snapshot"
	"$(OUT)/test-snapshot"
	"$(OUT)/snos-prepare" --help
	python3 -B test_prepare.py "$(OUT)/snos-prepare"
	$(CC) $(BF_FLAGS) test_casm.c "$(OUT)/libsnos.a" $(BF_LIBS) -o "$(OUT)/test-casm"
	python3 -B test_casm.py "$(OUT)/test-casm"

# Trusted, independently pinned parent inputs. No Rust toolchain required.
$(OUT)/test-mainnet: test_mainnet.c test_walk.h native
	$(CC) $(BF_FLAGS) $< "$(OUT)/libsnos.a" $(BF_LIBS) -lcurl -lisal -lminizip -o "$@"

check-window: ARG = --window
check-witness: ARG = --witness
check-mainnet-live: ARG = --live
check-mainnet check-mainnet-live check-window check-witness: $(OUT)/test-mainnet
	@test -n "$(ORACLE)" || { echo 'Supply ORACLE=/path/to/tools/oracle/fixtures'; exit 2; }
	python3 -B test_mainnet.py "$<" "$(ORACLE)" $(ARG)

# Public, offline checks. Archive qualification additionally requires
# the pinned local mainnet fixture directory. Neither target uses RPC.
.PHONY: check-native check-archive
check-native: smoke check-sdk check-input check-host
check-archive: check-native check-mainnet check-window check-witness check-snapshot check-stream

.PHONY: check-paths
check-paths: export SNOS_CHECK_PATHS = 1
check-paths: check-witness

# Package only the installed interface, even when reusing a build directory.
SDK_ARCHIVE = $(OUT)/snos-c-sdk.tar.gz
SDK_PACKAGE = "$(SDK)" "$(SDK_ARCHIVE)" lib/pkgconfig/snos-c.pc \
              $(addprefix include/snos/,$(SNOS_HEADERS) $(VM_HEADERS) $(BF_HEADERS)) \
              $(addprefix lib/,$(notdir $(SDK_LIBS))) $(addprefix bin/,$(SDK_TOOLS))
.PHONY: dist check-dist
dist: sdk
	python3 -B package_sdk.py $(SDK_PACKAGE)

check-dist: dist
	python3 -B package_sdk.py --check $(SDK_PACKAGE)
	cd "$(OUT)" && sha256sum -c --strict snos-c-sdk.tar.gz.sha256
	@set -eu; dest=$$(mktemp -d); trap 'rm -rf "$$dest"' EXIT; \
	    dest=$$(cd "$$dest" && pwd); \
	    tar -xzf "$(SDK_ARCHIVE)" -C "$$dest"; cd "$$dest/snos-c-sdk"; \
	    sha256sum -c --strict --quiet SHA256SUMS; \
	    export PKG_CONFIG_PATH="$$PWD/lib/pkgconfig:$${PKG_CONFIG_PATH:-}"; \
	    test "$$(pkg-config --variable=pcfiledir snos-c)" = "$$PWD/lib/pkgconfig"; \
	    flags=$$(pkg-config --cflags --libs snos-c); \
	    $(CC) -std=c11 $(CFLAGS) -Wall -Wextra -Werror test_block.c $$flags -o client; ./client; \
	    $(CXX) -std=c++17 $(CXXFLAGS) $(filter -fsanitize=% -fno-sanitize-recover=% -no-pie,$(CFLAGS)) \
	        -Wall -Wextra -Werror test_sdk.cpp $$flags -o cpp-client; ./cpp-client; \
	    bin/snos-prepare --help >/dev/null; echo "Relocated SNOS-C SDK passed"
