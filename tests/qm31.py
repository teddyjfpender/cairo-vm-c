#!/usr/bin/env python3
"""Independent schoolbook check of the restricted QM31 ABI."""
import ctypes as c
from random import Random
import tempfile

from field import Felt, library

P = (1 << 31) - 1
ZERO = (0, 0, 0, 0)
ONE = (1, 0, 0, 0)


def pack(v):
    return sum(x << (36*i) for i, x in enumerate(v))


def unpack(v):
    coords = tuple((v >> (36*i)) & ((1 << 36)-1) for i in range(4))
    assert all(x < P for x in coords) and pack(coords) == v
    return coords


def product(x, y):
    # CairoVM.Execution.QM31.product, distinct from the C three-product method.
    a, b, c, d = x
    e, f, g, h = y
    z = (a*e-b*f+2*(c*g-d*h)-(c*h+d*g), a*f+b*e+(c*g-d*h)+2*(c*h+d*g),
         a*g-b*h+c*e-d*f, a*h+b*g+c*f+d*e)
    return tuple(i % P for i in z)


def check(lib):
    fn = lib.cvm_qm
    fn.argtypes = [c.POINTER(Felt)] * 3 + [c.c_int]

    def reject(a, b, op):
        out = Felt(123)
        assert not fn(out, Felt(a), Felt(b), op) and int(out) == 123

    for op in range(1, 5):
        for shift in range(0, 144, 36):
            for bad in (P, 1 << 31, 1 << 35):
                reject(1, bad << shift, op)
                reject(bad << shift, 1, op)
        for bit in range(139, 252):
            reject(1, 1 << bit, op)
    reject(1, 0, 4)
    reject(1, 1, 0)
    reject(1, 1, 5)

    rng = Random(0x3131)
    def rand():
        return tuple(rng.randrange(P) for _ in range(4))

    edges = [ZERO, ONE, (P-1,)*4, (1, 0, 0, P-1), (0, 1, 0, 0), (0, 0, 1, 0)]
    pairs = [(a, b) for a in edges for b in edges] + [(rand(), rand()) for _ in range(2000)]
    for i, (x, y) in enumerate(pairs):
        for op in range(1, 5):
            a, b = Felt(pack(x)), Felt(pack(y))
            out = (a, b, Felt())[i % 3]
            if op == 4 and y == ZERO:
                reject(pack(x), 0, op)
                continue
            assert fn(out, a, b, op) == 1
            got = unpack(int(out))
            if op == 4:
                assert product(got, y) == x
            elif op == 2:
                assert got == product(x, y)
            else:
                sign = 1 if op == 1 else -1
                assert got == tuple((p + sign*q) % P for p, q in zip(x, y))
    print(f"qm31: {len(pairs)} pairs, padding and malformed inputs passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as scratch:
        check(library(scratch, "qm31"))
