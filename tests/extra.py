#!/usr/bin/env python3
"""Cairo 1 square-root and address-order hints, including dispatch and conflicts."""
import ctypes as c
from math import isqrt
from pathlib import Path
from random import Random
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import casm
import vm

P = vm.P
W = 1 << 64
B = W * W
FF = c.POINTER(vm.Felt)
VV = c.POINTER(vm.Value)
integer = vm.bind("isqrt", c.c_int, FF, FF)
integer256 = vm.bind("isqrt256", c.c_int, FF, FF)
field = vm.bind("field_sqrt", c.c_int, FF, FF)
ordered = vm.bind("le_addr", c.c_int, FF, VV, VV)
root = vm.lib.felt_sqrt
root.argtypes = [FF, FF]


def felt(x):
    return vm.Felt((vm.Word*4)(*(x >> (64*i) for i in range(4))))


def layout(x):
    q = isqrt(x)
    r = x - q*q
    return [q % W, q // W, r % B, r // B, int(2*q-r >= B)]


def roots():
    rng = Random(0x218)
    numbers = {0, 1, 2, P-1, P, B*B-1}
    for shift in range(256):
        numbers.update((1 << shift) + delta for delta in (-1, 0, 1))
    for q in [W-1, W, W+1, B//2, B-1] + [rng.randrange(1, B) for _ in range(500)]:
        numbers.update((q*q-1, q*q, q*q+1, q*q+2*q))
    numbers.update(rng.randrange(B*B) for _ in range(500))
    for x in sorted(numbers):
        data = (vm.Felt * 5)(felt(x % B), felt(x // B))
        assert integer256(data, data)
        assert list(map(int, data)) == layout(x), x
        if x < P:
            f = felt(x)
            assert integer(f, f) and int(f) == isqrt(x)
    for a, b in ((B, 0), (0, B), (P-1, P-1)):
        data = (vm.Felt * 5)(felt(a), felt(b))
        before = bytes(data)
        assert not integer256(data, data) and bytes(data) == before
    f = felt(P)
    assert not integer(f, f) and not field(f, f) and int(f) == P

    # A square has known roots. Three times a nonzero square is a
    # nonresidue, so the FieldSqrt hint returns a root of nine times it.
    # Successive squarings exercise every initial order index,
    # including both sides of each retained checkpoint.
    powers = [3]
    for _ in range(191):
        powers.append(powers[-1]**2 % P)
    for q in [0, 1, P-1, P//2] + powers + [rng.randrange(P) for _ in range(64)]:
        for k in (1, 3):
            x = k*q*q % P
            f, dest = felt(x), felt(42)
            assert root(dest, f) == (k == 1 or q == 0)
            assert int(dest) == (min(q, -q % P) if k == 1 or q == 0 else 42)
            assert field(f, f) and int(f) == min(k*q % P, -k*q % P)
            f = felt(x)
            assert root(f, f) == (k == 1 or q == 0)
            assert int(f) == (min(q, -q % P) if k == 1 or q == 0 else x)
    return len(numbers)


def value(x):
    if isinstance(x, tuple):
        return vm.Value(2, vm.Payload(p=vm.Addr(*x)))
    return vm.Value(1, vm.Payload(f=felt(x)))


def dispatch():
    program = vm.program((vm.Felt*1)(), 1)
    handle = vm.new(program, (vm.Word*2)(1, 1024), 2, 0)
    host = casm.Host(2)
    assert program and handle

    def check(name, args, results, alias=False):
        base = vm.size(handle, 1)
        _, inputs, outputs = casm.KINDS[name]
        src, dst = inputs.split(), outputs.split()
        assert len(src) == len(args)
        assert results is None or len(dst) == len(results)
        for i, x in enumerate(args):
            assert vm.write(handle, vm.Addr(1, base+i), value(x)) == 0
        ap = base + len(args)
        vm.start(handle, vm.Regs(vm.Addr(), ap, 0))
        fields = {key: {"Deref": {"register": "AP", "offset": i-len(src)}}
                  for i, key in enumerate(src)}
        fields.update({key: {"register": "AP", "offset": 0 if alias else i}
                       for i, key in enumerate(dst)})
        hint = casm.translate(0, {name: fields})
        status = casm.hint(handle, hint, host)
        if results is None:
            assert status and vm.size(handle, 1) == ap, (name, args)
        else:
            assert not status, (name, args)
            for i, expected in enumerate(results):
                got = vm.read(handle, vm.Addr(1, ap+i))
                assert got.kind == 1 and int(got.v.f) == expected

    try:
        items = [(-1, W-1), (1, 0), (1, 3), (2, 0), (2, W-1), 0, 5, P-1]
        for i, x in enumerate(items):
            for j, y in enumerate(items):
                f = felt(42)
                assert ordered(f, value(x), value(y)) and int(f) == (i <= j)
                for name in ("TestLessThanOrEqual", "TestLessThanOrEqualAddress"):
                    check(name, [x, y], [int(i <= j)])
        assert not ordered(felt(42), vm.Value(), value(1))
        check("TestLessThan", [(2, 0), 0], None)
        check("SquareRoot", [16], [4])
        check("SquareRoot", [(2, 0)], None)
        check("FieldSqrt", [3], [3])
        for x in (0, B-1, 1 << 254, (1 << 254)+1, B*B-1):
            check("Uint256SquareRoot", [x % B, x // B], layout(x))
        check("Uint256SquareRoot", [B, 0], None)
        check("Uint256SquareRoot", [4, 0], None, alias=True)
    finally:
        vm.free(handle)
        vm.release(program)


def arcs(a, b):
    pairs = sorted([(a, 0), ((b-a) % P, 1), (P-1-b, 2)])
    expected = []
    for (length, _), k in zip(pairs, (3, 2)):
        q, r = divmod(length, -(-P // (k*B)))
        expected.extend([r, q])
    return expected, pairs[2][1]


def scope():
    split = vm.bind("small_arcs", c.c_int, FF, FF, FF)
    reset = vm.bind("reset", None, vm.Ptr)
    rng = Random(0x218)
    data = (vm.Felt * 4)()
    half = (P-1)//2
    pairs = [(0, 0), (P-1, P-1), (0, P-1), (half, P-1),
             (0, half), (half, half), (P-1, 0)]
    pairs.extend((rng.randrange(P), rng.randrange(P)) for _ in range(500))
    for a, b in pairs:
        expected, excluded = arcs(a, b)
        assert split(data, felt(a), felt(b)) == excluded+1
        assert list(map(int, data)) == expected
    assert not split(data, felt(P), felt(0))
    program = vm.program((vm.Felt*1)(), 1)
    handle = vm.new(program, (vm.Word*5)(1, 128, 16, 16, 16), 5, 0)
    host = casm.Host(3)
    assert program and handle

    def run(name, **fields):
        return casm.hint(handle, casm.translate(0, {name: fields}), host)

    def ref(i):
        return {"register": "AP", "offset": i}

    def imm(x):
        return {"Immediate": hex(x)}

    def alloc(n, dst):
        return run("AllocConstantSize", size=imm(n), dst=ref(dst))

    def witness(a, b, offset):
        expr = {"BinOp": {"op": "Add", "a": ref(0), "b": imm(offset)}}
        return run("AssertLeFindSmallArcs", a=imm(a), b=imm(b), range_check_ptr=expr)

    def get(seg, off):
        return vm.read(handle, vm.Addr(seg, off)).export()

    def flags(i, excluded):
        assert not run("AssertLeIsFirstArcExcluded", skip_exclude_a_flag=ref(i))
        assert not run("AssertLeIsSecondArcExcluded", skip_exclude_b_minus_a=ref(i+1))
        for j in (0, 1):
            assert get(1, i+j) == {"felt": str(int(excluded != j))}

    try:
        for a, b in pairs[:7]:
            reset(handle)
            assert run("AssertLeIsFirstArcExcluded", skip_exclude_a_flag=ref(1))
            assert run("AssertLeIsSecondArcExcluded", skip_exclude_b_minus_a=ref(2))
            assert not vm.write(handle, vm.Addr(1, 0), value((2, 0)))
            assert witness(a, b, W-1)
            assert not witness(a, b, 2)
            expected, excluded = arcs(a, b)
            for j, x in enumerate(expected):
                assert get(2, j+2) == {"felt": str(x)}
            flags(1, excluded)
            # Failure on the fourth destination commits neither a prefix
            # of the range check nor the new excluded index.
            assert not vm.write(handle, vm.Addr(2, 9), value(42))
            assert witness(0, 0, 6)
            assert all(get(2, j) is None for j in (6, 7, 8))
            flags(3, excluded)
        reset(handle)
        assert not vm.write(handle, vm.Addr(1, 0), value(7))
        assert alloc(4, 0) and host.next_segment == 3
        assert not alloc(3, 1) and get(1, 1) == {"ptr": [3, 0]}
        assert not alloc(0, 2) and get(1, 2) == {"ptr": [3, 3]}
        assert alloc(8, 0) and host.next_segment == 4
        assert not alloc(5, 3) and get(1, 3) == {"ptr": [3, 3]}
        assert not run("AllocSegment", dst=ref(4)) and get(1, 4) == {"ptr": [4, 0]}
        assert host.next_segment == 5
        assert alloc(W, 5) and alloc(W-1, 5) and get(1, 5) is None
        assert not alloc(1, 5) and get(1, 5) == {"ptr": [3, 8]}
        assert vm.size(handle, 3) == 0
        reset(handle)
        host.next_segment = 3
        assert not alloc(1, 0) and get(1, 0) == {"ptr": [3, 0]}
        assert host.next_segment == 4
    finally:
        vm.free(handle)
        vm.release(program)
    return len(pairs)


if __name__ == "__main__":
    count = roots()
    dispatch()
    pairs = scope()
    print(f"extra hints: {count} integers, {pairs} arcs, field roots, address order and scope passed")
