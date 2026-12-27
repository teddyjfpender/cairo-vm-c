# The transaction executor. It needs OpenSSL and cairo-vm-c, of which it sees only
# what `make install` gives to any program: the headers in build/cvm, and libcvm.a.
# CVM is a checkout of cairo-vm-c. Outside of it: make CVM=../cairo-vm-c check
CVM ?= ..
CC ?= cc
AR ?= ar
CFLAGS ?= -O3
WARN = -std=c89 -pedantic-errors -Wall -Wextra -Werror -Wcast-qual
CRYPTO_CFLAGS ?= $(patsubst -I%,-isystem %,$(shell pkg-config --cflags libcrypto 2>/dev/null))
CRYPTO_LIBS ?= $(shell pkg-config --libs libcrypto 2>/dev/null || echo -lcrypto)
PUBLIC = build/cvm/include/cairo-vm-c
CPPFLAGS += -I$(PUBLIC) -I. $(CRYPTO_CFLAGS)
SRC = candidate call execute fee state tx permute crypto bouncer
OBJ = $(SRC:%=build/%.o)
HDR = $(wildcard *.h)
TESTS = $(addprefix build/test-,state tx fee crypto bouncer execute invalid calls)
LIBS = build/libblockifier.a build/cvm/lib/libcvm.a $(CRYPTO_LIBS)
.PHONY: all clean check mutations FORCE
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

build/%.o: %.c $(HDR) Makefile build/cvm/.installed
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIC -c $< -o $@
build/libblockifier.a: $(OBJ)
	rm -f $@
	$(AR) rcs $@ $^
build/libblockifier.so: $(OBJ)
	$(CC) $(CFLAGS) -shared $^ build/cvm/lib/libcvm.a $(CRYPTO_LIBS) -o $@
# Play is a contract whose arguments are a script. It makes any tree of calls.
build/%.class: fixtures/%.casm.json.gz casm.py build/libblockifier.so
	python3 -B casm.py $< > $@.tmp && mv $@.tmp $@
build/test-calls: test_calls.c read_class.c read_class.h build/play.class build/account.class build/libblockifier.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) test_calls.c read_class.c $(LIBS) -o $@
build/test-%: test_%.c build/libblockifier.a $(HDR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< $(LIBS) -o $@
# Only the promised part of cairo-vm-c, and the tests.
check: all $(TESTS)
	python3 -B check_public.py
	python3 -B poseidon_keys.py --check
	@set -e; for t in $(TESTS); do echo "$$t"; ./$$t; done
	CC="$(CC)" CRYPTO_CFLAGS="$(CRYPTO_CFLAGS)" CRYPTO_LIBS="$(CRYPTO_LIBS)" python3 -B signed/run.py --built
# Do the tests notice a mistake? This plants some.
mutations: check
	CC="$(CC)" SRC="$(SRC)" CRYPTO_CFLAGS="$(CRYPTO_CFLAGS)" CRYPTO_LIBS="$(CRYPTO_LIBS)" python3 -B mutations.py
clean:
	rm -rf build
