#!/usr/bin/env python3
"""Check the four-word congruence and Modulo.Validation row and batch rules."""
import ctypes as c
from pathlib import Path
from random import Random
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import vm

check = vm.bind("mod_check", c.c_int, c.c_int, *([c.POINTER(vm.Felt)] * 4))
instance = vm.bind("mod_instance", c.c_int, vm.Ptr, vm.Addr, c.c_int)
segment = vm.bind("mod_segment", c.c_int, vm.Ptr, c.c_long, c.c_int)

attach = vm.bind('bind', c.c_int, vm.Ptr, c.c_long, c.c_int)
validate = vm.bind('validate', c.c_int, vm.Ptr, c.c_long, c.POINTER(vm.Addr))

LIMIT = 1 << 384
RADIX = 1 << 96
U64 = 1 << 64


def division():
    ptr = c.POINTER(vm.Word)
    divide = vm.bind("divrem_n", c.c_int, ptr, ptr, ptr, c.c_int, ptr, c.c_int)

    def limbs(x, n):
        return (vm.Word * n)(*(x >> (64*i) for i in range(n)))

    def run(a, b, n=12, m=6):
        x, y, q, r = limbs(a, n), limbs(b, m), limbs(9, n), limbs(7, m)
        assert divide(q, r, x, n, y, m)
        assert list(q) == list(limbs(a // b, n))
        assert list(r) == list(limbs(a % b, m))
        assert divide(None, r, x, n, y, m) and list(r) == list(limbs(a % b, m))

    dummy = limbs(0, 1)
    for n, m in ((1, 1), (0, 1), (13, 1), (1, 0), (1, 7)):
        assert not divide(None, dummy, dummy, n, dummy, m)

    # The trial quotient needs two add-backs. In the last case
    # the top numerator and divisor digits tie before saturation.
    for base in (1 << 32, 1 << 64):
        b = base*base//2 + base-1
        for q in (base-2, base-1, base):
            run(b*q-1, b)
    # A full quotient digit when the incoming remainder is b-1.
    for b in (3, (1 << 32)-1, (1 << 32)+1, U64-1):
        run(b*U64-1, b, 2, 1)
    # Exercise each normalization shift, including no shift, for
    # every nontrivial divisor length. The quotient spans two words.
    for width in range(2, 7):
        for shift in range(64):
            b = (1 << (64*width-1-shift)) | ((1 << (64*width-64))-1)
            for k in (-1, 0, 1):
                run((U64*U64-1)*b+k, b, width+2, width)
    for bit in range(32, 384):
        for b in ((1 << bit)-1, 1 << bit, (1 << bit)+1):
            run(b*(LIMIT-1)-1, b)
    rng = Random(218)
    for n in range(1, 13):
        for m in range(1, 7):
            for _ in range(16):
                run(rng.getrandbits(64*n), rng.randrange(1, 1 << (64*m)), n, m)


    # A separate helper handles the extra limbs of legacy hints. Keep
    # the narrower interface's out-of-range rejection checks above.
    divide = vm.bind("divrem_legacy", c.c_int, ptr, ptr, ptr, c.c_int, ptr, c.c_int)
    for n, m in ((15, 1), (1, 9), (0, 1), (1, 0)):
        assert not divide(None, dummy, dummy, n, dummy, m)
    for n in range(1, 15):
        for m in range(1, 9):
            for _ in range(32):
                run(rng.getrandbits(64*n), rng.randrange(1, 1 << (64*m)), n, m)


def words(n):
    return [(n >> (96*i)) % RADIX for i in range(4)]


def array(n):
    return (vm.Felt * 4)(*(vm.Felt.parse(str(x)) for x in words(n)))


def numbers(mul):
    rng = Random(0x218)
    cases = [(p, x, y)
             for p in (1, 2, RADIX, 1 << 128, LIMIT-2, LIMIT-1)
             for x in (0, 1, RADIX-1, LIMIT-1)
             for y in (0, RADIX+1, LIMIT-1)]
    # Exercise the carry out of bit 383 and both sides of p and 2*p.
    if not mul:
        for p in (1, U64-1, U64, U64**5+1, LIMIT//2-1, LIMIT//2, LIMIT//2+1, LIMIT-1):
            for total in (p-1, p, p+1, 2*p-1, 2*p, 2*p+1, LIMIT-1, LIMIT, LIMIT+1):
                if total <= 2*(LIMIT-1):
                    x = min(total, LIMIT-1)
                    cases.append((p, x, total-x))
    for _ in range(800):
        p = rng.getrandbits(rng.randint(1, 384)) or 1
        cases.append((p, rng.randrange(LIMIT), rng.randrange(LIMIT)))
    for p, x, y in cases:
        full = x*y if mul else x+y
        residue = full % p
        inputs = [array(v) for v in (p, x, y)]
        for z in (residue, residue+1, residue+p, rng.randrange(LIMIT)):
            if z < LIMIT:
                assert check(mul, *inputs, array(z)) == (z % p == residue), (p, x, y, z)
    assert not check(mul, *map(array, (0, 0, 0, 0)))
    assert not check(2, *map(array, (1, 0, 0, 0)))
    for index in range(16):
        args = list(map(array, (1, 0, 0, 0)))
        args[index//4][index % 4] = vm.Felt.parse(str(RADIX))
        assert not check(mul, *args)
    return len(cases)


def cell(x):
    if x is None:
        return None
    return {"ptr": list(x)} if isinstance(x, tuple) else {"felt": str(x)}


def memory(mul, program):
    values = [None] + words(2) + words(3) + words(13 if mul else 12)
    offsets = [None, None] + [0, 4, 8]*2

    def header(n, p=7, v=(3, 1), o=(4, 2)):
        return words(p) + [v, o, n]

    def run(rows, want, first=True, vals=values, offs=offsets):
        data = [rows, vals, offs, vals, offs]
        caps = (vm.Word * 7)(1, 0, *map(len, data))
        handle = vm.new(program, caps, 7, 0)
        assert handle
        try:
            assert not attach(handle, 2, 11+mul)
            vm.load([list(map(cell, row)) for row in data], handle, 2)
            stop = vm.Addr()
            assert (validate(handle, 2, stop) == 0) == want
            if want:
                assert (stop.seg, stop.off) == (2, len(rows))
            assert instance(handle, vm.Addr(2, 0), mul) == first, rows
            assert segment(handle, 2, mul) == want, rows
            assert not instance(handle, vm.Addr(2, U64-3), mul)
            assert not segment(handle, 7, mul) and not segment(handle, -1, mul)
        finally:
            vm.free(handle)

    end = header(1, o=(4, 5))
    first = header(2)
    run([], True, False)
    run(header(1), True)
    run(first + end, True)
    run(first + end + header(1, p=1, v=(5, 1), o=(6, 2)), True)
    # Each first row is valid. Broken continuations fail at final validation.
    run(first, False)
    run(first + header(1), False)
    run(first + header(1, o=(4, 5), p=1), False)
    run(first + header(1, o=(6, 5)), False)
    run(first + header(1, o=(4, 5), v=(5, 1)), False)
    run(header(3) + end, False)
    run(header(1) + [0], False)
    for bad in (header(0), header(U64), header(1, p=0), header(1, v=0),
                header(1, o=0), header(1, o=(4, U64-1)),
                header(1, v=(3, U64-3)), header(1)[:-1]):
        run(bad, False, False)
    for i in range(7):
        bad = header(1)
        bad[i] = None
        run(bad, False, False)
    for bad in (None, (3, 0), U64, U64-1):
        run(header(1), False, False, offs=offsets[:2] + [bad] + offsets[3:])
    for bad in (None, (4, 2), RADIX, 0):
        run(header(1), False, False, vals=values[:9] + [bad] + values[10:])


if __name__ == "__main__":
    division()
    program = vm.program((vm.Felt * 1)(), 1)
    assert program
    try:
        for kind in (0, 1):
            count = numbers(kind)
            memory(kind, program)
            print(f"{'mul' if kind else 'add'}_mod: {count} triples, malformed cells and batch chains passed")
    finally:
        vm.release(program)
