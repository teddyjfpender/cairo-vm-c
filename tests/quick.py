"""Differential tests for the untraced CASM loop and its hint side exits."""
import ctypes as c
from pathlib import Path
from random import Random
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import casm
import vm

rng = Random(218)
code = (vm.Felt * 1)(vm.Felt.parse(str(0x48127fff7fff8000)))
p = vm.program(code, 1)
v = vm.new(p, (vm.Word * 3)(1, 16, 8), 3, 0)
reset = vm.bind('reset', None, vm.Ptr)
if not v:
    raise MemoryError()


def run(h, data, fast, trace, budget):
    reset(v)
    host = casm.Host(2)
    vm.load([data], v)
    vm.start(v, vm.Regs(vm.Addr(), 3, 2))
    n, row = vm.Word(), vm.Regs()
    rc = casm.run(v, h, host, budget, None, row if trace else None, n, fast)
    cells = [vm.read(v, vm.Addr(1, i)).export() for i in range(vm.size(v, 1))]
    return rc, n.value, vm.regs(v).row(), cells


def ref(i):
    return {'register': 'AP', 'offset': i}


counts = [0, 0]
for i in range(1024):
    n = rng.getrandbits(rng.choice([32, 64, 128, 251]))
    m = rng.randrange(1 << 128)
    d = [1 << 64, 1 << 128, 0, 19][i % 4]
    data = [{'felt': str(n)}, {'felt': str(m)}, {'felt': '1'}]
    if i % 13 == 0:
        data[0] = {'ptr': [2, 0]}
    x, y = rng.choices([1, 2, 3, 4, 6, -1, -2, -3, -5, 128], k=2)
    a, b = {'Deref': ref(-3)}, {'Deref': ref(-2)}
    imm = {'Immediate': hex(d)}
    item = rng.choice([
        {'TestLessThan': dict(lhs=a, rhs=imm, dst=ref(x))},
        {'DivMod': dict(lhs=a, rhs=imm, quotient=ref(x), remainder=ref(y))},
        {'WideMul128': dict(lhs=a, rhs=b, low=ref(x), high=ref(y))},
    ])
    table = casm.compile_hints(p, [[0, [item]]])
    try:
        expected = run(table, data, False, True, 1)
        counts[bool(expected[0])] += 1
        assert run(table, data, True, False, 1) == expected, (i, item, expected)
        assert run(table, data, True, True, 1) == expected
        assert run(table, data, True, False, 0)[3] == data
    finally:
        casm.release(table)


def direct_case(item, data, expected, mutate=None):
    """Compare all memory and diagnostics, including a rejected second output."""
    hint = casm.translate(0, item)
    if mutate is not None:
        mutate(hint)
    table = casm.hints(p, hint, 1)
    assert table
    try:
        if mutate is not None:
            assert run(table, data, True, False, 0)[3] == data
        ref_run = run(table, data, False, True, 1)
        assert run(table, data, True, False, 1) == ref_run, (item, data, ref_run)
        assert run(table, data, True, True, 1) == ref_run
        err, done, _, cells = ref_run
        if expected is None:
            assert err and not done and cells == data, (item, ref_run)
        else:
            assert not err and done == 1 and cells[:3] == data[:3], (item, ref_run)
            assert cells[4:] == list(map(felt, expected)), (item, ref_run)
    finally:
        casm.release(table)


def no_table(item, mutate):
    """An operand that no compiler writes never reaches a loop."""
    hint = casm.translate(0, item)
    mutate(hint)
    assert not casm.hints(p, hint, 1)


def felt(n):
    return {'felt': str(n)}


def immediate(n):
    return {'Immediate': hex(n)}


lhs = {'Deref': ref(-3)}
rhs = {'Deref': ref(-2)}
for shift in (0, 1, 32, 64, 120, 123, 128, 192, 251):
    d = 1 << shift
    for n in (0, d-1, d, d+1, 2**251-1, 2**251, vm.P-1):
        slots = [felt(n), felt(d), felt(1)]
        q, r = divmod(n, d)
        for divisor in (immediate(d), rhs):
            div = {'DivMod': dict(lhs=lhs, rhs=divisor, quotient=ref(1), remainder=ref(2))}
            direct_case(div, slots, [q, r])
            direct_case(div, slots+[None, None, felt(r)], [q, r])
            direct_case(div, slots+[None, None, felt(r+1)], None)
            direct_case(div, slots+[None, None, {'ptr': [2, 0]}], None)
            for cap in (0, max(q-1, 0), q, 2**128-1):
                split = {'LinearSplit': dict(value=lhs, scalar=divisor, max_x=immediate(cap),
                                             x=ref(1), y=ref(2))}
                k = min(q, cap)
                direct_case(split, slots, [k, n-k*d])
        for name in ('TestLessThan', 'TestLessThanOrEqual', 'TestLessThanOrEqualAddress'):
            item = {name: dict(lhs=lhs, rhs=immediate(d), dst=ref(1))}
            direct_case(item, slots, [int(n < d if name == 'TestLessThan' else n <= d)])
            ptr = {'ptr': [2, 0]}
            direct_case(item, [ptr, *slots[1:]], None if name == 'TestLessThan' else [1])

# A remainder may alias the dividend or the quotient. Only consistent
# proposals are accepted. Errors leave the entire initial stack unchanged.
for n in (0, 5, 9, 10):
    q, r = divmod(n, 8)
    slots = [felt(n), felt(8), felt(1)]
    for off, ok in ((-3, n == r), (1, q == r)):
        div = {'DivMod': dict(lhs=lhs, rhs=rhs, quotient=ref(1), remainder=ref(off))}
        direct_case(div, slots, [q] if ok else None)

# Match every divisor limb before selecting a word split. An output can
# alias a supplied dividend or a separately addressed output via FP.
for width in (64, 128):
    d = 1 << width
    for divisor in (d-1, d+1, 3*d, d+(1 << 192), d+(1 << (192-width))):
        n = vm.P-1
        div = {'DivMod': dict(lhs=lhs, rhs=immediate(divisor), quotient=ref(1), remainder=ref(2))}
        direct_case(div, [felt(n), felt(0), felt(1)], divmod(n, divisor))
        lt = {'TestLessThan': dict(lhs=lhs, rhs=immediate(divisor), dst=ref(1))}
        direct_case(lt, [felt(d), felt(0), felt(1)], [int(d < divisor)])
    for n in (0, d-1, d, d+1):
        q, r = divmod(n, d)
        slots = [felt(n), felt(0), felt(1)]
        for target, ok in ((ref(-3), n == r), ({'register': 'FP', 'offset': 2}, q == r)):
            div = {'DivMod': dict(lhs=lhs, rhs=immediate(d), quotient=ref(1), remainder=target)}
            direct_case(div, slots, [q] if ok else None)

# Distinct tags at one PC. Each later hint uses an earlier witness as
# its remainder. A conflict must preserve exactly the committed prefix.
sequence = [
    {'TestLessThan': dict(lhs=lhs, rhs=immediate(1 << 128), dst=ref(1))},
    {'DivMod': dict(lhs=lhs, rhs=immediate(1 << 64), quotient=ref(2), remainder=ref(1))},
    {'DivMod': dict(lhs={'Deref': ref(2)}, rhs=immediate(1 << 128),
                    quotient=ref(3), remainder=ref(2))},
]
rows = (casm.Hint * len(sequence))(*(casm.translate(0, item) for item in sequence))
table = casm.hints(p, rows, len(rows))
assert table
try:
    # The class owns a copy and must not read caller storage at execution.
    rows[1].args[1].imm = vm.Felt()
    rows[2].out[1].fp = 2
    for last in (1, 2):
        data = [felt((1 << 64)+last), felt(0), felt(1)]
        assert run(table, data, True, False, 0)[3] == data
        expected = run(table, data, False, True, 1)
        assert run(table, data, True, False, 1) == expected
        rc, done, _, cells = expected
        if last == 1:
            assert not rc and done == 1 and cells[4:] == [felt(1), felt(1), felt(0)]
        else:
            assert rc and done == 0 and cells == data+[None, felt(1)]
finally:
    casm.release(table)

slots = [felt(1), felt(2), felt(1)]
item = {'TestLessThanOrEqual': dict(lhs=lhs, rhs=immediate(1), dst=ref(1))}
for delta in (-2**31, -32769, 32768, 2**31-1):
    no_table(item, lambda h: setattr(h.out[0], 'offset', delta))
no_table(item, lambda h: setattr(h.args[0].a, 'fp', 2))
no_table(item, lambda h: setattr(h.out[0], 'fp', 2))
invalid = vm.Felt((vm.Word*4)(1, 0, 0, (1 << 59)+17))
no_table(item, lambda h: setattr(h.args[1], 'imm', invalid))
item = {'DivMod': dict(lhs=lhs, rhs=immediate(1 << 128), quotient=ref(1), remainder=ref(2))}
no_table(item, lambda h: setattr(h.args[0].a, 'offset', -32769))
no_table(item, lambda h: setattr(h.out[1], 'fp', -1))
no_table(item, lambda h: setattr(h.out[1], 'offset', 32768))
spoof = vm.Felt((vm.Word*4)(0, 0, 1, (1 << 59)+17))
no_table(item, lambda h: setattr(h.args[1], 'imm', spoof))
item = {'LinearSplit': dict(value=lhs, scalar=immediate(1), max_x=immediate(2),
                            x=ref(1), y=ref(2))}
no_table(item, lambda h: setattr(h.args[2], 'imm', invalid))
direct_case(item, slots, None, lambda h: setattr(h.args[1], 'imm', vm.Felt()))
print('direct hints match integer arithmetic, aliases, caps and invalid operands')

vm.free(v)
vm.release(p)
assert min(counts) > 100
print('typed fast path matches reference on 1024 cases, success and rejection counts', counts)


def copy_prefixes(words, data, ap=3, fp=2, capacity=12, hints=(), want=None,
                  external=None, pedersen=False):
    """Check every budget and stop in mixed AP, FP and immediate copies."""
    code = (vm.Felt * len(words))(*(vm.Felt.parse(str(w)) for w in words))
    program = vm.program(code, len(words))
    segments = [data] if external is None else [data, external]
    caps = [len(words), capacity] + ([4] if external is not None else [])
    machine = vm.new(program, (vm.Word * len(caps))(*caps), len(caps), 0)
    table = casm.compile_hints(program, hints)
    if not machine:
        raise MemoryError()

    if pedersen:
        bind_builtin = vm.bind('bind', c.c_int, vm.Ptr, c.c_long, c.c_int)
        assert not bind_builtin(machine, 2, 5)  # CVM_PEDERSEN
    observe = (vm.bind('observe_hinted', c.c_int, *casm.run.argtypes[:-1])
               if hasattr(vm.lib, "cvm_observe_hinted") else None)

    def execute(fast, steps, stop, rows=None):
        reset(machine)
        vm.load(segments, machine)
        vm.start(machine, vm.Regs(vm.Addr(), ap, fp))
        completed = vm.Word()
        if fast and rows is not None:
            rc = observe(machine, table, casm.Host(2), steps, stop, rows, completed)
        else:
            rc = casm.run(machine, table, casm.Host(2), steps, stop, rows, completed, fast)
        cells = [vm.read(machine, vm.Addr(1, i)).export()
                 for i in range(vm.size(machine, 1))]
        if external is not None:
            cells = (cells, [vm.read(machine, vm.Addr(2, i)).export()
                             for i in range(vm.size(machine, 2))])
        return rc, completed.value, vm.regs(machine).row(), cells

    try:
        if want is not None:
            rc, done, _, cells = execute(True, len(want), None)
            assert not rc and done == len(want) and cells == data + list(map(felt, want))
        end = len(words)+1
        for steps, stop in ([(n, None) for n in range(end+1)] +
                            [(end, vm.Addr(0, n)) for n in range(end)] +
                            [(end, vm.Addr(1, 2))]):
            expected = execute(False, steps, stop)
            assert execute(True, steps, stop) == expected
            if observe:
                traced = (vm.Regs * (steps+1))()
                grouped = (vm.Regs * (steps+1))()
                assert execute(False, steps, stop, traced) == expected
                assert execute(True, steps, stop, grouped) == expected
                for j in range(expected[1]):
                    assert traced[j].row() == grouped[j].row(), (words, steps, j)
    finally:
        casm.release(table)
        vm.free(machine)
        vm.release(program)


ap_copy = 0x48127fff7fff8000
fp_copy = 0x480a7ffe7fff8000
immediate = 0x480680017fff8000
copies = [ap_copy, fp_copy, immediate, vm.P-1, ap_copy, fp_copy]
frame = [{'ptr': [1, 2]}, {'felt': '17'}, {'felt': '9'}]
copy_prefixes(copies, frame)
copy_prefixes(copies, frame, capacity=6)
copy_prefixes(copies, frame, ap=5)
copy_prefixes([fp_copy, ap_copy, fp_copy], frame, ap=5)
copy_prefixes([ap_copy, ap_copy, 0x482480017fff8000, 5, ap_copy], frame)
copy_prefixes([ap_copy, fp_copy], [frame[0], frame[1], None, frame[2]])
copy_prefixes(copies, frame, fp=0)
copy_prefixes(copies, frame, fp=vm.MAX_WORD)
copy_prefixes(copies, [None, *frame[1:]])
copy_prefixes(copies, [frame[0], None, frame[2]])
copy_prefixes(copies, frame + [frame[2], frame[1]])
copy_prefixes([ap_copy, immediate], frame)
for delta in (-32768, 0, 32767):
    copy_prefixes([ap_copy, ap_copy + ((delta+1) << 32), fp_copy], frame)
for pc in (0, 1, 2, 4, 5):
    for offset in (0, 3, 128):
        item = {'TestLessThan': dict(lhs={'Immediate': '0x1'},
                                     rhs={'Immediate': '0x2'}, dst=ref(offset))}
        copy_prefixes(copies, frame, hints=[[pc, [item]]])
print('copy prefixes match reference across budget, stop, hint and operand boundaries')

# Four or more identical copies enter the snapshot loop. Cuts inside
# immediate data and near both endpoints must preserve the same prefix.
for pattern in ([ap_copy], [fp_copy], [immediate, 314], [ap_copy - (1 << 32)]):
    seq = pattern * 10
    for cut in (0, 1, 3, 4, 7, len(seq)-1):
        hint = {'TestLessThan': dict(lhs={'Immediate': '0x1'},
                                     rhs={'Immediate': '0x2'}, dst=ref(0))}
        copy_prefixes(seq, frame, capacity=16, hints=[[cut, [hint]]])
    copy_prefixes(seq, frame, capacity=9)
    copy_prefixes(seq, frame, capacity=15, ap=5)
    copy_prefixes(seq, [frame[0], None, frame[2]], capacity=16)
print('repeated-copy spans agree at stop, hint, gap and capacity boundaries')

# Mixed arithmetic, pointer offsets and copies. Hints must execute once,
# before a checked fault, and never at an unentered PC or immediate.
add = 0x482480017fff8000
mul = 0x484480017fff8000
pair = [0x48307ffe7fff8000, 0x48507ffe7fff8000]
for n in (0, 1, vm.MAX_WORD, 1 << 64, vm.P-1):
    for x in ({'ptr': [2, 0]}, {'ptr': [1, vm.MAX_WORD]}, {'felt': str(vm.P-1)}, None):
        stack = frame[:2] + [x]
        for words in ([add, n, ap_copy, fp_copy, add, 1], [mul, n, *pair, immediate, 1],
                      [ap_copy, add, n, *pair], [add, n, add], [add, n, vm.P-1]):
            copy_prefixes(words, stack)
            copy_prefixes(words, stack, capacity=4)
        copy_prefixes([add, n], stack, fp=vm.MAX_WORD)
        copy_prefixes([add, n], stack, ap=vm.MAX_WORD)

mixed = [ap_copy, add, 1, mul, 2, *pair, fp_copy]
for pc in range(len(mixed)):
    one = {'Immediate': '0x1'}
    op = {'TestLessThan': dict(lhs=one, rhs=one, dst=ref(0))}
    conflict = {'TestLessThan': dict(lhs=one, rhs={'Immediate': '0x2'}, dst=ref(0))}
    for hints in ([op], [op, op], [op, conflict]):
        copy_prefixes(mixed, frame, hints=[[pc, hints]])
print('arithmetic prefixes match across pointer, immediate and hint side exits')

# Failed arithmetic after completed copies or a pointer bump must leave
# the preceding values visible with no write for the failing instruction.
for src in ({'ptr': [1, 0]}, {'ptr': [1, vm.MAX_WORD-1]}, {'felt': str(1 << 250)}):
    for n in (0, 1, 2, vm.P-1):
        for cap in (5, 8, 9, 16):
            copy_prefixes([ap_copy, add, 1, add, n, mul, 2, *pair, fp_copy],
                          frame[:2] + [src], capacity=cap)
print('mixed append prefixes and side exits match with sparse or narrow stacks')

# Solve [ap-2] = [ap] * [ap-1] and its mirror, both with AP++.
# Compare every trace, prefix, failure, and deduced value to single steps.
for numerator, divisor in ((0, 0), (1, 0), (0, vm.P-1), (vm.P-1, 1),
                           (vm.P-1, vm.P-1), (1 << 128, 1 << 128),
                           (vm.MAX_WORD, 3), (vm.MAX_WORD, 7), (1200, 3),
                           (1 << 128, (1 << 128) + 1), (9, 1 << 192)):
    stack = [frame[0], felt(numerator), felt(divisor)]
    for word in (0x48507fff80007ffe, 0x485080007fff7ffe):
        copy_prefixes([word], stack)
        copy_prefixes([word], stack, capacity=3)
        copy_prefixes([word], stack + [felt(9)])
print('both deduced factors match across zero, equality, exact and nonintegral division')

# Unknown multiplier on either side, with denominators taken from a
# previous quotient, the same fixed slot, or changing immediate words.
for numerator, divisor in [(vm.P-1, 3), (11, 1 << 128)] + [
        (rng.randrange(1, vm.P), rng.randrange(1, vm.P)) for _ in range(6)]:
    stack = [frame[0], felt(numerator), felt(divisor)]
    for chain in (False, True):
        words, values = [], [numerator, divisor]
        for i in range(8):
            if chain:
                words.append(0x48507fff80007ffe if i % 2 else 0x485080007fff7ffe)
                a, b = values[-2:]
            else:
                words.append(0x4848800080007fff if i else 0x4848800080007ffe)
                a, b = values[-1] if i else numerator, divisor
            values.append(a * pow(b, -1, vm.P) % vm.P)
        copy_prefixes(words, stack, want=values[2:])
        copy_prefixes(words, stack, capacity=8)
        copy_prefixes(words, stack, hints=[[5, [op, conflict]]])
    words, values = [], [numerator]
    for b in (divisor, divisor, divisor ^ (1 << 192), divisor, 1 << 128):
        b = b % vm.P or 1
        words.extend([0x4844800180007fff, b])
        values.append(values[-1] * pow(b, -1, vm.P) % vm.P)
    copy_prefixes(words, stack[:2], ap=2, want=values[1:])
    copy_prefixes(words + [0x4844800180007fff, 0], stack[:2], ap=2)
print('inverse reuse matches single steps and independent modular division')

# Signed immediate additions use the word path only up to magnitude
# 2^64-1. Exercise the adjacent encodings, nonzero upper limbs and carry,
# borrow, field and pointer boundaries on both sides of an earlier copy.
for magnitude in (0, 1, 2, vm.MAX_WORD-1, vm.MAX_WORD, 1 << 64, (1 << 64) + 1):
    for immediate_word in {magnitude, (-magnitude) % vm.P}:
        values = [felt(a) for a in (0, 1, 2, vm.MAX_WORD, 1 << 64,
                                    (1 << 128) + 1, vm.P-2, vm.P-1)]
        values += [{'ptr': [2, offset]} for offset in (0, 1, 2, vm.MAX_WORD-1, vm.MAX_WORD)]
        for src in values:
            stack = frame[:2] + [src]
            copy_prefixes([ap_copy, add, immediate_word], stack)
            copy_prefixes([add, immediate_word, ap_copy], stack, capacity=4)
print('signed immediate additions match full field and relocatable arithmetic')

# Follow a successful append with every ordinary plan that can consume
# its already-fetched tag. Check the next row at every budget and stop.
# Capacity four leaves no space for another append, though a jump or a
# comparison can still succeed. A hint at the boundary must run exactly once.
for suffix in ([0x1104800180018000, 2], [0x208b7fff7fff7ffe],
               [0x010780017fff7fff, 2], [0x020680017fff7fff, 2],
               [0x040780017fff7fff, 1], [0x480080007fff8000],
               [0x40307fff7ffe7ffd]):
    for stack in (frame, [frame[0], felt(18), felt(9)],
                  [frame[0], {'ptr': [0, 2]}, {'ptr': [1, 1]}]):
        words = [ap_copy, *suffix, ap_copy]
        for cap in (4, 8):
            copy_prefixes(words, stack, capacity=cap)
            copy_prefixes(words, stack, capacity=cap, hints=[[1, [op, conflict]]])
print('append handoff preserves hints, trace, budgets, stop and fault positions')

# AP moves while op0 stays at [1:2]. Grouped reads must stop at holes,
# conflicting assignments, capacity and interior hints. A destination
# aliasing op0 may agree with the pointer but must never replace it.
ptr = {'ptr': [2, 0]}
loads = [0x480080007fff8000, 0x480080017ffe8000, 0x480080027ffd8000]
for source in ([felt(5), ptr, felt(6)], [felt(5), None, felt(6)], [felt(5)]):
    for prior in ([], [felt(5)], [felt(5), ptr], [felt(5), felt(6)]):
        stack = [felt(1), felt(2), ptr] + prior
        copy_prefixes(loads, stack, external=source)
        copy_prefixes(loads, stack, external=source, hints=[[1, [op, conflict]]])
    copy_prefixes(loads, [felt(1), felt(2), ptr], capacity=4, external=source)
    copy_prefixes([loads[0], loads[1]-2, loads[2]], [felt(1), felt(2), ptr],
                  external=source)

# Only the first two cells of each Pedersen instance are inputs.
# Both an absent output and a conflicting proposal need normal deduction.
stores = [0x400080007fff7ffd, 0x400080017fff7ffe, 0x400080027fff8000]
for stack in ([felt(1), felt(2), ptr], [felt(1), felt(2), ptr, felt(3)],
              [felt(1), None, ptr], [ptr, felt(2), ptr]):
    copy_prefixes(stores, stack, external=[], pedersen=True)
    copy_prefixes(stores, stack, external=[], pedersen=True, hints=[[1, [op, conflict]]])
print('indirect loads and builtin inputs preserve scalar deduction and trace')

# TestLessThan or TestLessThanOrEqual supplying a direct jnz predicate.
# The false branch executes an additional copy. Retain the witness on
# instruction failure, and never skip a second hint on the same PC.
jnz = 0x0a0680017fff8000
for kind in ('TestLessThan', 'TestLessThanOrEqual'):
    for rhs in ({'Immediate': hex(1 << 128)}, {'Deref': ref(-2)}):
        cond = {kind: dict(lhs={'Deref': ref(-1)}, rhs=rhs, dst=ref(0))}
        for a in ((1 << 128)-1, 1 << 128, (1 << 128)+1):
            stack = [felt(1), felt(1 << 128), felt(a)]
            for extra in ([], [felt(0)], [felt(1)]):
                copy_prefixes([jnz, 3, ap_copy, fp_copy], stack+extra, hints=[[0, [cond]]])
            copy_prefixes([jnz, 3, ap_copy, fp_copy], stack, hints=[[0, [cond, conflict]]])
            copy_prefixes([jnz, 3, ap_copy, fp_copy], stack, fp=0, hints=[[0, [cond]]])
            copy_prefixes([jnz, 3, ap_copy, fp_copy], stack, capacity=3, hints=[[0, [cond]]])
# The output can be a reserved AP hole or an FP-relative slot. A hint
# writing a different cell must never substitute its bit for the predicate.
for reg, off, word in [('AP', -3, jnz-3), ('AP', 1, jnz+1),
                       ('FP', 1, jnz + (1 << 48) + 1),
                       ('AP', 0, jnz - (8 << 56)), ('AP', 0, jnz-1)]:
    target = {'register': reg, 'offset': off}
    for left in [felt(1), felt(2), {'ptr': [1, 0]}, None]:
        cond = {'TestLessThan': dict(lhs={'Deref': ref(-1)},
                                    rhs={'Immediate': '0x2'}, dst=target)}
        for gap in (None, felt(1)):
            copy_prefixes([word, 3, ap_copy, fp_copy], [gap, felt(1), left, None, felt(0)],
                          hints=[[0, [cond]]])
print('hinted branch witnesses, taken paths, faults and stop positions match')

# The append loop may solve the missing addend at AP while it advances.
# Keep ordinary deduction on an occupied AP, absent or aliased inputs,
# or any register/offset pair that does not index the assigned prefix.
difference = 0x48307fff80007ffe
sub_imm = 0x4824800180007fff
sub_frame = 0x48297ffe80007fff
for x, y in ((felt(9), felt(2)), (felt(1), felt(2)), (felt(vm.P-1), felt(1 << 128)),
             (None, felt(1)), (felt(1), None), (ptr, ptr), (ptr, felt(1)),
             ({'ptr': [1, 5]}, ptr), ({'ptr': [1, 2]}, {'ptr': [1, 4]})):
    stack = [felt(2), x, y]
    for words in ([difference, difference, ap_copy, sub_imm, 5],
                  [sub_frame, difference, sub_imm, vm.P-1],
                  [ap_copy, difference, sub_imm, 0, fp_copy]):
        for slots in (stack, stack+[felt(7)], stack+[None, felt(8)]):
            copy_prefixes(words, slots)
        copy_prefixes(words, stack, capacity=4)
        copy_prefixes(words, stack, fp=0)
        copy_prefixes(words, stack, fp=vm.MAX_WORD)
        copy_prefixes(words, stack, hints=[[1, [op, conflict]]])
for delta in (0, 1, -32768, 32767):
    copy_prefixes([difference + ((delta+1) << 32), ap_copy], frame)
print('fresh and preassigned differences preserve both sides of every deduction')
