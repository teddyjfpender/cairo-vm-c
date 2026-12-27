#!/usr/bin/env python3
"""One contract from every generation of compilers, on each loop.

tests/classes has the source, the files as each compiler wrote them, and in
expected.json what the stock Rust VM did with each call: the result, the gas,
the steps and the range checks, or the instruction that it rejected.

The five assertion hints of the oldest compilers do nothing. In
wrong_hints.json other hints propose what each of them (its claim) denies, and
the program has to reject the call at the same place as on the Rust VM."""
import ctypes as c
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import casm
import vm

HERE = Path(__file__).resolve().parent/'classes'
RET = 0x208b7fff7fff7ffe
bind = vm.bind('bind', c.c_int, vm.Ptr, c.c_long, c.c_int)
observe = vm.bind('observe_hinted', c.c_int, vm.Ptr, vm.Ptr, c.POINTER(casm.Host), vm.Word,
                  c.POINTER(vm.Addr), c.POINTER(vm.Regs), c.POINTER(vm.Word))


def cell(x):
    if isinstance(x, tuple):
        return vm.Value(2, vm.Payload(p=vm.Addr(*x)))
    return vm.Value(1, vm.Payload(f=vm.Felt.parse(str(x))))


def call(loop, program, words, hints, entry, args, gas):
    # The code, the stack, range checks, the arena, system calls, arguments,
    # prices, the end of the run and the infos of the arena.
    assert entry['builtins'] == ['range_check', 'segment_arena']
    sizes = [words+2, 2048] + [512] * 22
    machine = vm.new(program, (vm.Word * len(sizes))(*sizes), len(sizes), 0)
    try:
        assert machine and not bind(machine, 2, 2) and not casm.dict_reserve(machine, 16, 64)
        frame = [(2, 0), (3, 3), gas, (4, 0), (5, 0), (5, len(args)), (7, 0), (7, 0)]
        cells = {(0, words): (6, 0), (3, 0): (8, 0), (3, 1): 0, (3, 2): 0,
                 **{(1, i): x for i, x in enumerate(frame)},
                 **{(5, i): x for i, x in enumerate(args)}}
        for place, x in cells.items():
            assert not vm.write(machine, vm.Addr(*place), cell(x))
        vm.start(machine, vm.Regs(vm.Addr(0, entry['offset']), len(frame), len(frame)))
        host, done, budget, stop = casm.Host(9, None), vm.Word(), 1000, vm.Addr(7, 0)
        rows = (vm.Regs * budget)()
        if loop == 'class, traced':
            status = observe(machine, hints, host, budget, stop, rows, done)
        else:
            status = casm.run(machine, hints, host, budget, stop,
                              rows if 'traced' in loop else None, done, 'fast' in loop)
        regs = vm.regs(machine)
        got = {'steps': done.value}
        if status:
            # A hint that notices something itself would be no work of the program.
            assert vm.error(status) != b'invalid_hint'
            return {**got, 'rejected_at': regs.pc.off}
        assert (regs.pc.seg, regs.pc.off) == (7, 0)
        gas_left, _, failed, first, last = (vm.read(machine, vm.Addr(1, regs.ap-i))
                                            for i in range(5, 0, -1))
        first, last = first.v.p, last.v.p
        assert first.seg == last.seg
        return {**got, 'failed': bool(int(failed.v.f)), 'gas_left': int(gas_left.v.f),
                'result': [hex(int(vm.read(machine, vm.Addr(first.seg, i)).v.f))
                           for i in range(first.off, last.off)],
                'range_checks': vm.size(machine, 2)}
    finally:
        vm.free(machine)


LOOPS = 'fast', 'class, traced', 'checked', 'fast, traced', 'checked, traced'


def load(name, changed=()):
    contract = json.loads((HERE/name).read_text())
    code = [vm.Felt.parse(str(int(x, 16))) for x in contract['bytecode'] + [hex(RET)]]
    program = vm.program((vm.Felt * len(code))(*code), len(code))
    table = dict(contract['hints'])
    assert set(dict(changed)) <= set(table)
    hints = casm.compile_hints(program, [[pc, group] for pc, group in {**table, **dict(changed)}.items()])
    entries = {entry['selector']: entry for entry in contract['entry_points_by_type']['EXTERNAL']}
    return program, len(code), hints, entries


def wrong_hints():
    claims = set()
    for name, rows in json.loads((HERE/'wrong_hints.json').read_text()).items():
        for row in rows:
            program, words, hints, entries = load(name, row['hints'])
            args = [int(x, 16) for x in row['args']]
            for loop in LOOPS:
                got = call(loop, program, words, hints, entries[row['selector']], args, row['gas'])
                assert got == {key: row[key] for key in ('steps', 'rejected_at')}, (loop, row, got)
            claims.add(row['claim'])
            casm.release(hints)
            vm.release(program)
    # All old hints but the two that read and write a dictionary.
    old = {name for name, rows in casm.HINTS.items() if not rows[0].refused and 33 <= rows[0].kind <= 37}
    assert len(old) == 5 and claims == old, old ^ claims
    return len(claims)


def main():
    expected = json.loads((HERE/'expected.json').read_text())
    files = {path.name for path in HERE.glob('*.casm.json')}
    assert files == set(expected), 'expected.json is about other files'
    calls = refused = 0
    strings = set()
    for name, rows in expected.items():
        program, words, hints, entries = load(name)
        table = json.loads((HERE/name).read_text())['hints']
        strings |= {hint for _, group in table for hint in group if isinstance(hint, str)}
        for row in rows:
            args = [int(x, 16) for x in row['args']]
            want = {key: x for key, x in row.items() if key not in ('selector', 'args', 'gas')}
            for loop in LOOPS:
                got = call(loop, program, words, hints, entries[row['selector']], args, row['gas'])
                assert got == want, (name, loop, row, got)
            calls += 1
            refused += 'rejected_at' in row
        casm.release(hints)
        vm.release(program)
    # The hints without arguments, which a file has as plain strings.
    assert strings == {'AssertCurrentAccessIndicesIsEmpty', 'AssertAllKeysUsed',
                       'AssertLeAssertThirdArcExcluded'}
    print(f'{len(files)} compilers: {calls} calls end as on the Rust VM on five loops, '
          f'{refused} of them rejected at the same instruction. '
          f'{wrong_hints()} calls with wrong hints are rejected by the program')


if __name__ == '__main__':
    main()
