# Standalone VM clients do not need OpenSSL. The transaction host uses it
# for the secp256k1/secp256r1 and SHA compression syscalls.
BF_SRC = candidate call execute syscalls meter fee state tx crypto bouncer
BF_OBJ = $(BF_SRC:%=build/bf-%.o)
BF_HDR = $(wildcard blockifier/*.h)
BF_TESTS = $(addprefix build/test-bf-,state tx fee crypto bouncer execute invalid)
BF_LIBS = build/libblockifier.a build/libcvm.a -lcrypto
.PHONY: blockifier check-blockifier
blockifier: build/libblockifier.a build/libblockifier.so
build/bf-%.o: blockifier/%.c $(BF_HDR) $(HDR) blockifier/build.mk build/.flags | build
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(WARN) -fPIC -c $< -o $@
build/libblockifier.a: $(BF_OBJ)
	$(AR) rcs $@ $^
build/libblockifier.so: $(BF_OBJ) build/libcvm.a
	$(CC) $(CFLAGS) -shared $^ -lcrypto -o $@
build/test-bf-%: blockifier/test_%.c build/libblockifier.a build/libcvm.a $(BF_HDR)
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(WARN) $< $(BF_LIBS) -o $@
check-blockifier: $(BF_TESTS)
	@set -e; for t in $(BF_TESTS); do echo "$$t"; ./$$t; done
build/bf-oracle.so: blockifier/oracle/driver.c $(BF_HDR) build/libblockifier.a build/libcvm.a
	$(CC) $(CPPFLAGS) -Iblockifier $(CFLAGS) $(WARN) -UNDEBUG -shared -fPIC $< $(BF_LIBS) -o $@

.PHONY: sanitize-blockifier
sanitize-blockifier:
	UBSAN_OPTIONS=halt_on_error=1 $(MAKE) check-blockifier CFLAGS="$(SANFLAGS)"

.PHONY: check-signed check-candidate
check-signed: all blockifier
	python3 -B blockifier/signed/run.py --built
check-candidate: blockifier
	cargo test --offline --manifest-path bindings/rust/Cargo.toml --features blockifier
