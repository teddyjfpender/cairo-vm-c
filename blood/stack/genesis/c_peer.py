"""Replay and time the pinned SN_MAIN blocks 0..99 using build/genesis.so.

First verify receipts, traces, diffs and roots with the legacy replay verifier.
Every subsequent pass starts at empty state. Check every native call, message,
step count and block diff against the verified pass outside the clock.
"""
import argparse
from contextlib import contextmanager
import ctypes as c
import json
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

from prepare import ROOT, load
import replay as legacy

BF = ROOT / "blockifier"
OUTPUT_BYTES = 4096  # Overflow is a hard error, even during the initial verification.

# Keep Python off the clock. This single-threaded bridge records the exact
# callback arguments, including lengths, before the VM releases them.
DRIVER = r"""
#define _POSIX_C_SOURCE 200809L
#include "execute_internal.h"
#include <string.h>
#include <time.h>
#include <stdint.h>

typedef void (*Trace)(size_t, const Felt *, const Felt *, const Felt *, size_t,
                      const Felt *, size_t);
typedef void (*Message)(const Felt *, const Felt *, const Felt *, size_t);
typedef struct { Felt hashes[3]; CvmClass *images[3]; } GenesisClasses;
extern BfExecutor *genesis_block_cached(CvmEngine *, BfState *, GenesisClasses *,
                                 unsigned long, unsigned long, int, BfScratch *);

/* Each driver has one engine and runs serially. Preserve the worker and
 * allocation capacity across heights. Each block still has a fresh context
 * and each replay gets its own empty BfState. */
static BfScratch slot;
void release_worker(void)
{
    bf_destroy(slot.idle);
    slot.idle = NULL;
}
extern int genesis_transaction(BfExecutor *, int, const Felt *, size_t, size_t,
                               Trace, Message, size_t *);

typedef struct { int deploy; const Felt *words; size_t n, sig; } Tx;
typedef struct { size_t used; unsigned char data[OUTPUT_BYTES]; } Output;
static Output *out;
static Trace verify_trace;
static Message verify_message;

static void append(const void *src, size_t n)
{
    if (!n) return;
    if (out->used > sizeof out->data || n > sizeof out->data - out->used) {
        out->used = sizeof out->data + 1;
        return;
    }
    memcpy(out->data + out->used, src, n);
    out->used += n;
}

static void trace(size_t parent, const Felt *a, const Felt *b, const Felt *args,
                  size_t n, const Felt *result, size_t k)
{
    append("C", 1);
    append(&parent, sizeof parent);
    append(a, sizeof *a);
    append(b, sizeof *b);
    append(&n, sizeof n);
    append(args, n * sizeof *args);
    append(&k, sizeof k);
    append(result, k * sizeof *result);
    if (verify_trace) verify_trace(parent, a, b, args, n, result, k);
}

static void message(const Felt *from, const Felt *to, const Felt *data, size_t n)
{
    append("M", 1);
    append(from, sizeof *from);
    append(to, sizeof *to);
    append(&n, sizeof n);
    append(data, n * sizeof *data);
    if (verify_message) verify_message(from, to, data, n);
}

int capture(BfExecutor *e, const Tx *tx, Output *dest, Trace t, Message m, size_t *steps)
{
    out = dest;
    out->used = 0;
    verify_trace = t;
    verify_message = m;
    if (!genesis_transaction(e, tx->deploy, tx->words, tx->n, tx->sig, trace, message,
                             steps)) return 0;
    append(steps, sizeof *steps);
    return out->used <= sizeof out->data;
}

/* Legacy RPC traces omit selectors and the Python callback has no selector
 * argument. Read the actual receipt before the next transaction begins. */
const Felt *selector_at(const BfExecutor *e, size_t index)
{
    if (index >= e->receipt.ncalls) return NULL;
    return &e->receipt.calls[index].selector;
}

static uint64_t now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return 0;
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

/* Leave the block open for a diff check off the clock. */
BfExecutor *execute(CvmEngine *engine, BfState *state, GenesisClasses *classes,
                    unsigned long height, unsigned long timestamp,
                    const Tx *txs, size_t n, Output *results, uint64_t *ns)
{
    size_t i, steps;
    uint64_t start = now(), end;
    BfExecutor *e = genesis_block_cached(engine, state, classes, height, timestamp, 0, &slot);
    if (!e) return NULL;
    if (bf_state_begin(state) != 1) goto failed;
    for (i = 0; i < n; ++i) {
        if (!capture(e, txs + i, results + i, NULL, NULL, &steps)) goto failed;
    }
    end = now();
    if (!start || end <= start) goto failed;
    *ns = end - start;
    return e;
failed:
    bf_destroy(e);
    return NULL;
}

int finish(BfExecutor *e, BfState *state, uint64_t *ns)
{
    uint64_t start = now(), end;
    int ok = bf_state_commit(state);
    bf_destroy(e);
    end = now();
    if (ok != 1 || !start || end < start) return 0;
    *ns += end - start;
    return 1;
}
"""


class Tx(c.Structure):
    _fields_ = [("deploy", c.c_int), ("words", legacy.WORDS),
                ("n", c.c_size_t), ("sig", c.c_size_t)]


class Output(c.Structure):
    _fields_ = [("used", c.c_size_t), ("data", c.c_ubyte * OUTPUT_BYTES)]


def driver():
    with tempfile.TemporaryDirectory() as tmp:
        so = Path(tmp) / "clock.so"
        subprocess.run([*shlex.split(os.getenv("CC", "cc")), *shlex.split(os.getenv("CFLAGS", "-O3")),
                        "-std=c11", "-Wall", "-Wextra", "-Werror", "-fPIC", "-shared",
                        f"-DOUTPUT_BYTES={OUTPUT_BYTES}", "-Ibuild/cvm/include/cairo-vm-c", "-I.",
                        "-x", "c", "-", "-x", "none",
                        BF / "build/genesis.so", "-o", so], cwd=BF, check=True, text=True, input=DRIVER)
        lib = c.CDLL(str(so))
    ptr, size, ns = legacy.PTR, c.c_size_t, c.POINTER(c.c_uint64)
    lib.capture.argtypes = [ptr, c.POINTER(Tx), c.POINTER(Output),
                            legacy.TRACE, legacy.MESSAGE, c.POINTER(size)]
    lib.selector_at.argtypes = [ptr, size]
    lib.selector_at.restype = legacy.WORDS
    lib.execute.restype = ptr
    lib.execute.argtypes = [ptr, ptr, ptr, c.c_ulong, c.c_ulong, c.POINTER(Tx),
                            size, c.POINTER(Output), ns]
    lib.release_worker.argtypes = []
    lib.release_worker.restype = None
    lib.finish.argtypes = [ptr, ptr, ns]
    return lib


@contextmanager
def engine():
    lib = legacy.library()
    handle = legacy.PTR()
    legacy.same(lib.cvm_engine_create(lib.cvm_abi_version(), 1, c.byref(handle)), 0, "create engine")
    try:
        yield lib, handle
    finally:
        lib.cvm_engine_destroy(handle)


def expected_diff(record):
    diff = record["update"]["state_diff"]
    writes = [(0, row["address"], cell["key"], cell["value"])
              for row in diff["storage_diffs"] for cell in row["storage_entries"]]
    classes = [(2, row["address"], "", row["class_hash"]) for row in diff["deployed_contracts"]]
    for key, rows in diff.items():
        if key not in ("storage_diffs", "deployed_contracts"):
            legacy.same(rows, [], key)
    return sorted(writes + classes)


class Capture:
    """Keep the exact input words built by legacy.replay_transaction."""
    def __init__(self, native, n):
        self.native = native
        self.txs = (Tx * n)()
        self.outputs = (Output * n)()
        self.next = 0

    def genesis_transaction(self, executor, deploy, words, n, sig, trace, message, steps):
        i = self.next
        self.next += 1
        self.txs[i] = Tx(deploy, words, n, sig)
        return self.native.capture(executor, self.txs[i], self.outputs[i], trace, message, steps)


def verify(lib, native, handle, classes, state, archive, pair, details):
    check = legacy.commitments(pair)
    batches = []
    steps = calls = messages = txs = 0
    for height in range(100):
        record = archive[f"{height:04}.json"]
        block = record["block"]
        legacy.same(block["block_number"], height, "height")
        executor = lib.genesis_block(handle, state, c.byref(classes), height, block["timestamp"], 0)
        if not executor:
            raise RuntimeError("create executor")
        try:
            legacy.same(lib.bf_state_begin(state), 1, "begin block")
            batch = Capture(native, len(block["transactions"]))
            rows = zip(block["transactions"], record["hashes"]["transactions"], record["traces"],
                       strict=True)
            for i, (item, tx_hash, trace) in enumerate(rows):
                if trace is None:
                    raise ValueError(f"missing trace at block {height} tx {i}")
                s, n, m = legacy.replay_transaction(batch, executor, item, tx_hash, trace, height, i)
                if details is not None:
                    selectors = [legacy.value(native.selector_at(executor, j)[0]) for j in range(n)]
                    details.append((s, selectors))
                steps += s
                calls += n
                messages += m
                txs += 1
            diff = legacy.compare_diff(lib, state, record["update"]["state_diff"], height)
            check(record, diff)
            legacy.same(lib.bf_state_commit(state), 1, "commit block")
            batches.append((block["timestamp"], batch.txs, bytes(batch.outputs), sorted(diff)))
        finally:
            lib.bf_destroy(executor)
    return batches, dict(blocks=len(batches), transactions=txs, traced_transactions=txs,
                         steps=steps, calls=calls, messages=messages, roots=len(batches),
                         final_hash=block["block_hash"], final_root=block["new_root"])


def measure(lib, native, handle, classes, state, archive, batches):
    blocks = []
    for height, (timestamp, txs, expected, writes) in enumerate(batches):
        results = (Output * len(txs))()
        ns = c.c_uint64()
        executor = native.execute(handle, state, c.byref(classes), height, timestamp, txs,
                                  len(txs), results, c.byref(ns))
        if not executor:
            raise RuntimeError(f"replay failed at block {height}")
        try:
            if bytes(results) != expected:
                raise ValueError(f"observed calls, messages or steps changed at block {height}")
            update = archive[f"{height:04}.json"]["update"]
            diff = legacy.compare_diff(lib, state, update["state_diff"], height)
            legacy.same(sorted(diff), writes, "previously verified writes")
        finally:
            legacy.same(native.finish(executor, state, c.byref(ns)), 1, "finish block")
        blocks.append(ns.value)
    return blocks


def run(path, rounds, warmup, details=None):
    archive = load(path)
    native = driver()
    with engine() as (lib, handle):
        pair = legacy.pedersen(lib, handle)
        genesis = archive["class.json"]
        legacy.authenticate(lib, pair, genesis, legacy.GENESIS_CLASS)
        classes = legacy.Classes()
        classes.hashes[0] = legacy.Felt(*legacy.limbs(legacy.number(legacy.GENESIS_CLASS)))
        classes.images[0] = legacy.compile_class(lib, handle, genesis)
        samples = []
        try:
            for i in range(-1, rounds + warmup):
                state = lib.bf_state_create(None, None)
                if not state:
                    raise RuntimeError("create state")
                try:
                    if i < 0:
                        batches, report = verify(lib, native, handle, classes, state, archive, pair,
                                                 details)
                    else:
                        ns = measure(lib, native, handle, classes, state, archive, batches)
                        if i >= warmup:
                            samples.append(ns)
                finally:
                    lib.bf_state_destroy(state)
        finally:
            native.release_worker()
            lib.cvm_class_destroy(classes.images[0])
    return dict(report, warmup=warmup, rounds=rounds, samples_ns=list(map(sum, samples)),
                blocks_ns=samples)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--rounds", type=int, default=5)
    parser.add_argument("--warmup", type=int, default=1)
    args = parser.parse_args()
    if not 0 <= args.rounds <= 10000 or not 0 <= args.warmup <= 10000:
        parser.error("use 0..10000 timed and warmup rounds")
    print(json.dumps(run(args.archive, args.rounds, args.warmup)))
