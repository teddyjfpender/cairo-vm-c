#!/usr/bin/env python3
"""Lean parameter and guard checks plus independent affine group arithmetic."""
import argparse
import ctypes as c
from functools import lru_cache
from pathlib import Path
from random import Random
import re
import tempfile

from field import Felt, P, ROOT, WORD, library
from lean_home import VECTORS


def parse(path):
    lean = (path / "Pedersen.lean").read_text()
    ec = (path / "EcOp.lean").read_text()
    beta = int(re.search(r"def curve .*?\n\s*(0x\w+)", lean).group(1), 16)
    points = re.findall(r": Point := mkPoint\s+(0x\w+)\s+(0x\w+)", lean)
    points = [(int(x, 16), int(y, 16)) for x, y in points]
    assert len(points) == 5 and all((y*y-x**3-x-beta) % P == 0 for x, y in points)
    guards = re.findall(r"#guard \(hash (\w+)\s+(\w+)\).val ==\s*(0x\w+)", lean)
    assert len(guards) == 2
    cases = [(int(x, 0), int(y, 0), int(h, 16)) for x, y, h in guards]
    coords = re.findall(r": Coords :=\s*\((0x\w+),\s*(0x\w+)\)", ec)
    g, preset = [(int(x, 16), int(y, 16)) for x, y in coords]
    result = re.search(r"preset,generator,34.*?some\s*\((\d+),\s*(\d+)\)", ec)
    return beta, points, cases, (g, preset, tuple(map(int, result.groups())))


def header(beta, points):
    def felt(n):
        words = [f"0x{(n >> (64*i)) % WORD:016x}UL" for i in range(4)]
        return "{{" + ", ".join(words) + "}}"

    lines = ["/* Generated from CairoVM/Builtins/Pedersen.lean by tests/curve.py --write. */",
             "static const Felt beta = " + felt(beta) + ";",
             "/* shift, p1, p2, p3, p4 */",
             "static const Felt bases[5][2] = {"]
    for x, y in points:
        lines.append("    {" + felt(x) + ",\n     " + felt(y) + "},")
    return "\n".join(lines) + "\n};\n"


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
        slope = (y-v) * pow(x-u, -1, P) % P
    w = (slope*slope-x-u) % P
    return w, (slope*(x-w)-y) % P


@lru_cache(None)
def powers(point):
    row = [point]
    for _ in range(251):
        row.append(add(row[-1], row[-1]))
    return row


def combine(p, q, m):
    for k in range(m.bit_length()):
        if (m >> k) & 1:
            p = add(p, powers(q)[k])
    return p


def check_pedersen_many(lib, points, table, prefix=None):
    """Compare each lane with independent affine addition, including tails."""
    many = lib.cvm_pedersen_many
    many.argtypes = [c.POINTER(Felt), c.POINTER(Felt), c.c_size_t, c.c_void_p]
    many.restype = c.c_int
    split = 1 << 248
    rng = Random(0x216)

    @lru_cache(None)
    def oracle(x, y):
        p = points[0]
        for q, m in zip(points[1:], (x % split, x // split, y % split, y // split)):
            p = combine(p, q, m)
        return p[0] if p else 0

    def start(words):
        return c.cast(c.byref(words, c.sizeof(Felt)), c.POINTER(Felt))

    def verify(rows, selected):
        n = len(rows)
        flat = [word for pair in rows for word in pair]
        expected = [oracle(*pair) for pair in rows]
        inputs = (Felt * (2*n+2))(*map(Felt, [42] + flat + [43]))
        output = (Felt * (n+2))(*map(Felt, [44] + [P-1]*n + [45]))
        before = bytes(inputs)
        assert many(start(output), start(inputs), n, selected) == 1
        assert bytes(inputs) == before
        assert list(map(int, output)) == [44] + expected + [45]
        # Compaction writes exactly n words, even when a later chunk reads
        # pairs from within this same allocation.
        assert many(start(inputs), start(inputs), n, selected) == 1
        assert list(map(int, inputs)) == [42] + expected + flat[n:] + [43]

    if prefix is None:
        rows = [(0, 0), (P-1, P-1), (split-1, split), (split, split-1),
                (P-1, 0), (0, P-1), (1, 1), (0, 0)]
        rows += [(rng.randrange(P), rng.randrange(P)) for _ in range(33-len(rows))]
        high = [(x*split, y*split) for x in range(9) for y in range(9)]
        verify(high, table)
    else:
        # Interleave prepared hits with misses that differ in only a low
        # or high limb. Every right-side high digit occurs on a hit.
        rows = [(prefix, i*split) for i in range(9)]
        rows += [((prefix, prefix ^ 1, prefix ^ (1 << 249))[i%3],
                  rng.randrange(P)) for i in range(24)]
    for selected in ((table, None) if prefix is None else (table,)):
        for width in (*range(1, 18), 31, 32, 33):
            verify(rows[:width], selected)
        flat = [word for pair in rows for word in pair]
        src = (Felt * 66)(*map(Felt, flat))
        dst = (Felt * 33)(*map(Felt, range(33)))
        initial = bytes(dst)
        assert many(None, None, 0, selected) == 1
        assert not many(None, src, 1, selected)
        assert not many(dst, None, 1, selected)
        overflow = c.c_size_t(-1).value // (2*c.sizeof(Felt)) + 1
        assert not many(dst, src, overflow, selected)
        assert bytes(dst) == initial
        # A bad last word must leave even the first two complete chunks
        # untouched. Exercise each left and right slot, disjoint and aliased.
        for i, word in enumerate(flat):
            src[i] = Felt(P if i % 2 else 2**256-1)
            before = bytes(src)
            assert not many(dst, src, 33, selected)
            assert bytes(dst) == initial and bytes(src) == before
            assert not many(src, src, 33, selected) and bytes(src) == before
            src[i] = Felt(word)


def check(lib, points, cases, ec):
    rng = Random(0x218)
    pedersen, ec_op = lib.cvm_pedersen, lib.cvm_ec_op
    for fn in (pedersen, ec_op):
        fn.argtypes = [c.POINTER(Felt)] * 2
    split = 1 << 248
    inputs = [(0, 0), (split, 0), (0, split), (split-1, split-1), (P-1, P-1)]
    inputs += [(rng.randrange(P), rng.randrange(P)) for _ in range(12)]
    # Alternate a negative signed digit with a zero from a carried
    # full window, followed by a positive tie. Cross limb boundaries
    # and exercise both input orders against independent affine sums.
    for width in range(8, 15):
        half = 1 << (width-1)
        pattern = (half+1, 2*half-1, half-1)
        x = sum(pattern[i % 3] << (i*width) for i in range(248 // width))
        inputs.extend(((x, split-1-x), (split-1-x, x)))
    for x, y in inputs:
        p = points[0]
        for q, m in zip(points[1:], (x % split, x // split, y % split, y // split)):
            p = combine(p, q, m)
        cases.append((x, y, p[0] if p else 0))
    for x, y, expected in cases:
        pair = (Felt*2)(Felt(x), Felt(y))
        assert pedersen(pair, pair) and int(pair[0]) == expected
    for pair in ((0, P), (P, 0)):
        dest = Felt(42)
        assert not pedersen(dest, (Felt*2)(*map(Felt, pair))) and int(dest) == 42

    lib.cvm_pedersen_table_new.restype = c.c_void_p
    lib.cvm_pedersen_table_free.argtypes = [c.c_void_p]
    lib.cvm_pedersen_table_free.restype = None
    fast = lib.cvm_pedersen_fast
    fast.argtypes = [c.POINTER(Felt)] * 2 + [c.c_void_p]
    # The optional component cache keeps each side as an ordinary
    # projective point. In particular right(0) is infinity, and a right
    # operand below 2^248 starts its window accumulation at infinity.
    part, merge = lib.cvm_pedersen_part, lib.cvm_pedersen_combine
    part.argtypes = [c.POINTER(Felt)] * 2 + [c.c_int, c.c_void_p]
    merge.argtypes = [c.POINTER(Felt)] * 3
    part.restype = merge.restype = None

    def components(pair, expected):
        left, right = (Felt*3)(), (Felt*3)()
        part(left, pair[0], 0, table)
        part(right, pair[1], 1, table)
        if int(pair[1]) == 0:
            assert int(right[2]) == 0
        assert all(int(f) < P for p in (left, right) for f in p)
        merged = Felt()
        merge(merged, left, right)
        assert int(merged) == int(expected)

    table = lib.cvm_pedersen_table_new()
    assert table
    try:
        check_pedersen_many(lib, points, table)
        for x, y, expected in cases:
            pair = (Felt*2)(Felt(x), Felt(y))
            dest = Felt()
            components(pair, expected)
            assert fast(dest, pair, None) and int(dest) == expected
            assert fast(pair, pair, table) and int(pair[0]) == expected
        pair = (Felt*2)(Felt(31), Felt(P))
        assert not fast(pair, pair, table) and int(pair[0]) == 31
        # Every high-digit pair contributes to its own initial shift point.
        for i in range(9):
            for j in range(9):
                pair = (Felt*2)(Felt(i << 248), Felt(j << 248))
                expected, actual = Felt(), Felt()
                assert pedersen(expected, pair)
                components(pair, expected)
                assert fast(actual, pair, table) and int(actual) == int(expected)
        # Test the half-window sign change, an incoming carry into a
        # half-window, and maximal carries through the last full window.
        # The carry from bit 247 belongs to the original low-base term.
        # A nonzero high scalar independently exercises the second base.
        for width in range(8, 15):
            radix = 1 << width
            last = (248 // width - 1) * width
            for d in (radix//2-1, radix//2, radix//2+1, radix-1):
                for x in (d, d*radix + radix-1, (d << last) + (1 << last)-1,
                          split-radix+d):
                    y = (split-1) ^ x
                    pair = (Felt*2)(Felt(x+3*split), Felt(y+7*split))
                    expected = Felt()
                    assert pedersen(expected, pair)
                    components(pair, expected)
                    assert fast(pair, pair, table) and int(pair[0]) == int(expected)
        # Sparse, late first digits and every possible tail position.
        for shift in range(248):
            pair = (Felt*2)(Felt(7), Felt(1 << shift))
            expected = Felt()
            assert pedersen(expected, pair)
            components(pair, expected)
        # Exercise each byte position, including windows crossing limb
        # boundaries in builds with CVM_PEDERSEN_BITS other than 8.
        for d in range(256):
            a = int.from_bytes(bytes([d]) * 31, "big")
            b = int.from_bytes(bytes([255-d]) * 31, "big")
            pair = (Felt*2)(Felt(a), Felt(b))
            expected = Felt()
            assert pedersen(expected, pair)
            components(pair, expected)
            assert fast(pair, pair, table) and int(pair[0]) == int(expected)
    finally:
        lib.cvm_pedersen_table_free(table)

    prepared = lib.cvm_pedersen_table_for_prefix
    prepared.argtypes = [c.POINTER(Felt)]
    prepared.restype = c.c_void_p
    assert not prepared(None) and not prepared(Felt(P))
    first = rng.randrange(1 << 248)
    original = Felt(first)
    table = prepared(original)
    assert table
    original.limb[0] ^= 1  # the table must own a copy of the key
    try:
        check_pedersen_many(lib, points, table, first)
        for left in [first, first ^ 1, first ^ (1 << 249)]:
            for high in range(9):
                right = (high << 248) | rng.randrange(1 << (64 if high == 8 else 248))
                pair = (Felt*2)(Felt(left), Felt(right))
                expected = Felt()
                assert pedersen(expected, pair)
                components(pair, expected)
                assert fast(pair, pair, table) and int(pair[0]) == int(expected)
        pair = (Felt*2)(Felt(first), Felt(P))
        assert not fast(pair, pair, table) and int(pair[0]) == first
    finally:
        lib.cvm_pedersen_table_free(table)

    def check_ec(p, q, m, want):
        v = (Felt*5)(*map(Felt, (*p, *q, m)))
        before = bytes(v)
        ok = ec_op(v, v)
        if want is None:
            assert not ok and bytes(v) == before
        else:
            assert ok and tuple(int(a) for a in v[:2]) == want

    g, preset, expected = ec
    check_ec(preset, g, 34, expected)
    check_ec(g, g, 0, g)
    for bad in (1, 2):
        check_ec(g, g, bad, None)
    check_ec((0, 0), g, 0, None)
    check_ec(g, (0, 0), 0, None)
    check_ec(g, preset, P, None)
    check_ec(g, (g[0], P-g[1]), 1, None)
    # At bit 1 the accumulator equals 2Q even though m's bit 1 is zero.
    check_ec(add(g, g), g, 4, None)
    for m in (1, 2, 3, 65, 1 << 248, P-1, rng.randrange(P)):
        check_ec(preset, g, m, combine(preset, g, m))
    # An earlier addition changes the accumulator denominator. At bit k
    # its affine x matches the current doubled point again on a zero bit.
    for k in (8, 65, 129, 249):
        low = (1 << (k//2)) + 1
        seed = combine(None, g, (1 << k) - low)
        check_ec(seed, g, (1 << (k+1)) + low, None)
    for _ in range(24):
        m = rng.randrange(P)
        check_ec(preset, g, m, combine(preset, g, m))
    print("curve: Pedersen batches, 20 widths, 3 table modes, high pairs and atomic refusals passed")
    print(f"curve: {len(cases)} Pedersen, 81 high pairs, 112 carry cases, 256 window sweeps, 248 sparse components and 44 EC_OP cases passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", action="store_true", help="regenerate the curve parameters")
    parser.add_argument("--lean", type=Path, default=VECTORS)
    args = parser.parse_args()
    beta, points, cases, ec = parse(args.lean)
    generated = ROOT / "src/curve_constants.h"
    if args.write:
        generated.write_text(header(beta, points))
    assert generated.read_text() == header(beta, points)
    with tempfile.TemporaryDirectory() as scratch:
        check(library(scratch, "felt", "curve", "ec", "extra", "natural"), points, cases, ec)
