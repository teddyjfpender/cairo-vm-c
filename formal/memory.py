"""Replay Quint ITF steps on the C VM. With --store: the table that Memory.lean writes."""
import ctypes as c
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import vm

reserve = vm.bind('temp_reserve', c.c_int, vm.Ptr, c.POINTER(vm.Word), vm.Word)
finish = vm.bind('temp_finish', c.c_int, vm.Ptr, c.POINTER(vm.Addr), vm.Word)
reset = vm.bind('reset', None, vm.Ptr)
slots = [vm.Addr(2, i) for i in range(4)]
slots += [vm.Addr(s, i) for s in (-1, -2) for i in range(2)]


def cell(x):
    if x >= 10:
        return vm.Value(2, vm.Payload(p=slots[x-10]))
    return vm.Value(1, vm.Payload(f=vm.Felt.parse(str(x))))


def check(condition, detail):
    if not condition:
        raise ValueError(detail)


def verify(v, cells, description):
    extents = {2: 0, -1: 0, -2: 0}
    for at, x in zip(slots, cells, strict=True):
        want = None if x < 0 else cell(x).export()
        got = vm.read(v, at).export()
        check(got == want, (description, at.seg, at.off, got, want))
        if want is not None:
            extents[at.seg] = at.off + 1
    for seg, n in extents.items():
        check(vm.size(v, seg) == n, (description, seg, 'extent', n))


def move(v, a, b, chain=False):
    dst = (vm.Addr * 2)(vm.Addr(-2 if chain else 2, a), vm.Addr(2, b))
    return finish(v, dst, 2)


def lean(v):
    total = failed = 0
    for row in Path('build/memory.tsv').read_text().splitlines():
        n, a, b, expected, *out = map(int, row.split())
        check(n == total // 3 and a == total % 3 and b == 0, 'missing oracle row')
        reset(v)
        xs = [-1] * 8
        for i, k in enumerate([0, 1, 4, 5, 6, 7]):
            x = [-1, 0, 1, 15][(n >> (2*i)) & 3]
            xs[k] = x
            if x >= 0:
                check(vm.write(v, slots[k], cell(x)) == 0, (n, k))
        # The -1 -> -2+a -> 2+a path must agree with the flattened Lean row.
        rc = move(v, a, b, chain=True)
        check(rc == expected, (row, rc))
        if rc:
            failed += 1
        else:
            xs = [x if x >= 10 else x-1 for x in out] + [-1]*4
        verify(v, xs, row)
        total += 1
    check(total == 12288 and 0 < failed < total, 'empty Lean coverage')
    print(f'Lean Store → C: {total} transfers, {failed} conflicts with complete rollback')


def quint(v):
    with TemporaryDirectory() as tmp:
        subprocess.run([os.getenv('QUINT', 'quint'), 'run', 'formal/Memory.qnt',
                        '--backend=typescript', '--invariant=inv', '--seed=222',
                        '--max-steps=16', '--max-samples=128', '--n-traces=128',
                        '--verbosity=1', '--out-itf=' + tmp + '/memory_{seq}.json'], check=True)
        seen = set()
        count = 0
        for i in range(128):
            path = Path(tmp) / f'memory_{i}.json'
            states = json.loads(path.read_text(), object_hook=lambda d:
                                int(d['#bigint']) if '#bigint' in d else d)['states']
            reset(v)
            for j, st in enumerate(states):
                op = st['op']
                if not j:
                    check(op == [], 'bad initial state')
                elif len(op) == 2:
                    rc = vm.write(v, slots[op[0]], cell(op[1]))
                else:
                    check(op[0] == 8, op)
                    rc = move(v, *op[1:])
                if j:
                    check(rc == st['rc'], (i, j, st, rc))
                    seen.add((len(op), rc))
                    count += 1
                verify(v, st['cells'], (i, j, op))
                if st['done']:
                    break
        check(seen == {(2, 0), (2, 5), (3, 0), (3, 5)}, seen)
        print(f'Quint ITF → C: 128 traces, {count} non-stuttering operations')


if __name__ == '__main__':
    p = vm.program(vm.Felt(), 1)
    v = vm.new(p, (vm.Word*3)(1, 4, 4), 3, 0)
    try:
        check(v and reserve(v, (vm.Word*2)(2, 2), 2) == 0, 'allocation failure')
        (lean if '--store' in sys.argv[1:] else quint)(v)
    finally:
        vm.free(v)
        vm.release(p)
