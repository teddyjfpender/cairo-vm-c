#!/usr/bin/env python3
"""Public CASM integer, circuit and curve-point witnesses."""
import ctypes as c
from math import gcd
from pathlib import Path
from random import Random
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests")]
import casm
from lean_home import VECTORS
import vm

bind = vm.bind("bind", c.c_int, vm.Ptr, c.c_long, c.c_int)
reset = vm.bind("reset", None, vm.Ptr)
mod_check = vm.bind("mod_segment", c.c_int, vm.Ptr, c.c_long, c.c_int)
inverse = vm.bind("invmod256", c.c_int, c.POINTER(vm.Felt), c.POINTER(vm.Felt))
B = 1 << 128
R = 1 << 96
MAX = vm.MAX_WORD
rng = Random(218)


def felt(n):
    return vm.Felt((vm.Word*4)(*(n >> (64*i) for i in range(4))))


def ref(i):
    return {"register": "AP", "offset": i}


def imm(n):
    return {"Immediate": hex(n)}


def hint(name, *args, ok=True):
    _, src, dst, _ = casm.HINTS[name][0]
    names = src + dst
    assert len(names) == len(args)
    try:
        h = casm.translate(0, {name: dict(zip(names, args))})
    except casm.HintError:
        assert not ok, (name, args)     # refused before it runs
        return
    rc = casm.hint(v, h, host)
    assert (rc == 0) == ok, (name, args, vm.error(rc).decode())


def put(seg, off, x):
    val = {"ptr": list(x)} if isinstance(x, tuple) else {"felt": str(x)}
    assert not vm.write(v, vm.Addr(seg, off), vm.Value.parse(val))


def get(seg, off):
    cell = vm.read(v, vm.Addr(seg, off))
    if cell.kind == 2:
        return cell.v.p.seg, cell.v.p.off
    return int(cell.v.f) if cell.kind else None


def snapshot():
    return [[get(seg, i) for i in range(vm.size(v, seg))] for seg in range(7)]


def split(n):
    return [n % B, n // B]


def trial_cases(max_words):
    # v has top word B. Compare u = d*v ± 1 (one add-back or none),
    # including d=B and d>B. Exercise the initial zero quotient, a
    # missing high word of v, and every limb count through 384 bits.
    for words in range(2, max_words+1):
        z = 1 << (64*(words-1))
        yield z-1, z+1
        yield z+1, z-1
        for top in (1, 2, 7, 2**32-1, 2**63, 2**64-1):
            for d in sorted({1, top, top+1}):
                for lo in (1, z-1):
                    v = top*z+lo
                    for u in (d*v-1, d*v, d*v+1):
                        if 1 < u < z << 64:
                            yield v, u


def inverse_cases():
    cases = [(x, n) for x in (0, 1, 2, 45, B, B+1, B*B-1)
             for n in (1, 2, 6, 9, 17, B, B+1, B*B-1)]
    cases += [(rng.randrange(B*B), rng.randrange(1, B*B)) for _ in range(300)]
    cases.extend(trial_cases(4))
    for x, n in cases:
        args = split(x) + split(n)
        g = gcd(x, n)
        if n == 1:
            expected = [1, 0, *split(x), 1, 0]
        elif g == 1:
            r = pow(x, -1, n)
            expected = [0, None, *split(r), *split((x*r-1)//n)]
        else:
            g = g if g % 2 else 2
            expected = split(g) + split(x//g) + split(n//g)
        data = (vm.Felt * 6)(*map(felt, args))
        mask = inverse(data, data)
        assert mask == (61 if expected[1] is None else 63)
        assert list(map(int, data)) == [args[1] if z is None else z for z in expected]
        reset(v)
        hint("U256InvModN", *map(imm, args), *map(ref, range(6)))
        assert [get(1, i) for i in range(6)] == expected
    reset(v)
    for bad in ([1, 0, 0, 0], [B, 0, 2, 0], [0, 0, 1, B]):
        hint("U256InvModN", *map(imm, bad), *map(ref, range(6)), ok=False)
        assert vm.size(v, 1) == 0
    # The unused g1 output on an inverse is never resolved or checked.
    hint("U256InvModN", *map(imm, [3, 0, 5, 0]), *map(ref, [0, -1, 2, 3, 4, 5]))
    assert get(1, 1) is None and get(1, 2) == 2
    reset(v)
    put(1, 5, 42)
    before = snapshot()
    hint("U256InvModN", *map(imm, [2, 0, 6, 0]), *map(ref, range(6)), ok=False)
    assert snapshot() == before
    return len(cases)


def store_big(seg, off, x):
    for i in range(4):
        put(seg, off+i, (x >> (96*i)) % R)


def read_big(i):
    return sum(get(4, 1+4*i+j) << (96*j) for j in range(4))


def prepare(modulus, values, adds, muls):
    reset(v)
    put(1, 0, (2, 0))
    put(1, 1, (3, 0))
    store_big(3, 0, modulus)
    put(3, 4, (4, 1))
    put(3, 5, (6, 1))
    if adds:
        put(2, 5, (5, 2))
    for i, x in enumerate(values):
        if x is not None:
            store_big(4, 1+4*i, x)
    for gates, seg, base in ((adds, 5, 2), (muls, 6, 1)):
        for i, gate in enumerate(gates):
            for j, index in enumerate(gate):
                put(seg, base+3*i+j, 4*index)


def evaluate(adds, muls, ok=True):
    before = snapshot()
    hint("EvalCircuit", imm(adds), {"Deref": ref(0)},
         imm(muls), {"Deref": ref(1)}, ok=ok)
    if not ok:
        assert snapshot() == before


def circuits():
    prepare(17, [2, 3], [(0, 1, 2)], [])
    evaluate(1, 0, False)
    assert casm.circuit_reserve(v, 0) and casm.circuit_reserve(v, MAX)
    assert not casm.circuit_reserve(v, 5)
    assert casm.circuit_reserve(v, 5)
    evaluate(1, 0)
    assert read_big(2) == 5 and mod_check(v, 2, 0)

    # The first add waits for multiplication, the second recovers its
    # left operand. One inverse then feeds the last multiplication.
    prepare(17, [1, 6, 4], [(3, 1, 4), (5, 2, 4)],
            [(1, 2, 3), (6, 1, 0), (5, 6, 7)])
    evaluate(2, 3)
    assert [read_big(i) for i in range(3, 8)] == [7, 13, 9, 3, 10]
    assert mod_check(v, 2, 0) and mod_check(v, 3, 1)
    assert get(2, 6) == 2 and get(2, 12) == (5, 5) and get(2, 13) == 1
    assert get(3, 6) == 3 and get(3, 19) == (6, 7) and get(3, 20) == 1

    # All eight invert_or_nullify cases from cairo-lang-runner 2.19.0.
    for y, expected in enumerate((1, 1, 4, 3, 2, 5, 4, 7)):
        prepare(8, [1, y, 3, 7], [], [(3, 2, 4), (5, 1, 0), (3, 2, 6)])
        evaluate(0, 3)
        assert read_big(5) == expected and read_big(6) == 5
        assert get(3, 6) == (3 if y % 2 else 1) and mod_check(v, 3, 1)

    for n in [2, R, R**4-1] + [rng.randrange(2, R**4) for _ in range(40)]:
        a, b = rng.randrange(R**4), rng.randrange(R**4)
        prepare(n, [1, a, b], [(1, 2, 3)], [(3, 2, 4), (5, 1, 0)])
        evaluate(1, 2)
        assert read_big(3) == (a+b) % n and read_big(4) == (a+b)*b % n
        g = gcd(a, n)
        assert read_big(5) == (pow(a, -1, n) if g == 1 else n//g)
        assert mod_check(v, 2, 0) and mod_check(v, 3, 1)

    for a, n in trial_cases(6):
        prepare(n, [1, a], [], [(0, 0, 3), (2, 1, 0)])
        evaluate(0, 2)
        g = gcd(a, n)
        assert read_big(2) == (pow(a, -1, n) if g == 1 else n//g)
        assert mod_check(v, 3, 1)

    for bad in (0, 1):
        prepare(bad, [2, 3], [], [(0, 1, 2)])
        evaluate(0, 1, False)
    prepare(17, [2, 3], [(0, 1, 2)], [(0, 1, 3)])
    evaluate(2, 4, False)
    evaluate(MAX+1, 0, False)
    put(3, 6, 3)  # Conflict on the final header rolls two value writes back.
    evaluate(1, 1, False)
    prepare(17, [2, 3], [], [(0, 1, 2)])
    put(4, 12, 1)  # Partly present result with a conflicting high digit.
    evaluate(0, 1, False)
    prepare(17, [2, 3], [], [(0, 1, 2), (2, 4, 5)])
    evaluate(0, 2, False)
    prepare(17, [2], [(0, 1, 2)], [])
    evaluate(1, 0, False)
    prepare(17, [None, 3], [], [(0, 1, 2)])
    put(4, 1, R)
    evaluate(0, 1, False)
    # A missing early word cannot hide a malformed last one.
    for bad in (R, (4, 0)):
        prepare(17, [None, 3], [], [(0, 1, 2)])
        put(4, 4, bad)
        evaluate(0, 1, False)
    # The first value straddles the immutable program and its suffix.
    # Restore a hole below the old extent and cells above it on failure,
    # while preserving an equal, pre-existing output word.
    for conflict in (False, True):
        reset(v)
        put(1, 0, (2, 0))
        put(1, 1, (3, 0))
        store_big(3, 0, 17)
        put(3, 4, (0, 0))
        put(3, 5, (6, 0))
        for i, offset in enumerate((0, 4, 8)):
            put(6, i, offset)
        store_big(0, 0, R)
        store_big(0, 4, 3)
        put(0, 9, 0)
        if conflict:
            put(3, 6, 2)
        evaluate(0, 1, not conflict)
        if not conflict:
            assert get(0, 8) == 3*R % 17 and mod_check(v, 3, 1)
            before = snapshot()
            evaluate(0, 1)
            assert snapshot() == before
    prepare(17, [], [], [])
    put(6, 1, MAX)
    put(6, 2, 0)
    evaluate(0, 1, False)


def points():
    reset(v)
    text = (VECTORS / "EcOp.lean").read_text()
    coords = re.findall(r": Coords :=\s*\((0x\w+),\s*(0x\w+)\)", text)
    xy = [int(z, 16) for pair in coords for z in pair]
    data = (vm.Felt * 4)(*map(felt, xy))
    hint("RandomEcPoint", ref(0), ref(1), ok=False)
    assert casm.points(v, None, 1)
    assert casm.points(v, (vm.Felt*2)(), 1)
    assert casm.points(v, (vm.Felt*2)(felt(vm.P), felt(1)), 1)
    assert not casm.points(v, data, 2)
    hint("RandomEcPoint", ref(0), ref(0), ok=False)
    assert vm.size(v, 1) == 0
    for i in (0, 2):
        hint("RandomEcPoint", ref(i), ref(i+1))
    assert [get(1, i) for i in range(4)] == xy
    hint("RandomEcPoint", ref(4), ref(5), ok=False)
    reset(v)
    hint("RandomEcPoint", ref(0), ref(1))
    assert [get(1, 0), get(1, 1)] == xy[:2]
    assert not casm.points(v, None, 0)
    hint("RandomEcPoint", ref(4), ref(5), ok=False)


if __name__ == "__main__":
    program = vm.program((vm.Felt * 1)(), 1)
    v = vm.new(program, (vm.Word*7)(16, 32, 32, 32, 96, 20, 20), 7, 0)
    host = casm.Host(7)
    assert program and v
    assert not bind(v, 2, 11) and not bind(v, 3, 12)
    try:
        count = inverse_cases()
        circuits()
        points()
    finally:
        vm.free(v)
        vm.release(program)
    print(f"circuit: {count} inverse cases, dependent gates, nullifiers, rollback and point witnesses passed")
