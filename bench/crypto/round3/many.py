r"""Check equal-length FIPS 202 batches on POSIX. Optionally time C API pairs.

    cc -std=c89 -pedantic-errors -Wall -Wextra -Werror -O3 -Iinclude \
       -fPIC -shared -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD -mprefer-vector-width=512 \
       src/sha3.c src/keccak.c bench/crypto/round3/many.c -o build/many.so
    taskset -c 0 python3 bench/crypto/round3/many.py build/many.so --pairs 51

The default checks also work against the normal VM library, with or
without SIMD. Each timing pair measures eight independent messages
using the same linked implementation and identical inputs. Units are
thread CPU nanoseconds per batch of eight, including the C API calls.
"""
import argparse
import ctypes as c
import hashlib
import json
import mmap
from pathlib import Path
import random
from statistics import median

ALGORITHMS = [("sha3_256", hashlib.sha3_256), ("shake128", hashlib.shake_128),
              ("shake256", hashlib.shake_256)]
P = c.c_void_p
V = c.POINTER(P)
N = c.c_size_t
LIMIT = 2**20
STRIDE = LIMIT + 2*mmap.PAGESIZE
MAX_COUNT = 17


def guard_pages(buf):
    protect = c.CDLL(None, use_errno=True).mprotect
    protect.argtypes = [P, N, c.c_int]
    start = c.addressof(c.c_char.from_buffer(buf))
    ends = [start + (i+1)*STRIDE - mmap.PAGESIZE for i in range(2*MAX_COUNT)]
    for addr in ends:
        if protect(addr, mmap.PAGESIZE, 0):
            raise OSError(c.get_errno(), "mprotect")
    return ends[:MAX_COUNT], ends[MAX_COUNT:]


def check(lib, buf, rng):
    src, dst = guard_pages(buf)
    lengths = [*range(340), 4095, 4096, 4097, LIMIT-1, LIMIT, LIMIT+1]
    lengths.extend(rng.randrange(8192) for _ in range(96))
    outputs = [0, 1, 7, 8, 9, 32, 63, 64, 65, 135, 136, 137, 167, 168, 169, 509, 4097]
    total = 0
    for kind, (name, reference) in enumerate(ALGORITHMS):
        many = getattr(lib, "cvm_" + name + "_many")
        many.argtypes = [V, N, V, N, N] if kind else [V, V, N, N]
        many.restype = None
        if kind:
            many(None, 32, None, 137, 0)
        else:
            many(None, None, 137, 0)
        for case, n in enumerate(lengths):
            count = [8, 9, 15, 16, 17, 1, 7][case % 7]
            m = outputs[case % len(outputs)] if kind else 32
            inputs, results = (P * count)(), (P * count)()
            expected = []
            for j in range(count):
                data = rng.randbytes(n)
                digest = reference(data)
                want = digest.digest(m) if kind else digest.digest()
                # Alternate separate buffers, matching ends and matching starts.
                # The union of each pair ends immediately before a guard page.
                mode = (case+j) % 3
                end = dst[j] if mode == 0 else src[j]
                first = src[j] - (max(n, m) if mode == 2 else n)
                last = first if mode == 2 else end-m
                inputs[j] = first if n else None
                results[j] = last if m else None
                c.memmove(first, data, n)
                expected.append((last, want, c.string_at(last-1, 1),
                                 c.string_at(last+m, end-last-m)))
            if kind:
                many(results, m, inputs, n, count)
            else:
                many(results, inputs, n, count)
            for j, (address, want, before, after) in enumerate(expected):
                if c.string_at(address-1, 1+m+len(after)) != before+want+after:
                    raise ValueError((name, n, m, count, j))
            total += count
    return total


def measure(lib, rng, pairs, kind, n, m):
    run = lib.time_many
    run.restype = c.c_double
    run.argtypes = [c.c_int, c.c_int, V, N, V, N, N, N]
    sources = [c.create_string_buffer(rng.randbytes(n+31)) for _ in range(8)]
    buffers = [c.create_string_buffer(8*m) for _ in range(2)]
    out = [(P*8)(*(c.addressof(b)+j*m for j in range(8))) for b in buffers]
    reps = 1 + 131072//(n+m+128)
    samples = []
    for pair in range(pairs+1):
        inp = (P*8)(*(c.addressof(b) + rng.randrange(32) for b in sources))
        times = [0, 0]
        for batch in (pair % 2, 1-pair % 2):
            times[batch] = run(kind, batch, out[batch], m, inp, n, 8, reps)
        if min(times) <= 0 or buffers[0].raw != buffers[1].raw:
            raise ValueError((kind, n, m, pair))
        if pair:  # discard one warmup pair
            samples.append(times)
    return dict(algorithm=ALGORITHMS[kind][0], messages=8, input_bytes=n, output_bytes=m,
                repeats=reps, single_ns=median(t[0] for t in samples),
                many_ns=median(t[1] for t in samples),
                speedup=median(a/b for a, b in samples), single_many_pairs_ns=samples)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path)
    parser.add_argument("--seed", type=int, default=13)
    parser.add_argument("--pairs", type=int, default=0)
    args = parser.parse_args()
    lib = c.CDLL(str(args.library.resolve()))
    with mmap.mmap(-1, STRIDE*2*MAX_COUNT) as buf:
        checked = check(lib, buf, random.Random(args.seed))
    rows = []
    if args.pairs:
        rng = random.Random(args.seed)
        for kind in range(len(ALGORITHMS)):
            cases = [(32, 32), (4096, 32), (LIMIT, 32)]
            if kind:
                cases.append((32, 4096))
            for n, m in cases:
                rows.append(measure(lib, rng, args.pairs, kind, n, m))
    print(json.dumps(dict(seed=args.seed, checks=checked, results=rows), indent=2))


if __name__ == "__main__":
    main()
