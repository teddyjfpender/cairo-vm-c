#!/usr/bin/env python3
"""Check EC_OP and FieldSqrt on one or more built libraries, using Python integers.

    python3 bench/crypto/ec_oracle.py build/libcvm.so [other/libcvm.so] [--seed 842103]

The EC oracle compares affine x before *every* bit, including clear bits.
Both output words overlap the input. Rejections must leave every word intact.
"""
import argparse
import ctypes as c
from pathlib import Path
from random import Random
from secrets import randbits

P = 2**251 + 17*2**192 + 1
# Generator and shift from tests/vectors/{EcOp,Pedersen}.lean.
G = (0x01ef15c18599971b7beced415a40f0c7deacfd9b0d1819e03d723d8bc943cfca,
     0x005668060aa49730b7be4801df46ec62de53ecd11abe43a32873000c36e8dc1f)
SHIFT = (0x049ee3eba8c1600700ee1b87eb599f16716b0b1022947733551fde4050ca6804,
         0x03ca0cfe4b3bc6ddf346d49d06ea0ed34e621062c0e056c1d0405d266e10268a)
Felt = c.c_ulong * 4


def pack(x):
    return Felt(*[x >> (64*i) & (2**64-1) for i in range(4)])


def unpack(x):
    return sum(word << (64*i) for i, word in enumerate(x))


def add(a, b):
    if a is None or b is None:
        return a or b
    x, y = a
    u, v = b
    if x == u:
        if (y+v) % P == 0:
            return None
        slope = (3*x*x+1) * pow(2*y, -1, P) % P
    else:
        slope = (v-y) * pow(u-x, -1, P) % P
    z = (slope*slope-x-u) % P
    return z, (slope*(x-z)-y) % P


def neg(a):
    return (a[0], -a[1] % P) if a else None


def walk(a, powers, m):
    for i in range(m.bit_length()):
        if a[0] == powers[i][0]:
            return None
        if (m >> i) & 1:
            a = add(a, powers[i])
    return a


def scalars(rng, bits):
    if bits == 0:
        return [0]
    if bits == 252:
        return [1 << 251, P-2, P-1]
    # Either side of the sparse walk threshold, plus runs of set and clear bits.
    counts = [1, bits//5-1, bits//5, bits//5+1, bits//2, bits]
    return sorted({(1 << (bits-1)) + sum(1 << i for i in rng.sample(range(bits-1), max(0, n-1)))
                   for n in counts})


def cases(rng):
    lengths = [0, 1, 2, 3, 4, 5, 7, 8, 9, 10, 11, 15, 16, 19, 20, 21, 31, 32, 33,
               59, 60, 61, 62, 63, 64, 65, 95, 96, 97, 125, 126, 127, 128, 129,
               189, 190, 191, 192, 193, 249, 250, 251, 252]
    for q in (G, add(G, G), neg(add(SHIFT, G))):
        powers = [q]
        for _ in range(251):
            powers.append(add(powers[-1], powers[-1]))
        for bits in lengths:
            for m in scalars(rng, bits):
                yield SHIFT + q + (m,), walk(SHIFT, powers, m)
                if not m:
                    continue
                # Force an equal x at or before bit i for either sign of 2^i Q.
                i = rng.choice([bits-1, rng.randrange(bits)])
                low = None
                for j in range(i):
                    if (m >> j) & 1:
                        low = add(low, powers[j])
                for target in (powers[i], neg(powers[i])):
                    a = add(target, neg(low))
                    if a:
                        if walk(a, powers, m) is not None:
                            raise AssertionError("invalid collision fixture")
                        yield a + q + (m,), None
    for i in range(5):
        for x in (P, P+1, 2**256-1):
            row = list(SHIFT + G + (1,))
            row[i] = x
            yield tuple(row), None


def check_ec(lib, table, bases, rows):
    for n, (row, answer) in enumerate(rows):
        for cached in (False, True):
            words = (Felt * 5)(*map(pack, row))
            at = (n + cached) % 4
            out = c.byref(words, at*c.sizeof(Felt))
            ok = lib.cvm_ec_op_fast(out, words, table, bases if cached else None)
            expected = list(row)
            if answer is not None:
                expected[at:at+2] = answer
            if ok != (answer is not None) or list(map(unpack, words)) != expected:
                raise AssertionError(f"EC_OP case {n}, cached={cached}, offset={at}, input={row}")


def check_roots(lib, table, values):
    for x in values:
        # The smaller root is unique. Check the square and its range directly.
        square = pow(x, (P-1)//2, P) != P-1
        target = (x if square else 3*x) % P
        word = pack(x)
        ok = lib.cvm_field_sqrt_fast(word, word, table)
        y = unpack(word)
        valid = (y <= P//2 and y*y % P == target) if x < P else (y == x)
        if ok != (x < P) or not valid:
            raise AssertionError(f"FieldSqrt input={x}")
        if x < P:
            word = pack(x)
            ok = lib.cvm_sqrt_fast(word, word, table)
            if ok != square or unpack(word) != (y if square else x):
                raise AssertionError(f"ordinary sqrt input={x}")


def check(path, rows, values):
    if c.sizeof(Felt) != 32:
        raise RuntimeError("libcvm requires 64-bit unsigned long")
    lib = c.CDLL(str(path.resolve()))
    lib.cvm_ec_op_fast.argtypes = [c.c_void_p] * 4
    lib.cvm_field_sqrt_fast.argtypes = lib.cvm_sqrt_fast.argtypes = [c.c_void_p] * 3
    lib.cvm_curve_table_new.restype = lib.cvm_bases_new.restype = c.c_void_p
    lib.cvm_bases_new.argtypes = [c.c_size_t]
    lib.cvm_curve_table_free.restype = lib.cvm_bases_free.restype = None
    table = c.c_void_p(lib.cvm_curve_table_new())
    bases = c.c_void_p(lib.cvm_bases_new(2))
    try:
        if not table or not bases:
            raise MemoryError("curve tables")
        check_ec(lib, table, bases, rows)
        check_roots(lib, table, values)
    finally:
        lib.cvm_bases_free(bases)
        lib.cvm_curve_table_free(table)
    collisions = sum(answer is None and max(row) < P for row, answer in rows)
    print(f"{path}: {len(rows)} EC_OP inputs with and without base cache "
          f"({collisions} collisions), {len(values)} FieldSqrt inputs passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("libraries", type=Path, nargs="+")
    parser.add_argument("--seed", type=int, default=randbits(64))
    args = parser.parse_args()
    print(f"seed={args.seed}", flush=True)
    rng = Random(args.seed)
    rows = list(cases(rng))
    values = [0, 1, 2, 3, 4, 5, 6, 7, P-2, P-1, P, P+1, 2**256-1]
    values.extend(rng.randrange(1, P) for _ in range(1800))
    for path in args.libraries:
        check(path, rows, values)


if __name__ == "__main__":
    main()
