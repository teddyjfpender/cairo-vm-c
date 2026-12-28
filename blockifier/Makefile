# The transaction executor. It needs OpenSSL and cairo-vm-c, of which it sees only
# what `make install` gives to any program: the headers in build/cvm, and libcvm.a.
# CVM is a checkout of cairo-vm-c. Outside of it: make CVM=../cairo-vm-c check
CVM ?= ..
CC ?= cc
AR ?= ar
CFLAGS ?= -O3
PYTHON ?= python3 -B
WARN = -std=c89 -pedantic-errors -Wall -Wextra -Werror -Wcast-qual
CRYPTO_CFLAGS ?= $(patsubst -I%,-isystem %,$(shell pkg-config --cflags libcrypto 2>/dev/null))
CRYPTO_LIBS ?= -pthread $(shell pkg-config --libs libcrypto 2>/dev/null || echo -lcrypto)
PUBLIC = build/cvm/include/cairo-vm-c
CPPFLAGS += -pthread -I$(PUBLIC) -I. $(CRYPTO_CFLAGS)
SRC = candidate call execute fee state tx permute crypto bouncer revert_text parallel
OBJ = $(SRC:%=build/%.o)
HDR = $(wildcard *.h)
TESTS = $(addprefix build/test-,state publish tx fee crypto bouncer admission execute invalid calls parallel threads mixed legacy)
LIBS = build/libblockifier.a build/cvm/lib/libcvm.a $(CRYPTO_LIBS)
# For the scripts that compile a driver.
TOOLS = CC="$(CC)" CFLAGS="$(CFLAGS)" CRYPTO_CFLAGS="$(CRYPTO_CFLAGS)" CRYPTO_LIBS="$(CRYPTO_LIBS)"
.PHONY: all clean check results sanitize compare mutations FORCE
all: build/libblockifier.a build/libblockifier.so

# Install cairo-vm-c next to the objects. Copy only what changed, so that nothing
# is compiled again without need.
FORCE:
build/cvm/.installed: FORCE
	@rm -rf build/new && mkdir -p build/cvm
	@$(MAKE) -s -C "$(CVM)" install PREFIX=/cvm DESTDIR="$(CURDIR)/build/new" CC="$(CC)" CFLAGS="$(CFLAGS)"
	@printf '%s\n' '$(CC)' '$(CPPFLAGS)' '$(CFLAGS)' '$(WARN)' > build/new/cvm/.installed
	@diff -rq build/new/cvm build/cvm >/dev/null || { rm -rf build/cvm && mv build/new/cvm build/cvm; }
	@rm -rf build/new

build/revert_text.o: $(CVM)/examples/revert_text.c $(CVM)/examples/revert_text.h Makefile build/cvm/.installed
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Drevert_text=bf_revert_text -Dvalidation_text=bf_validation_text -fPIC -c $< -o $@
build/%.o: %.c $(HDR) Makefile build/cvm/.installed
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIC -c $< -o $@
build/libblockifier.a: $(OBJ)
	rm -f $@
	$(AR) rcs $@ $^
build/libblockifier.so: $(OBJ)
	$(CC) $(CFLAGS) -shared $^ build/cvm/lib/libcvm.a $(CRYPTO_LIBS) -o $@
# Play is a contract whose arguments are a script. It makes any tree of calls.
build/%.class: fixtures/%.casm.json.gz casm.py build/libblockifier.so
	$(PYTHON) casm.py $< > $@.tmp && mv $@.tmp $@
build/test-calls build/test-parallel build/test-mixed: build/test-%: test_%.c read_class.c read_class.h build/play.class build/account.class build/libblockifier.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< read_class.c $(LIBS) -o $@
build/test-threads: test_threads.c parallel.c test_parallel.c read_class.c read_class.h build/play.class build/account.class build/libblockifier.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -DBF_TEST_THREADS test_threads.c test_parallel.c read_class.c $(LIBS) -o $@
# The VM's own test of Cairo 0, on classes that legacy/compile.py here has read.
LEGACY = $(CVM)/tests/legacy
build/legacy_cases.h: legacy/compile.py legacy/hints.json legacy/constants.json $(wildcard $(LEGACY)/fixtures/*.json) | build/cvm/.installed
	$(PYTHON) legacy/compile.py $(LEGACY)/fixtures > $@.tmp && mv $@.tmp $@
build/test-legacy: $(LEGACY).c build/legacy_cases.h build/cvm/.installed
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Ibuild -I$(CVM)/examples $< $(CVM)/examples/revert_text.c build/cvm/lib/libcvm.a -o $@
build/test-%: test_%.c build/libblockifier.a $(HDR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< $(LIBS) -o $@
# The C half of the comparison in oracle/.
build/genesis.so: legacy/replay.c build/libblockifier.a $(HDR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -shared -fPIC $< $(LIBS) -o $@
build/bf-oracle.so: oracle/driver.c build/libblockifier.a $(HDR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -UNDEBUG -shared -fPIC $< $(LIBS) -o $@
# Only the promised part of cairo-vm-c, and the tests.
check: all $(TESTS)
	$(PYTHON) check_public.py
	$(PYTHON) oracle/test_acceptance.py
	$(PYTHON) oracle/test_mixed.py
	$(PYTHON) oracle/test_four.py
	$(PYTHON) oracle/test_patricia.py
	$(PYTHON) oracle/test_span.py
	$(PYTHON) legacy/test_messages.py
	$(PYTHON) poseidon_keys.py --check
	@set -e; for t in $(TESTS); do echo "$$t"; ./$$t; done
	$(TOOLS) $(PYTHON) signed/run.py --built
	$(TOOLS) $(PYTHON) signed/run.py --built --history
# The stored measurements again from their samples. The goals of the speed work are
# no condition here: four.py also says which ones were missed.
SPEED = oracle/results/speed
results:
	$(PYTHON) oracle/check_speed.py
	$(PYTHON) oracle/four.py $(SPEED)/crossed.json --crossed || test $$? = 1
	$(PYTHON) oracle/four.py $(SPEED)/confirmation.json --final-only || test $$? = 1
	$(PYTHON) oracle/four.py $(SPEED)/dispatch.json --final-only --trials 1 || test $$? = 1
	$(PYTHON) oracle/final_pair.py $(SPEED)/final-pair.json
# A separate Linux diagnostic. The ordinary binaries have no counters or
# extra clock reads. The smoke test checks work and outputs, never time.
PROFILE_WRAP = bf_cached_hash bf_invoke cvm_worker_call bf_session_run_capture \
 bf_state_preprocess bf_fee_compute_at bf_bouncer_try bf_overlay_conflict \
 bf_overlay_publish bf_bouncer_finalize bf_state_os_reads bf_state_diff bf_state_compressed_diff
.PHONY: profile
build/test-profile: oracle/profile.c oracle/work.c test_parallel.c read_class.c read_class.h \
 build/play.class build/account.class build/libblockifier.a $(HDR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -Werror $< read_class.c \
	    $(foreach f,$(PROFILE_WRAP),-Wl,--wrap=$(f)) $(LIBS) -o $@
profile: build/test-profile
	@set -e; for case in independent heavy shared single; do \
	    for width in 1 4; do ./$< $$case $$width; done; \
	done
ifeq ($(shell uname -s),Linux)
check: profile
endif

# Do the tests notice a mistake? This plants some.
mutations: check
	$(TOOLS) SRC="$(SRC)" $(PYTHON) mutations.py
# With GCC on Linux. Python itself has no sanitizer, so it loads the runtime first.
SANFLAGS = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
SANPYTHON = env ASAN_OPTIONS=detect_leaks=0 LD_PRELOAD=$(shell gcc -print-file-name=libasan.so) python3 -B
sanitize:
	$(MAKE) check CC=gcc CFLAGS="$(SANFLAGS)" PYTHON="$(SANPYTHON)"
# The parallel executor under ThreadSanitizer, then with a race planted in it. The classes
# come from an ordinary build, because Python cannot load a library with this sanitizer.
# On Linux it may need: sysctl vm.mmap_rnd_bits=28
RACE = CC=clang CFLAGS="-O1 -g -fsanitize=thread"
CLASSES = build/play.class build/account.class
.PHONY: race
race:
	$(MAKE) $(CLASSES)
	$(MAKE) $(CLASSES:%=-o %) $(RACE) build/test-parallel build/test-threads build/test-mixed
	./build/test-parallel
	./build/test-threads
	./build/test-mixed 400
	$(TOOLS) $(RACE) SRC="$(SRC)" $(PYTHON) mutations.py --race
# The same transactions on the published Rust Blockifier. This builds it with cargo.
compare: all
	$(TOOLS) $(PYTHON) oracle/public.py
clean:
	rm -rf build

# Optional verification uses the same pinned compilers as the VM.
.PHONY: proofs
proofs:
	PATH="$(abspath $(CVM))/build/tools/bin:$$PATH" lean Serial.lean
	$(PYTHON) -I formal/check.py
