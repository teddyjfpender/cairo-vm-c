#!/usr/bin/env python3
"""Every kind of hint on every loop of the library.

HINTS is written from the definition of each hint in Cairo, not from
include/hint.def: the number that callers have compiled in, and what each
argument may hold. Each kind has runs with results computed here, and wrong
arguments of each type are derived from HINTS. All loops must give the same
answer and leave the same memory. A kind without a run is an error.

`kinds.py --by-kind` runs one kind after another, with a call of cvm_error before each.
research/costs.py counts instructions from one such call to the next.

casm.json has each form of an operand, and files that no compiler writes. The
Rust reader (bindings/rust/tests/casm.rs) must give the same answers, and the
Rust VM (fuzz/peer/src/classes.rs) the same values."""
import ctypes as c
import json
from math import gcd, isqrt
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import casm
import vm

P = vm.P
B = 1 << 128
W = 1 << 64

HINTS = {
    'AllocSegment': (0, 'dst:out'),
    'TestLessThan': (1, 'lhs:felt rhs:felt dst:out'),
    'TestLessThanOrEqual': (2, 'lhs:cell rhs:cell dst:out'),
    'LinearSplit': (3, 'value:felt scalar:felt max_x:felt x:out y:out'),
    'DivMod': (4, 'lhs:felt rhs:felt quotient:out remainder:out'),
    'WideMul128': (5, 'lhs:felt rhs:felt high:out low:out'),
    'Uint256DivMod': (6, 'dividend0:felt dividend1:felt divisor0:felt divisor1:felt '
                         'quotient0:out quotient1:out remainder0:out remainder1:out'),
    'Uint512DivModByUint256': (7, 'dividend0:felt dividend1:felt dividend2:felt dividend3:felt '
                                  'divisor0:felt divisor1:felt quotient0:out quotient1:out '
                                  'quotient2:out quotient3:out remainder0:out remainder1:out'),
    'SystemCall': (8, 'system:pointer'),
    'SquareRoot': (10, 'value:felt dst:out'),
    'Uint256SquareRoot': (11, 'value_low:felt value_high:felt sqrt0:out sqrt1:out remainder_low:out '
                              'remainder_high:out sqrt_mul_2_minus_remainder_ge_u128:out'),
    'TestLessThanOrEqualAddress': (12, 'lhs:cell rhs:cell dst:out'),
    'FieldSqrt': (13, 'val:felt sqrt:out'),
    'AssertLeFindSmallArcs': (14, 'range_check_ptr:pointer a:felt b:felt'),
    'AssertLeIsFirstArcExcluded': (15, 'skip_exclude_a_flag:out'),
    'AssertLeIsSecondArcExcluded': (16, 'skip_exclude_b_minus_a:out'),
    'AllocConstantSize': (17, 'size:felt dst:out'),
    'AllocFelt252Dict': (18, 'segment_arena_ptr:pointer'),
    'Felt252DictEntryInit': (19, 'dict_ptr:pointer key:felt'),
    'Felt252DictEntryUpdate': (20, 'dict_ptr:pointer value:cell'),
    'GetSegmentArenaIndex': (21, 'dict_end_ptr:pointer dict_index:out'),
    'InitSquashData': (22, 'dict_accesses:pointer ptr_diff:ignored n_accesses:felt '
                           'big_keys:out first_key:out'),
    'GetCurrentAccessIndex': (23, 'range_check_ptr:pointer'),
    'ShouldSkipSquashLoop': (24, 'should_skip_loop:out'),
    'GetCurrentAccessDelta': (25, 'index_delta_minus1:out'),
    'ShouldContinueSquashLoop': (26, 'should_continue:out'),
    'GetNextDictKey': (27, 'next_key:out'),
    'U256InvModN': (28, 'b0:felt b1:felt n0:felt n1:felt g0_or_no_inv:out g1_option:out '
                        's_or_r0:out s_or_r1:out t_or_k0:out t_or_k1:out'),
    'EvalCircuit': (29, 'n_add_mods:felt add_mod_builtin:pointer n_mul_mods:felt '
                        'mul_mod_builtin:pointer'),
    'RandomEcPoint': (30, 'x:out y:out'),
    'Felt252DictRead': (31, 'dict_ptr:pointer key:felt value_dst:out'),
    'Felt252DictWrite': (32, 'dict_ptr:pointer key:felt value:cell'),
    'AssertCurrentAccessIndicesIsEmpty': (33, ''),
    'AssertAllAccessesUsed': (34, 'n_used_accesses:never'),
    'AssertAllKeysUsed': (35, ''),
    'AssertLeAssertThirdArcExcluded': (36, ''),
    'AssertLtAssertValidInput': (37, 'a:ignored b:ignored'),
    'DebugPrint': (38, 'start:pointer end:pointer'),
}
REFUSED = ('Cheatcode AddRelocationRule WriteRunParam AddMarker AddTrace SetMarker Blake2sCompress '
           'SetBlockNumber SetBlockTimestamp SetCallerAddress SetContractAddress '
           'SetSequencerAddress SetSignature SetVersion SetAccountContractAddress SetMaxFee '
           'SetTransactionHash SetChainId SetNonce PopLog Uint256DivMod AllocDictFeltTo '
           'DictFeltToRead DictFeltToWrite GetDictIndex SetDictTrackerEnd EnterDictSquashScope '
           'DictSquashHints EnterScope ExitScope').split()

# ---- One run on one loop -------------------------------------------------

FP, AP, FRESH = 40, 60, 7
SIZES = [64, 96, 32, 32, 32, 32, 32] + [32] * 4
NOP = 0x400b7fff7fff7fff            # assert [fp-1] = [fp-1]
Callback = c.CFUNCTYPE(c.c_int, vm.Ptr, vm.Ptr, vm.Addr)
observe = vm.bind('observe_hinted', c.c_int, vm.Ptr, vm.Ptr, c.POINTER(casm.Host), vm.Word,
                  c.POINTER(vm.Addr), c.POINTER(vm.Regs), c.POINTER(vm.Word))
POINT = (0x49ee3eba8c1600700ee1b87eb599f16716b0b1022947733551fde4050ca6804,
         0x3ca0cfe4b3bc6ddf346d49d06ea0ed34e621062c0e056c1d0405d266e10268a)


def felt(x):
    return vm.Felt((vm.Word * 4)(*(x >> (64*i) & W-1 for i in range(4))))


POINTS = (vm.Felt * 2)(*map(felt, POINT))      # the library borrows them


def cell(x):
    if isinstance(x, tuple):
        return vm.Value(2, vm.Payload(p=vm.Addr(*x)))
    return vm.Value(1, vm.Payload(f=felt(x)))


@Callback
def syscall(_, machine, at):
    return vm.write(machine, vm.Addr(at.seg, at.off + 1), cell(77))


def at(i):
    return 1, FP + i


def store(pointer, offset, source):
    """assert [[fp+pointer] + offset] = [fp+source]"""
    offsets = offset + 32768 << 32 | pointer + 32768 << 16 | source + 32768
    return 0x4003 << 48 | offsets


def run(loop, steps, cells, fresh=FRESH, serve=True):
    """steps are pairs of the hints before an instruction and the instruction."""
    words = [word for _, word in steps] + [NOP]
    program = vm.program((vm.Felt * len(words))(*map(felt, words)), len(words))
    machine = vm.new(program, (vm.Word * len(SIZES))(*SIZES), len(SIZES), 0)
    assert program and machine
    table = casm.compile_hints(program, [[pc, items] for pc, (items, _) in enumerate(steps)])
    try:
        assert not casm.dict_reserve(machine, 3, 4)
        assert not casm.circuit_reserve(machine, 4)
        assert not casm.points(machine, POINTS, 1)
        for place, x in {at(-1): 5, **cells}.items():
            assert not vm.write(machine, vm.Addr(*place), cell(x)), place
        vm.start(machine, vm.Regs(vm.Addr(), AP, FP))
        host = casm.Host(fresh, c.cast(syscall, vm.Ptr) if serve else None)
        done, rows, n = vm.Word(), (vm.Regs * len(steps))(), len(steps)
        if loop == 'class, traced':
            status = observe(machine, table, host, n, None, rows, done)
        else:
            status = casm.run(machine, table, host, n, None, rows if 'traced' in loop else None,
                              done, 'fast' in loop)
        memory = {}
        for seg in range(1, len(SIZES)):
            for i in range(vm.size(machine, seg)):
                x = vm.read(machine, vm.Addr(seg, i))
                if x.kind:
                    memory[seg, i] = int(x.v.f) if x.kind == 1 else (x.v.p.seg, x.v.p.off)
        return status, done.value, memory, host.next_segment
    finally:
        casm.release(table)
        vm.free(machine)
        vm.release(program)


def everywhere(*args, **options):
    """The class loop, its traced form, the checked loop and the last two traced."""
    first, *others = (run(loop, *args, **options) for loop in
                      ('fast', 'class, traced', 'checked', 'fast, traced', 'checked, traced'))
    assert all(other == first for other in others), (first, others)
    return first


# ---- Arguments as a CASM file has them ------------------------------------

def ref(i):
    # Half of the cells relative to ap, so both registers are in use.
    return {'register': 'AP', 'offset': i + FP - AP} if i % 2 else {'register': 'FP', 'offset': i}


def imm(x):
    return {'Immediate': hex(x)}


def deref(i):
    return {'Deref': ref(i)}


def plus(i, x):
    return {'BinOp': {'op': 'Add', 'a': ref(i), 'b': imm(x)}}


def item(name, args):
    return {name: args} if args else name


ran = {name: 0 for name in HINTS}
wrong = 0
waiting = [] if sys.argv[1:] == ['--by-kind'] else None


def fails(what, steps, cells, reference, error=None, **options):
    """A failed hint is the last thing that happens and leaves nothing behind."""
    global wrong
    if waiting is not None and isinstance(what, str):
        return                                  # it belongs to no kind
    status, done, memory, fresh = everywhere(steps, cells, **options)
    assert status and done == len(steps)-1, what
    assert error is None or vm.error(status) == error, (what, vm.error(status))
    if reference is not None:
        assert (memory, fresh) == reference, what
    wrong += 1


def check(name, values, want, before=(), cells=None, fresh=FRESH, grown=FRESH):
    """Run the hint with each input in a cell and as an immediate. Outputs go to
    cells 10, 11 ... in the order of HINTS. want maps an output or an address to
    what is there afterwards. Then derive the wrong arguments."""
    if waiting is None:
        works(name, values, want, before, cells, fresh, grown)
    else:
        waiting.append((name, (values, want, before, dict(cells or {}), fresh, grown)))


def works(name, values, want, before, cells, fresh, grown):
    types = dict(x.split(':') for x in HINTS[name][1].split())
    cells = dict(cells or {})
    args = {}
    outputs = [key for key, kind in types.items() if kind in ('out', 'never')]
    inputs = [key for key in types if key not in outputs]
    assert len(inputs) == len(values)
    places = {key: 10+i for i, key in enumerate(outputs)}
    args.update({key: ref(places[key]) for key in outputs})
    for i, (key, x) in enumerate(zip(inputs, values)):
        args[key] = deref(i)
        cells[at(i)] = x
    prefix = [(hints, word) for hints, word in before]
    steps = [*prefix, ([item(name, args)], NOP)]
    result = {at(places[key]) if key in places else key: x for key, x in want.items()}

    if prefix:
        status, done, memory, start = everywhere(prefix, cells, fresh=fresh)
        assert not status and done == len(prefix), (name, vm.error(status))
    else:
        memory, start = {at(-1): 5, **cells}, fresh
    status, done, after, end = everywhere(steps, cells, fresh=fresh)
    assert not status and done == len(steps), (name, values, vm.error(status))
    assert after == {**memory, **result} and end == grown, (name, values, want, after)
    ran[name] += 1

    # The same with constants.
    fixed = {**args, **{key: imm(x) for key, x in zip(inputs, values)
                        if types[key] != 'pointer' and not isinstance(x, tuple)}}
    if fixed != args:
        assert everywhere([*prefix, ([item(name, fixed)], NOP)], cells, fresh=fresh)[2] == after

    kept = memory, start
    for i, key in enumerate(inputs):
        kind = types[key]
        place = at(i)
        if kind == 'ignored':
            assert not everywhere(steps, {**cells, place: (1, 0)}, fresh=fresh)[0]
            continue
        def altered(x):
            changed = {**cells, place: x}
            return changed, ({**memory, place: x}, start)
        def empty():
            return ({k: x for k, x in cells.items() if k != place},
                    ({k: x for k, x in memory.items() if k != place}, start))
        if any(place == at(word >> 16 & 65535 ^ 32768) for _, word in prefix if word != NOP):
            continue                            # the steps before need this cell
        used = any(str(deref(i)) in str(hints) for hints, _ in prefix)
        if used:
            continue
        fails((name, key, 'missing'), steps, empty()[0], empty()[1], fresh=fresh)
        if kind == 'felt':
            fails((name, key, 'pointer'), steps, *altered((1, 0)), fresh=fresh)
        if kind == 'pointer':
            fails((name, key, 'felt'), steps, *altered(3), fresh=fresh)
            fails((name, key, 'before its segment'),
                  [*prefix, ([item(name, {**args, key: plus(i, P - values[i][1] - 1)})], NOP)],
                  cells, kept, fresh=fresh)
        if kind == 'pointer':
            try:
                casm.translate(0, {name: {**args, key: imm(3)}})
            except casm.HintError:
                pass
            else:
                raise AssertionError((name, key, 'a constant is no pointer'))
    for key, x in want.items():
        # Equal values may be there before. Any other is a conflict. A segment
        # that a hint creates must be empty, so there the program writes them.
        place = at(places[key]) if key in places else key
        for value in (x, 6 if x == 5 else 5):
            there = {place: value}
            path = steps
            if place[0] >= FRESH:
                there = {at(35): place, at(36): value}
                path = [*prefix, ([], store(35, 0, 36)), steps[-1]]
            if value == x:
                assert not everywhere(path, {**cells, **there}, fresh=fresh)[0], (name, key)
            else:
                fails((name, key, 'conflict'), path, {**cells, **there},
                      ({**memory, **there, place: value}, start), fresh=fresh)


# ---- The kinds -------------------------------------------------------------

def limbs(x, n=2):
    return [x >> 128*i & B-1 for i in range(n)]


def numbers():
    big = B*B - 1
    for x, y in ((3, 4), (4, 4), (P-1, 0), (P-2, P-1)):
        check('TestLessThan', [x, y], {'dst': int(x < y)})
        for name in ('TestLessThanOrEqual', 'TestLessThanOrEqualAddress'):
            check(name, [x, y], {'dst': int(x <= y)})
    # Addresses are ordered by segment and offset and come before all felts.
    order = [(2, 3), (2, 4), (3, 0), 0, P-1]
    for i in range(4):
        for name in ('TestLessThanOrEqual', 'TestLessThanOrEqualAddress'):
            check(name, order[i:i+2], {'dst': 1})
            check(name, order[i:i+2][::-1], {'dst': 0})
    for x, scalar, cap in ((100, 7, 50), (100, 7, 3), (P-1, 1, B-1), (P-1, P-1, P-1)):
        q = min(x // scalar, cap)
        check('LinearSplit', [x, scalar, cap], {'x': q, 'y': (x - q*scalar) % P})
    for x, y in ((100, 7), (P-1, 1), (P-1, W), (P-1, B), (0, P-1)):
        check('DivMod', [x, y], {'quotient': x // y, 'remainder': x % y})
    for x, y in ((3, 5), (B-1, B-1)):
        check('WideMul128', [x, y], {'low': x*y % B, 'high': x*y // B})
    for x, y in ((5*B + 3, 2), (big, 1), (big, big), (1, big)):
        q, r = map(limbs, divmod(x, y))
        check('Uint256DivMod', limbs(x) + limbs(y),
              dict(quotient0=q[0], quotient1=q[1], remainder0=r[0], remainder1=r[1]))
    for x, y in ((7*B**3 + 5, 3*B), (B**4 - 1, 1), (B**4 - 1, big), (B**4 - 2, big - 1)):
        q, r = limbs(x // y, 4), limbs(x % y)
        check('Uint512DivModByUint256', limbs(x, 4) + limbs(y),
              {**{f'quotient{i}': n for i, n in enumerate(q)}, 'remainder0': r[0], 'remainder1': r[1]})
    for x in (0, 17, P-1):
        check('SquareRoot', [x], {'dst': isqrt(x)})
    for x in (17, B*B - 1, (B-1)**2):
        root = isqrt(x)
        rest = x - root*root
        check('Uint256SquareRoot', limbs(x),
              dict(sqrt0=root % W, sqrt1=root // W, remainder_low=rest % B, remainder_high=rest // B,
                   sqrt_mul_2_minus_remainder_ge_u128=int(2*root - rest >= B)))
    # 3 generates the field, so 3 y^2 is no square and the hint takes 9 y^2.
    for y in (5, P-1, P//2):
        for k in (1, 3):
            check('FieldSqrt', [k*y*y % P], {'sqrt': min(k*y % P, -k*y % P)})
    for x, n in ((3, 7), (B*B - 2, B*B - 1), (4, 6), (9, 6), (5, 1)):
        g = gcd(x, n)
        if g == 1 and n > 1:
            r = pow(x, -1, n)
            s, t = limbs(r), limbs((x*r - 1) // n)
            want = dict(g0_or_no_inv=0)
        else:
            g = g if g % 2 or g == 1 else 2
            s, t = limbs(x // g), limbs(n // g)
            want = dict(g0_or_no_inv=g % B, g1_option=g // B)
        check('U256InvModN', limbs(x) + limbs(n),
              dict(want, s_or_r0=s[0], s_or_r1=s[1], t_or_k0=t[0], t_or_k1=t[1]))
    for name, values in (('DivMod', [1, 0]), ('LinearSplit', [1, 0, 1]), ('WideMul128', [B, 1]),
                         ('WideMul128', [1, B]), ('Uint256DivMod', [1, 0, 0, 0]),
                         ('Uint256DivMod', [B, 0, 1, 0]), ('Uint256SquareRoot', [0, B]),
                         ('Uint512DivModByUint256', [0, 0, 0, B, 1, 0]),
                         ('U256InvModN', [1, 0, 0, 0])):
        kinds = [x.split(':') for x in HINTS[name][1].split()]
        names = [key for key, kind in kinds if kind == 'out']
        args = {key: imm(x) for (key, kind), x in zip(kinds, values) if kind != 'out'}
        args.update({key: ref(10+i) for i, key in enumerate(names)})
        fails((name, values), [([{name: args}], NOP)], {}, ({at(-1): 5}, FRESH))


def arcs(a, b):
    """The two shorter of the arcs 0..a..b..P-1 as (remainder, quotient) by
    ceil(P/3/2^128) and ceil(P/2/2^128), and which one is left out."""
    order = sorted([(a, 0), (b - a, 1), (P-1 - b, 2)])
    words = []
    for (length, _), k in zip(order, (3, 2)):
        q, r = divmod(length, -(-P // (k*B)))
        words += [r, q]
    return words, order[2][1]


def comparisons():
    for a, b in ((5, 9), (5, P-1), (P-3, P-1), (0, 0)):
        words, left_out = arcs(a, b)
        check('AssertLeFindSmallArcs', [(4, 1), a, b], {(4, 1+i): x for i, x in enumerate(words)})
        first = [([{'AssertLeFindSmallArcs': {'range_check_ptr': deref(20), 'a': imm(a), 'b': imm(b)}}],
                  NOP)]
        there = {at(20): (4, 1)}
        check('AssertLeIsFirstArcExcluded', [], {'skip_exclude_a_flag': int(left_out != 0)},
              first, there)
        check('AssertLeIsSecondArcExcluded', [], {'skip_exclude_b_minus_a': int(left_out != 1)},
              first, there)
        check('AssertLeAssertThirdArcExcluded', [], {}, first, there)
    for name in ('AssertLeIsFirstArcExcluded', 'AssertLeIsSecondArcExcluded'):
        fails((name, 'no arcs'), [([{name: {HINTS[name][1].split(':')[0]: ref(10)}}], NOP)], {}, None)


def memory():
    new, last = (FRESH, 0), len(SIZES)
    check('AllocSegment', [], {'dst': new}, grown=FRESH+1)
    check('AllocSegment', [], {'dst': (last-1, 0)}, fresh=last-1, grown=last)
    check('AllocConstantSize', [3], {'dst': new}, grown=FRESH+1)
    two = [([{'AllocConstantSize': {'size': imm(3), 'dst': ref(20)}}], NOP)]
    check('AllocConstantSize', [W-4], {'dst': (FRESH, 3)}, two, grown=FRESH+1)
    alloc = {'AllocSegment': {'dst': ref(10)}}
    fails('no segment left', [([alloc], NOP)], {}, None, fresh=last)
    fails('segment in use', [([alloc], NOP)], {(FRESH, 0): 1}, None)
    for size in (W-3, W):
        fails('object too large', [*two, ([{'AllocConstantSize': {'size': imm(size), 'dst': ref(10)}}],
                                          NOP)], {}, None)
    check('SystemCall', [(5, 2)], {(5, 3): 77})
    fails('no handler', [([{'SystemCall': {'system': deref(0)}}], NOP)], {at(0): (5, 2)}, None,
          serve=False)
    check('RandomEcPoint', [], {'x': POINT[0], 'y': POINT[1]})
    draw = [{'RandomEcPoint': {'x': ref(12), 'y': ref(13)}}]
    fails('no point left', [(draw, NOP), ([{'RandomEcPoint': {'x': ref(10), 'y': ref(11)}}], NOP)], {},
          None)
    check('DebugPrint', [(5, 0), (5, 3)], {}, cells={(5, 0): 1, (5, 1): P-1, (5, 2): 0})
    check('DebugPrint', [(5, 9), (5, 9)], {})
    span = {'DebugPrint': {'start': deref(0), 'end': deref(1)}}
    for cells in ({at(1): (5, 2), (5, 0): 1}, {at(1): (5, 2), (5, 0): 1, (5, 1): (5, 0)},
                  {at(1): (4, 0)}):
        fails('a span that is no array of felts', [([span], NOP)], {at(0): (5, 0), **cells}, None)
    fails('a span that ends before it starts', [([span], NOP)], {at(0): (5, 1), at(1): (5, 0), (5, 1): 1},
          None)


def dictionaries():
    """The arena at segment 2 keeps (infos, dictionaries, squashed) and the first
    dictionary is the first fresh segment."""
    arena = {(2, 0): (3, 0), (2, 1): 0, (2, 2): 0}
    d = FRESH
    check('AllocFelt252Dict', [(2, 3)], {(3, 0): (d, 0)}, cells=arena, grown=d+1)
    huge = {(2, 0): (3, 0), (2, 1): W, (2, 2): 0}
    fails('too many dictionaries', [([{'AllocFelt252Dict': {'segment_arena_ptr': deref(0)}}], NOP)],
          {at(0): (2, 3), **huge}, None)

    # Cells 20 and 21 are the arena and the dictionary, 22 to 25 hold values.
    new = [{'AllocFelt252Dict': {'segment_arena_ptr': deref(20)}}]
    known = {**arena, at(20): (2, 3), at(21): (d, 0), at(22): P-1, at(23): 7, at(24): 8, at(25): B}
    grown = dict(cells=known, grown=d+1)

    def write(row, key, value, by='Felt252DictWrite'):
        """One access as a compiler writes it: the key, the hint and the new value."""
        entry = plus(21, 3*row)
        steps = [([{'Felt252DictEntryInit': {'dict_ptr': entry, 'key': deref(key)}}]
                  if by != 'Felt252DictWrite' else
                  [{by: {'dict_ptr': entry, 'key': deref(key), 'value': deref(value)}}],
                  store(21, 3*row, key)),
                 ([{by: {'dict_ptr': plus(21, 3*row+3), 'value': deref(value)}}]
                  if by != 'Felt252DictWrite' else [], store(21, 3*row+2, value))]
        return steps

    empty = [(new, NOP)]
    check('GetSegmentArenaIndex', [(d, 9)], {'dict_index': 0}, empty, **grown)
    for key in (0, P-1):
        check('Felt252DictEntryInit', [(d, 0), key], {(d, 1): 0}, empty, **grown)
        check('Felt252DictRead', [(d, 0), key], {'value_dst': 0}, empty, **grown)
        for value in (3, P-1, (5, 1)):
            check('Felt252DictWrite', [(d, 0), key, value], {(d, 1): 0}, empty, **grown)
    # What one of the two generations of hints writes, both read. Dictionaries
    # that change hands between them are what a class of 1.0.0-alpha.7 can have.
    for by in ('Felt252DictWrite', 'Felt252DictEntryUpdate'):
        steps = [*empty, *write(0, 22, 23, by)]
        there = dict(grown)
        check('Felt252DictEntryInit', [(d, 3), P-1], {(d, 4): 7}, steps, **there)
        check('Felt252DictRead', [(d, 3), P-1], {'value_dst': 7}, steps, **there)
        check('Felt252DictRead', [(d, 3), P-2], {'value_dst': 0}, steps, **there)
        check('Felt252DictWrite', [(d, 3), P-1, 8], {(d, 4): 7}, steps, **there)
        check('Felt252DictEntryUpdate', [(d, 3), 8], {}, steps, **there)
        again = [*steps, *write(1, 22, 24, by)]
        check('Felt252DictRead', [(d, 6), P-1], {'value_dst': 8}, again, **there)
        # Reading an unknown key takes no room, a third one fits and a fourth not.
        three = [*again, *write(2, 23, 23, by), *write(3, 24, 24, by)]
        check('Felt252DictRead', [(d, 12), 1], {'value_dst': 0}, three, **there)
        full = {'dict_ptr': plus(21, 12), 'key': imm(1), 'value': imm(1)}
        fails('no room for a key', [*three, ([{'Felt252DictWrite': full}], NOP)], known, None)
        check('Felt252DictWrite', [(d, 12), 8, 3], {(d, 13): 8}, three, **there)
    for name, args in (('Felt252DictRead', {'key': imm(1), 'value_dst': ref(10)}),
                       ('Felt252DictWrite', {'key': imm(1), 'value': imm(1)}),
                       ('Felt252DictEntryInit', {'key': imm(1)}),
                       ('Felt252DictEntryUpdate', {'value': imm(1)})):
        other = [{name: {'dict_ptr': plus(0, 3), **args}}]
        fails((name, 'not a dictionary'), [*empty, (other, NOP)],
              {**known, at(0): (5, 0), (5, 0): 1}, None)
    for name in ('Felt252DictEntryInit', 'Felt252DictWrite'):
        value = {'value': imm(1)} if name == 'Felt252DictWrite' else {}
        end = [{name: {'dict_ptr': deref(0), 'key': imm(1), **value}}]
        fails((name, 'the last address'), [*empty, (end, NOP)], {**known, at(0): (d, W-1)}, None)

    # A squash of the keys 2^128, 7, 2^128 as rows (key, old, new) at 5.
    rows = {**known, (5, 0): B, (5, 3): 7, (5, 6): B, at(26): (5, 0), at(27): (4, 0)}
    begin = [{'InitSquashData': {'dict_accesses': deref(26), 'ptr_diff': imm(9), 'n_accesses': imm(3),
                                 'big_keys': ref(30), 'first_key': ref(31)}}]
    grown = {'cells': rows}
    check('InitSquashData', [(5, 0), 9, 3], {'big_keys': 1, 'first_key': 7}, **grown)
    check('InitSquashData', [(5, 3), 3, 1], {'big_keys': 0, 'first_key': 7}, **grown)
    for n in (0, 5, W):
        args = begin[0]['InitSquashData']
        fails(('squash', n), [([{'InitSquashData': {**args, 'n_accesses': imm(n)}}], NOP)], rows, None)
    state = [(begin, NOP)]
    check('GetCurrentAccessIndex', [(4, 1)], {(4, 1): 1}, state, **grown)
    check('ShouldSkipSquashLoop', [], {'should_skip_loop': 1}, state, **grown)
    check('ShouldContinueSquashLoop', [], {'should_continue': 0}, state, **grown)
    check('GetNextDictKey', [], {'next_key': B}, state, **grown)
    state = [(begin + [{'GetNextDictKey': {'next_key': ref(32)}}], NOP)]
    check('GetCurrentAccessIndex', [(4, 1)], {(4, 1): 0}, state, **grown)
    check('ShouldSkipSquashLoop', [], {'should_skip_loop': 0}, state, **grown)
    check('ShouldContinueSquashLoop', [], {'should_continue': 1}, state, **grown)
    check('GetCurrentAccessDelta', [], {'index_delta_minus1': 1}, state, **grown)
    fails('the key has more accesses', [*state, ([{'GetNextDictKey': {'next_key': ref(10)}}], NOP)],
          rows, None)
    state = [(state[0][0] + [{'GetCurrentAccessDelta': {'index_delta_minus1': ref(33)}}], NOP)]
    for name, key in (('GetCurrentAccessDelta', 'index_delta_minus1'), ('GetNextDictKey', 'next_key')):
        fails((name, 'at the end'), [*state, ([{name: {key: ref(10)}}], NOP)], rows, None)
    for name in ('AssertCurrentAccessIndicesIsEmpty', 'AssertAllAccessesUsed', 'AssertAllKeysUsed'):
        check(name, [], {}, state, **grown)
    check('AssertLtAssertValidInput', [9, 5], {})


def circuits():
    """One addition a + b modulo n. add_mod and mul_mod are at 2 and 3, the
    values from (4, 0) and the offsets of the gate at (5, 0)."""
    def words(x):
        return [x >> 96*i & (1 << 96)-1 for i in range(4)]
    top = (1 << 384) - 1
    for n, a, b in ((17, 9, 12), (top, top-1, top-1)):
        cells = {(2, 5): (5, 0), (3, 4): (4, 0), (3, 5): (6, 0)}
        cells.update({(3, i): x for i, x in enumerate(words(n))})
        for j, x in enumerate((a, b)):
            cells.update({(4, 4*j + i): word for i, word in enumerate(words(x))})
        cells.update({(5, i): 4*i for i in range(3)})
        want = {(4, 8+i): x for i, x in enumerate(words((a + b) % n))}
        want.update({(2, i): x for i, x in enumerate(words(n))})
        want.update({(2, 4): (4, 0), (2, 6): 1})
        check('EvalCircuit', [1, (2, 0), 0, (3, 0)], want, cells=cells)
    too_many = {'n_add_mods': imm(W), 'add_mod_builtin': deref(1), 'n_mul_mods': imm(0),
                'mul_mod_builtin': deref(3)}
    fails('too many gates', [([{'EvalCircuit': too_many}], NOP)],
          {**cells, at(1): (2, 0), at(3): (3, 0)}, None)


def operands(file):
    """Each form of an operand: what the loader reads and what the VM finds."""
    number = lambda x: tuple(x) if isinstance(x, list) else int(x, 16)
    assert (file['ap'], file['fp']) == (AP, FP)
    cells = {(seg, off): number(x) for seg, off, x in file['cells']}
    for row in file['operands']:
        operand, value = row['operand'], row['value']
        x = casm.expression(operand)
        assert [x.kind, x.a.fp, x.a.offset, x.b.fp, x.b.offset, hex(int(x.imm))] == row['read'], operand
        name = 'TestLessThanOrEqualAddress'
        if value is None:
            fails(operand, [([{name: {'lhs': operand, 'rhs': imm(0), 'dst': ref(10)}}], NOP)], cells,
                  ({at(-1): 5, **cells}, FRESH), error=row['error'].encode())
            continue
        # Neither above nor below what it should be.
        there = {**cells, at(20): number(value)}
        for pair in ((operand, deref(20)), (deref(20), operand)):
            args = {'lhs': pair[0], 'rhs': pair[1], 'dst': ref(10)}
            status, _, after, _ = everywhere([([{name: args}], NOP)], there)
            assert not status and after == {at(-1): 5, **there, at(10): 1}, (operand, value)


def refuses(call, *args, text):
    try:
        call(*args)
    except casm.HintError as error:
        assert str(error).startswith(text), (args, text, str(error))
    else:
        raise AssertionError(f'{args} loads')


def loading(file):
    """What the table says, and how a CASM file that cannot run is refused."""
    served = {(name, row.kind) for name, rows in casm.HINTS.items() for row in rows if not row.refused}
    refused = {name for name, rows in casm.HINTS.items() for row in rows if row.refused}
    differ = served ^ {(name, number) for name, (number, _) in HINTS.items()} or refused ^ set(REFUSED)
    assert not differ, (f'{sorted(differ)}: include/hint.def and the lists HINTS and REFUSED of '
                        'tests/kinds.py differ. docs/hints.md says what a new hint needs')
    for name in REFUSED:
        assert len(casm.HINTS[name][-1].refused) > 40
        refuses(casm.translate, 7, {name: {'any': 'thing'}},
                text=f'hint {name} at 7: {casm.HINTS[name][-1].refused}')
        assert casm.refused(casm.Hint(7, casm.HINTS[name][-1].kind))
    good = {'TestLessThan': {'lhs': imm(1), 'rhs': imm(2), 'dst': ref(1)}}
    less = good['TestLessThan']
    for operand in file['malformed']:
        refuses(casm.translate, 3, {'TestLessThan': {**less, 'lhs': operand}},
                text='hint TestLessThan at 3: argument lhs is malformed')
    for hint, text in file['hints']:
        refuses(casm.read_hints, [[3, [hint]]], text=text)
    for table, text in file['tables']:
        refuses(casm.read_hints, table, text=text)
    program = vm.program((vm.Felt * 2)(felt(NOP), felt(NOP)), 2)
    for table, text in file['two_words']:
        refuses(casm.compile_hints, program, table, text=text)
    vm.release(program)
    for x, n in (('-0x1', P-1), (hex(2*P + 3), 3), (hex(-P), 0), (hex(P-1), P-1)):
        hint = casm.translate(0, {'TestLessThan': {**less, 'lhs': {'Immediate': x}}})
        assert int(hint.args[0].imm) == n
    # Numbers that no row has, and operands that the grammar of CASM lacks.
    for kind in (-1, 9, len(HINTS)+1, 999, 1000+len(REFUSED), 2**31-1, -2**31):
        assert casm.refused(casm.Hint(0, kind)), kind
    for bad in (casm.Expr(7), casm.Expr(-1), casm.Expr(0, imm=felt(P)), casm.Expr(1, casm.Ref(2, 0)),
                casm.Expr(1, casm.Ref(0, 32768)), casm.Expr(2, casm.Ref(), casm.Ref(0, -32769)),
                casm.Expr(3, imm=felt(P)), casm.Expr(4, casm.Ref(-1, 0)), casm.Expr(5, casm.Ref(), casm.Ref(2)),
                casm.Expr(6, casm.Ref(), casm.Ref(1, 2**31-1))):
        hint = casm.translate(0, good)
        assert not casm.refused(hint)
        hint.args[1] = bad
        assert casm.refused(hint) == b'an input is not one that a compiler writes'
    hint = casm.translate(0, good)
    hint.out[0].fp = 2
    assert casm.refused(hint) == b'an output is not one that a compiler writes'


numbers()
comparisons()
memory()
dictionaries()
circuits()
if waiting is not None:
    for kind in HINTS:
        vm.lib.cvm_error(0)
        for name, rest in waiting:
            if name == kind:
                works(name, *rest)
    vm.lib.cvm_error(0)
    sys.exit(print(*HINTS))
CASM = json.loads(Path(__file__).with_name('casm.json').read_text())
operands(CASM)
loading(CASM)
missing = [name for name, count in ran.items() if not count]
assert not missing, f'no run for {missing}: add a check. docs/hints.md says how'
print(f'{len(ran)} kinds of hints: {sum(ran.values())} runs with known results and {wrong} failures,'
      f' equal on five loops. {len(REFUSED)} hints refused by name')
