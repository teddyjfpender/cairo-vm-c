"""Integer division and typed hint semantics, independent Python expectations."""
import ctypes as c
import random
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import casm
import vm

rng = random.Random(218)
base = 2**128
p = vm.program((vm.Felt * 1)(), 1)
v = vm.new(p, (vm.Word * 4)(1, 40000, 1, 1), 4, 0)
assert p and v
host = casm.Host(2)
ap = 0


def limbs(n, k):
    return [(n >> (128*i)) % base for i in range(k)]


def check(kind, inputs, expected, ok=True):
    global ap
    _, args, out, _ = casm.HINTS[kind][0]
    assert len(args) == len(inputs)
    fields = {k: {'Immediate': hex(x)} for k, x in zip(args, inputs)}
    fields.update({k: {'register': 'AP', 'offset': i} for i, k in enumerate(out)})
    h = casm.translate(0, {kind: fields})
    vm.start(v, vm.Regs(vm.Addr(), ap, 0))
    rc = casm.hint(v, h, host)
    if not ok:
        assert rc and vm.size(v, 1) == ap
        return
    assert not rc, (kind, inputs, vm.error(rc))
    for x in expected:
        assert vm.read(v, vm.Addr(1, ap)).export() == {'felt': str(x)}
        ap += 1


for i in range(256):
    d = 1 << i
    a = (1 << 512)-1
    q, r = divmod(a, d)
    check('Uint512DivModByUint256', limbs(a, 4) + limbs(d, 2), limbs(q, 4) + limbs(r, 2))
for d in (3, 251, 65535, 2**32-1, 2**32+1):
    check('DivMod', (vm.P - 1, d), divmod(vm.P - 1, d))

for i in range(800):
    x = rng.randrange(vm.P)
    y = rng.choice((1, base, vm.P - 1, rng.randrange(1, vm.P)))
    z = rng.randrange(100)
    check('DivMod', (x, y), divmod(x, y))
    m = min(x // y, z)
    check('LinearSplit', (x, y, z), [m, x - y*m])
    check('WideMul128', (x % base, y % base), limbs((x % base)*(y % base), 2))
    for n, kind in [(2, 'Uint256DivMod'), (4, 'Uint512DivModByUint256')]:
        a = rng.getrandbits(128*n)
        b = rng.choice((1, base, base**2-1, rng.getrandbits(256) or 1))
        q, r = divmod(a, b)
        check(kind, limbs(a, n) + limbs(b, 2), limbs(q, n) + limbs(r, 2))
for x, y in [(0, 0), (0, 1), (vm.P - 1, vm.P - 1), (vm.P - 1, 0)]:
    check('TestLessThan', (x, y), [int(x < y)])
    check('TestLessThanOrEqual', (x, y), [int(x <= y)])
check('DivMod', (1, 0), [], False)
check('WideMul128', (base, 1), [], False)
h = casm.translate(0, {'AllocSegment': {'dst': {'register': 'AP', 'offset': 0}}})
assert not casm.hint(v, h, host) and host.next_segment == 3
assert vm.read(v, vm.Addr(1, ap)).export() == {'ptr': [2, 0]}
assert casm.hint(v, h, host) and host.next_segment == 3
# A hint that fails, as the VM has no dictionary. It does not run at a stop.
item = {'GetNextDictKey': {'next_key': {'register': 'AP', 'offset': 1}}}
assert vm.error(casm.hint(v, casm.translate(0, item), host)) == b'invalid_hint'
table = casm.compile_hints(p, [[0, [item]]])
done = vm.Word()
assert not casm.run(v, table, host, 1, vm.Addr(), None, done, 0) and not done.value
assert casm.run(v, table, host, 1, None, None, done, 0) and not done.value
casm.release(table)
vm.free(v)
vm.release(p)
print('hint arithmetic, rejection and stop boundary passed')
