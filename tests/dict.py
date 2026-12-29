#!/usr/bin/env python3
"""Typed Cairo 1 dictionary and squash hints, scope and transaction checks."""
import ctypes as c
from pathlib import Path
from random import Random
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import casm
import vm

reset = vm.bind("reset", None, vm.Ptr)
bind = vm.bind("bind", c.c_int, vm.Ptr, c.c_long, c.c_int)
MAX = vm.MAX_WORD
P = vm.P
CAP = 600


def ref(i):
    return {"register": "AP", "offset": i}


def ptr(index, delta=0):
    if not delta:
        return {"Deref": ref(index)}
    return {"BinOp": {"op": "Add", "a": ref(index), "b": {"Immediate": hex(delta)}}}


def imm(x):
    return {"Immediate": hex(x)}


def put(seg, off, val):
    cell = {"ptr": list(val)} if isinstance(val, tuple) else {"felt": str(val)}
    assert not vm.write(v, vm.Addr(seg, off), vm.Value.parse(cell))


def get(seg, off):
    cell = vm.read(v, vm.Addr(seg, off))
    if cell.kind == 2:
        return cell.v.p.seg, cell.v.p.off
    return int(cell.v.f) if cell.kind else None


def hint(name, *args, ok=True, fast=False):
    _, sources, dests, _ = casm.HINTS[name][0]
    names = sources + dests
    assert len(names) == len(args)
    try:
        h = casm.translate(0, {name: dict(zip(names, args))})
    except casm.HintError:
        assert not ok, (name, args)     # refused before it runs
        return
    if fast:
        # The sole instruction jumps to its own PC with [fp-1] as dummy.
        table = casm.hints(p, h, 1)
        assert table
        try:
            vm.start(v, vm.Regs(vm.Addr(), 0, 1))
            done = vm.Word()
            rc = casm.run(v, table, host, 1, None, None, done, True)
            assert done.value == int(ok)
        finally:
            casm.release(table)
    else:
        rc = casm.hint(v, h, host)
    assert (rc == 0) == ok, (name, args, vm.error(rc).decode())


def fresh():
    reset(v)
    host.next_segment = 4
    for i, val in enumerate(((3, 3), (4, 0), (5, 0), (6, 0), (7, 0),
                             (6, MAX), (2, 0), (3, 0))):
        put(1, i, val)


def dictionaries():
    fresh()
    hint("AllocFelt252Dict", ptr(0), ok=False)
    assert host.next_segment == 4 and get(2, 0) is None
    assert casm.dict_reserve(v, MAX, 1) and casm.dict_reserve(v, 1, MAX)
    assert not casm.dict_reserve(v, CAP, CAP)
    assert casm.dict_reserve(v, CAP, CAP)
    hint("Felt252DictEntryInit", ptr(1), imm(4), ok=False)
    hint("GetSegmentArenaIndex", ptr(1), ref(8), ok=False)
    hint("AllocFelt252Dict", ptr(7), ok=False)
    hint("AllocFelt252Dict", imm(4), ok=False)
    put(2, 0, 99)
    hint("AllocFelt252Dict", ptr(0), ok=False)
    assert host.next_segment == 4 and get(2, 0) == 99

    fresh()
    hint("AllocFelt252Dict", ptr(0))
    put(3, 3, (2, 0))
    put(3, 4, 1)
    put(3, 5, 0)
    hint("AllocFelt252Dict", ptr(0, 3))
    assert host.next_segment == 6
    for i in range(2):
        assert get(2, 3*i) == (4+i, 0)
        hint("GetSegmentArenaIndex", ptr(1+i, 3), ref(10+i))
        assert get(1, 10+i) == i
    hint("Felt252DictEntryUpdate", ptr(1), imm(1), ok=False)
    hint("Felt252DictEntryUpdate", ptr(1, 3), imm(1), ok=False)
    hint("Felt252DictEntryInit", ptr(1), ptr(0), ok=False)
    put(4, 0, 17)
    hint("Felt252DictEntryInit", ptr(1), imm(17))
    assert get(4, 1) == 0
    hint("Felt252DictEntryUpdate", ptr(1, 3), ptr(2))
    hint("Felt252DictEntryInit", ptr(1, 3), imm(17))
    hint("Felt252DictEntryInit", ptr(2), imm(17))
    assert get(4, 4) == (5, 0) and get(5, 1) == 0

    # Repeated ordered inserts test balancing, reset and exact capacity.
    rng = Random(218)
    keys = [i << 180 for i in range(CAP)]
    shuffled = keys.copy()
    rng.shuffle(shuffled)
    for order in (keys, keys[::-1], shuffled):
        fresh()
        hint("GetSegmentArenaIndex", ptr(1), ref(8), ok=False)
        hint("AllocFelt252Dict", ptr(0))
        for i, key in enumerate(order):
            put(4, 3*i, key)
            hint("Felt252DictEntryInit", ptr(1, 3*i), imm(key))
            assert get(4, 3*i+1) == 0
            hint("Felt252DictEntryUpdate", ptr(1, 3*i+3), imm(key+1))
        put(4, 3*CAP, P-1)
        hint("Felt252DictEntryUpdate", ptr(1, 3*CAP+3), imm(6), ok=False)
        for i, key in enumerate(shuffled):
            off = 3*(CAP+i+1)
            put(4, off, key)
            hint("Felt252DictEntryInit", ptr(1, off), imm(key))
            assert get(4, off+1) == key+1
            hint("Felt252DictEntryUpdate", ptr(1, off+3), imm(5))
        hint("Felt252DictEntryInit", ptr(1, 6*CAP+3), imm(0))
        assert get(4, 6*CAP+4) == 5


def prepared(key, constant):
    fresh()
    hint("AllocFelt252Dict", ptr(0))
    operand = imm(key) if constant else ptr(8)
    put(1, 8, key)
    put(4, 0, key)
    put(4, 3, key)
    hint("Felt252DictEntryInit", ptr(1), operand, fast=True)
    assert get(4, 1) == 0
    hint("Felt252DictEntryUpdate", ptr(1, 3), ptr(2), fast=True)
    hint("Felt252DictEntryInit", ptr(1, 3), operand, fast=True)
    assert get(4, 4) == (5, 0)
    hint("Felt252DictEntryInit", ptr(1), operand, ok=False, fast=True)
    hint("Felt252DictEntryInit", ptr(5, 1), operand, ok=False, fast=True)
    hint("Felt252DictEntryUpdate", ptr(1, 6), ptr(11), ok=False, fast=True)
    hint("InitSquashData", ptr(1), imm(6), imm(2), ref(9), ref(10))
    hint("ShouldContinueSquashLoop", ref(11), fast=True)
    assert get(1, 11) == 1
    hint("GetCurrentAccessDelta", ref(0), ok=False, fast=True)
    hint("GetCurrentAccessDelta", ref(12), fast=True)
    hint("ShouldContinueSquashLoop", ref(13), fast=True)
    assert get(1, 12) == 0 and get(1, 13) == 0
    hint("GetCurrentAccessDelta", ref(14), ok=False, fast=True)


def squash():
    rng = Random(218)
    for keys in ([0], [1 << 128], [1, 2, 1, 4, 1, 2], [P-1, 0, 0, (1 << 128)-1],
                 [9]*CAP, list(range(CAP))[::-1], [rng.randrange(35) for _ in range(CAP)]):
        fresh()
        n = len(keys)
        hint("GetNextDictKey", ref(8), ok=False)
        hint("GetCurrentAccessIndex", ptr(4), ok=False)
        for i, key in enumerate(keys):
            put(6, 3*i, key)
        for bad in (0, CAP+1, MAX+1):
            hint("InitSquashData", ptr(3), imm(0), imm(bad), ref(8), ref(9), ok=False)
        hint("InitSquashData", ptr(5), imm(6), imm(2), ref(8), ref(9), ok=False)
        hint("InitSquashData", ptr(3, 1), imm(3), imm(1), ref(8), ref(9), ok=False)
        assert get(1, 8) is None and get(1, 9) is None
        hint("InitSquashData", ptr(3), imm(3*n), imm(n), ref(8), ref(9))
        assert get(1, 8) == int(max(keys) >= 1 << 128) and get(1, 9) == min(keys)
        # A rejected replacement and a failed cursor write preserve the prior squash.
        hint("InitSquashData", ptr(3), imm(3), imm(1), ref(10), ref(0), ok=False)
        assert get(1, 10) is None
        groups = {}
        for i, key in enumerate(keys):
            groups.setdefault(key, []).append(i)
        output = 12
        for group, key in enumerate(sorted(groups)):
            if group:
                hint("GetNextDictKey", ref(0), ok=False)
                hint("GetNextDictKey", ref(output))
                assert get(1, output) == key
                output += 1
            indices = groups[key]
            for j, i in enumerate(indices):
                if j:
                    hint("GetNextDictKey", ref(output), ok=False)
                    hint("GetCurrentAccessDelta", ref(0), ok=False)
                    hint("GetCurrentAccessDelta", ref(output))
                    assert get(1, output) == i-indices[j-1]-1
                    output += 1
                hint("GetCurrentAccessIndex", ptr(4, i))
                assert get(7, i) == i
                more = j+1 < len(indices)
                hint("ShouldSkipSquashLoop", ref(output))
                hint("ShouldContinueSquashLoop", ref(output+1))
                assert get(1, output) == int(not more)
                assert get(1, output+1) == int(more)
                output += 2
            hint("GetCurrentAccessDelta", ref(output), ok=False)
        hint("GetNextDictKey", ref(output), ok=False)
        assert get(1, output) is None


if __name__ == "__main__":
    p = vm.program((vm.Felt * 2)(vm.Felt.parse(str(0x010780017fff7fff)), vm.Felt()), 2)
    v = vm.new(p, (vm.Word * 8)(2, 4096, 10, 12, 6*CAP+8, 16, 3*CAP, CAP), 8, 0)
    host = casm.Host(4)
    assert p and v and not bind(v, 3, 9)  # Segment arena and info.
    try:
        dictionaries()
        prepared(47, False)
        prepared(0, True)
        prepared(P-1, True)
        squash()
    finally:
        vm.free(v)
        vm.release(p)
    print("dict: 10 hints, ordered and shuffled maps, squash, capacity, conflicts and reset passed")
