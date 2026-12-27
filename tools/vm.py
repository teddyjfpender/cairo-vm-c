#!/usr/bin/env python3
"""JSONL adapter for tools/reference scenarios. All execution happens in C."""
import ctypes as c
import json
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
P = 2**251 + 17 * 2**192 + 1
MAX_WORD = (1 << 64) - 1
Word = c.c_ulong
Ptr = c.c_void_p
lib = c.CDLL(os.environ.get('CVM_LIBRARY') or str(ROOT / 'build/libcvm.so'))


def natural(x, high=MAX_WORD):
    if type(x) is not int or not 0 <= x <= high:
        raise ValueError('integer out of range')
    return x


class Felt(c.Structure):
    _fields_ = [('limb', Word * 4)]

    @classmethod
    def parse(cls, x):
        if not isinstance(x, str) or not x.isascii() or not x.isdecimal():
            raise ValueError('expected decimal felt string')
        n = natural(int(x), P-1)
        return cls((Word * 4)(*(n >> (64*i) for i in range(4))))

    def __int__(self):
        return sum(x << (64*i) for i, x in enumerate(self.limb))


class Addr(c.Structure):
    _fields_ = [('seg', c.c_long), ('off', Word)]

    @classmethod
    def parse(cls, x):
        seg, off = x
        return cls(natural(seg, MAX_WORD >> 1), natural(off))


class Regs(c.Structure):
    _fields_ = [('pc', Addr), ('ap', Word), ('fp', Word)]

    def row(self):
        return [self.pc.seg, self.pc.off, self.ap, self.fp]


class Payload(c.Union):
    _fields_ = [('f', Felt), ('p', Addr)]


class Value(c.Structure):
    _fields_ = [('kind', c.c_int), ('v', Payload)]

    @classmethod
    def parse(cls, cell):
        if isinstance(cell, dict) and set(cell) == {'felt'}:
            return cls(1, Payload(f=Felt.parse(cell['felt'])))
        if isinstance(cell, dict) and set(cell) == {'ptr'}:
            return cls(2, Payload(p=Addr.parse(cell['ptr'])))
        raise ValueError('invalid cell')

    def export(self):
        if self.kind == 1:
            return {'felt': str(int(self.v.f))}
        if self.kind == 2:
            return {'ptr': [self.v.p.seg, self.v.p.off]}
        return None


def bind(name, result, *args):
    f = getattr(lib, 'cvm_' + name)
    f.argtypes, f.restype = args, result
    return f


program = bind('program', Ptr, c.POINTER(Felt), Word)
release = bind('program_free', None, Ptr)
new = bind('new', Ptr, Ptr, c.POINTER(Word), Word, c.c_uint)
free = bind('free', None, Ptr)
start = bind('start', None, Ptr, Regs)
require_v4 = bind("require_v4", None, Ptr, c.c_int)
assigned_only = bind("assigned_only", None, Ptr, c.c_int)
regs = bind('regs', Regs, Ptr)
read = bind('read', Value, Ptr, Addr)
write = bind('write', c.c_int, Ptr, Addr, Value)
size = bind('size', Word, Ptr, c.c_long)
execute = bind('run', c.c_int, Ptr, Word, c.POINTER(Addr), c.POINTER(Regs),
               c.POINTER(Word), c.c_int)
error = bind('error', c.c_char_p, c.c_int)


def load(data, handle, first=1):
    for seg, cells in enumerate(data, first):
        for off, cell in enumerate(cells):
            if cell is not None:
                rc = write(handle, Addr(seg, off), Value.parse(cell))
                if rc:
                    raise ValueError(error(rc).decode())


def check_public(v, addresses):
    seen = set()
    for pair in addresses:
        a = Addr.parse(pair)
        if tuple(pair) in seen or not read(v, a).kind:
            raise ValueError('duplicate or unassigned public cell')
        seen.add(tuple(pair))


def run(scenario, fast=False, trace_enabled=True, assigned=False, hinted=False):
    words, data = scenario['program'], scenario['data']
    steps = natural(scenario['steps'], 2_000_000)
    flags = scenario['extensions']
    if len(flags) != 3 or any(type(x) is not bool for x in flags):
        raise ValueError('invalid extension switches')
    ext = sum(x << i for i, x in enumerate(flags))
    caps = [len(words) + max(64, 8*steps)] + [len(x) + max(64, 8*steps) for x in data]
    if not words or not data or sum(caps) > 16_777_216:
        raise ValueError('invalid or oversized scenario')
    code = (Felt * len(words))(*(Felt.parse(x) for x in words))
    p = program(code, len(words))
    if not p:
        raise MemoryError('program')
    v = None
    try:
        v = new(p, (Word * len(caps))(*caps), len(caps), ext)
        if not v:
            raise MemoryError('VM')
        load(data, v)
        require_v4(v, scenario.get("strict_v4", False))
        if 'cost_ptr' in scenario:
            ptr = Addr.parse(scenario['cost_ptr'])
            if ptr.seg >= len(caps) or write(v, Addr(0, len(words)), Value(2, Payload(p=ptr))):
                raise ValueError('invalid cost pointer')
        start(v, Regs(Addr(0, natural(scenario.get('pc', 0))), natural(scenario['ap']), natural(scenario['fp'])))
        assigned_only(v, assigned)
        check_public(v, scenario.get('public_input', []))
        trace, done = (Regs * steps)() if trace_enabled else None, Word()
        if hinted:
            # An empty table and a non-null host exercise the same dispatcher
            # as live classes without introducing writes outside the CPU.
            import casm
            table = casm.hints(p, None, 0)
            if not table:
                raise MemoryError('hints')
            try:
                host = casm.Host(len(caps), None, None)
                if fast and trace_enabled and not assigned and hasattr(lib, 'cvm_observe_hinted'):
                    observe = bind('observe_hinted', c.c_int, *casm.run.argtypes[:-1])
                    rc = observe(v, table, c.byref(host), steps, None, trace, c.byref(done))
                else:
                    rc = casm.run(v, table, c.byref(host), steps, None, trace, c.byref(done), fast)
            finally:
                casm.release(table)
        else:
            rc = execute(v, steps, None, trace, c.byref(done), fast)
        check_public(v, scenario.get('public_output', []))
        rows = [trace[i].row() for i in range(done.value)] if trace_enabled else []
        return dict(registers=rows + [regs(v).row()], done=done.value,
                    memory=[[read(v, Addr(s, i)).export() for i in range(size(v, s))]
                            for s in range(len(caps))],
                    error=error(rc).decode() if rc else None)
    finally:
        free(v)
        release(p)


if __name__ == '__main__':
    for line in sys.stdin:
        print(json.dumps(run(json.loads(line), '--fast' in sys.argv)))
