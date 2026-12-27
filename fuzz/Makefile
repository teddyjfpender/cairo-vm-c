# make -C fuzz MODE=fuzz|replay|cover [WIDE=1] [SAN=memory] NAME ...
# run.py calls this. Each combination has its own folder below build/fuzz.
MODE ?= fuzz
SAN ?= address,undefined
CLANG ?= clang
CARGO ?= cargo
ROOT := $(abspath ..)
OUT := $(ROOT)/build/fuzz/$(MODE)$(if $(WIDE),-wide)$(if $(findstring memory,$(SAN)),-memory)
TARGETS = load class legacy host tree field dict relocate diff

# The carry loops have a portable form, as compiled by GCC, and a wide one.
# The flags of the build that the benchmark calls tuned, where the CPU has them.
WIDER = $(if $(filter x86_64,$(shell uname -m)),-march=x86-64-v3 -madx)
VARIANT = $(if $(WIDE),-DCVM_USE_INT128 $(WIDER),-DCVM_PORTABLE_CARRY)
FLAGS = -std=c89 -pedantic-errors -Wall -Wextra -Werror -g -I$(ROOT)/include -I$(ROOT)/src \
	-I$(ROOT)/examples -I$(ROOT)/tests \
	$(VARIANT) -DCVM_AUDIT_LOOP -DCVM_OWN_BLOCKS $(FLAGS_$(MODE))
CHECKS = -fsanitize=$(SAN) -fno-sanitize-recover=all -fno-omit-frame-pointer
FLAGS_fuzz = -O2 -fsanitize=fuzzer-no-link $(CHECKS)
FLAGS_replay = -O1 -fsanitize=undefined -fno-sanitize-recover=all
FLAGS_cover = -O1 -fprofile-instr-generate -fcoverage-mapping
LINK_fuzz = -fsanitize=fuzzer $(CHECKS)
LINK_replay = -fsanitize=undefined
LINK_cover = -fprofile-instr-generate

LIB = $(patsubst $(ROOT)/src/%.c,$(OUT)/vm-%.o,$(wildcard $(ROOT)/src/*.c)) \
	$(OUT)/guard.o $(OUT)/input.o $(OUT)/program.o
MAIN = $(if $(filter fuzz,$(MODE)),,$(OUT)/replay.o)
HEADERS = $(wildcard $(ROOT)/include/* $(ROOT)/src/*.h $(ROOT)/examples/*.h $(ROOT)/tests/*.h *.h) Makefile
PROFILE ?= $(if $(filter replay,$(MODE)),dev,release)
PEER = $(ROOT)/build/fuzz/peer/$(if $(filter dev,$(PROFILE)),debug,$(PROFILE))/libpeer.a

.SECONDARY: $(OUT)/contract.o $(OUT)/shown.o $(LIB) $(MAIN) $(TARGETS:%=$(OUT)/%.o)
.PHONY: all peer $(TARGETS)
all: $(TARGETS)
$(TARGETS): %: $(OUT)/%
$(OUT):
	mkdir -p $@
$(OUT)/vm-store.o: FLAGS += -Dcvm_new=packed_new -Dcvm_free=packed_free -Dcvm_shape=packed_shape \
	-Dcvm_clear=packed_clear
$(OUT)/vm-%.o: $(ROOT)/src/%.c $(HEADERS) | $(OUT)
	$(CLANG) $(FLAGS) -c $< -o $@
$(OUT)/%.o: %.c $(HEADERS) | $(OUT)
	$(CLANG) $(FLAGS) -c $< -o $@
$(OUT)/%: $(OUT)/%.o $(LIB) $(MAIN)
	$(CLANG) $(LINK_$(MODE)) $^ $(LIBS) -lm -o $@

# The small contracts and the checks of make check.
$(OUT)/%.o: $(ROOT)/tests/%.c $(HEADERS) | $(OUT)
	$(CLANG) $(FLAGS) -c $< -o $@
$(OUT)/host $(OUT)/tree: $(OUT)/contract.o $(OUT)/shown.o

# Only the comparison links Rust: the stock cairo-vm behind a small C API.
$(OUT)/diff: $(PEER)
$(OUT)/diff: LIBS = $(PEER) -lpthread $(if $(filter Linux,$(shell uname)),-ldl)
peer $(PEER): $(wildcard peer/src/*.rs) peer/Cargo.toml peer/Cargo.lock
	$(CARGO) build --profile $(PROFILE) --locked $(CARGOFLAGS) --manifest-path peer/Cargo.toml \
		--target-dir $(ROOT)/build/fuzz/peer
