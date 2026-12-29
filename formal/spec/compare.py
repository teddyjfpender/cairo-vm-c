"""Compare the C library with the definitions, on published edge cases and random input.

  make check-spec
  make check-spec SEED=0x1f     the same with other inputs

The definitions answer through build/oracle, which is compiled from the Lean
files. Every answer has to agree: results, refusals, the number of completed
steps, registers, memory. An exit code of 1 comes with the request that
differs, which can be given to build/oracle again. Each part names the kinds of
input it has to reach, says how many of each ran, and fails if a kind had none.
"""
import argparse
from collections import Counter
import ctypes as c
import hashlib
import os
from pathlib import Path
from random import Random
import re
import shlex
import struct
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import casm
import run as proofs
import vm
from vm import Addr, Felt, P, Payload, Regs, Value, Word, lib

R = 1 << 256
ORDER = 0x800000000000010ffffffffffffffffb781126dcae7b2321e66a241adc64d2f
G = (0x1ef15c18599971b7beced415a40f0c7deacfd9b0d1819e03d723d8bc943cfca,
     0x5668060aa49730b7be4801df46ec62de53ecd11abe43a32873000c36e8dc1f)
# The names of the refusals, in the order of CvmError in include/cvm.h.
ERRORS = ['none', 'instruction', 'operand', 'address', 'missing', 'conflict', 'assertion',
          'math', 'extension', 'limit', 'builtin', 'hint', 'identity']
bind = vm.bind('bind', c.c_int, vm.Ptr, c.c_long, c.c_int)
observe = vm.bind('observe_hinted', c.c_int, *casm.run.argtypes[:-1])
RANGE128 = 2
# Compare single steps, the fast VM and the class API with an empty hint table.
# Both fast APIs share run_class with and without rows. The last variant also
# removes the stop address so that the same program may run a longer prefix.
LOOPS = ['single', 'fast', 'class', 'class with rows', 'fast without rows', 'fast without rows and exit']


def has_rows(loop):
    return loop in ('single', 'fast', 'class with rows')


def for_loop(s, loop):
    return dict(s, stop=None) if loop.endswith('and exit') else s


def felt(n):
    return Felt((Word * 4)(*(n >> 64*i & (1 << 64)-1 for i in range(4))))


def felts(*numbers):
    return (Felt * len(numbers))(*map(felt, numbers))


def ask(requests):
    program = Path(os.environ.get('ORACLE', ROOT / 'build/oracle'))
    if not program.is_file():
        raise SystemExit(f'{program} not found. `make build/oracle` compiles it.')
    run = subprocess.run([program], input='\n'.join(requests) + '\n', capture_output=True, text=True, check=True)
    answers = run.stdout.splitlines()
    if len(answers) != len(requests):
        raise SystemExit(f'the oracle gave {len(answers)} answers to {len(requests)} requests')
    return answers


def reached(name, seen, want):
    """Print how often each kind of input ran. A kind that never ran was not checked."""
    print('  ' + ', '.join(f'{k} {seen[k]}' for k in sorted(set(seen) | set(want))), flush=True)
    none = [k for k in want if not seen[k]]
    if none:
        raise SystemExit(f'{name}: no input of the kind: {", ".join(none)}. Nothing is said about it.')


def compare(name, cases, equal=lambda ours, theirs: ours == theirs):
    """cases: (request, the answer of C in the form of the oracle)"""
    began = time.monotonic()
    answers = ask([request for request, _ in cases])
    taken = time.monotonic() - began
    for (request, ours), theirs in zip(cases, answers):
        if not equal(ours, theirs):
            raise SystemExit(f'{name}: the definition and the C library differ\n  request     {request}\n'
                             f'  definition  {theirs}\n  C           {ours}')
    refused = sum(not a.startswith('ok') or 'error=' in a and 'error=none' not in a for a in answers)
    print(f'{name}: {len(cases)} cases equal, {refused} of them refused. The oracle took {taken:.2f} s', flush=True)
    return answers


def runs(rng):
    """Long runs of equal bits. They carry through many digits of any width."""
    x, bit, at = 0, rng.randrange(2), 0
    while at < 251:
        n = min(rng.randrange(1, rng.choice([4, 14, 60])), 251 - at)
        x |= (((1 << n) - 1) * bit) << at
        bit, at = 1 - bit, at + n
    return x


def numbers(rng):
    """Numbers near the edges of words and of the prime, runs of bits, and random ones."""
    edge = rng.choice([0, 1, 2, P-1, P-2, (P-1)//2, 1 << 251, 1 << 192, 1 << 128, 1 << 64, 1 << 63, 1 << 32, P >> 1])
    return rng.choice([edge, (edge + rng.randrange(-3, 4)) % P, rng.randrange(P), rng.getrandbits(64), runs(rng)])


def pairs(rng, count):
    """Pairs of numbers, the first ones chosen: zeros, p - 1, opposites and inverses."""
    x, y = rng.randrange(1, P), runs(rng) or 1
    out = [(0, 0), (0, x), (y, 0), (P-1, P-1), (P-1, y), (x, P-1), (x, P-x), (y, P-y), (x, pow(x, -1, P)), (y, pow(y, -1, P))]
    return out + [(numbers(rng), numbers(rng)) for _ in range(count - len(out))]


def operands(op, a, b):
    """The kinds of a field operation."""
    out = []
    exact = {'add': a + b, 'sub': a - b, 'mul': a * b}.get(op)
    if op == 'div':
        out.append('division by zero' if not b else 'division')
    elif not 0 <= exact < P:
        out.append(f'{op} past p')
    if op in ('add', 'mul') and exact % P < 4 and exact:
        out.append('result next to 0')
    if a == P - 1 or b == P - 1:
        out.append('p - 1')
    if op == 'add' and (a % 2**192) + (b % 2**192) >= 2**192 and (a % 2**64) + (b % 2**64) >= 2**64:
        out.append('carry through the words')
    if not a or not b:
        out.append('zero')
    return out


def field(rng, count):
    cases, seen = [], Counter()
    ops = {n: getattr(lib, 'felt_' + n) for n in ['add', 'sub', 'mul', 'div']}
    for a, b in pairs(rng, count):
        for name, f in ops.items():
            r = Felt()
            seen.update(operands(name, a, b))
            fine = f(c.byref(r), c.byref(felt(a)), c.byref(felt(b)))
            cases.append((f'{name} {a} {b}', 'refused zero' if name == 'div' and not fine else f'ok {int(r):#x}'))
    compare('field', cases)
    reached('field', seen, ['add past p', 'sub past p', 'mul past p', 'division', 'division by zero', 'zero', 'p - 1',
                            'result next to 0', 'carry through the words'])


def words(rng, count):
    """The unreduced product of src/residue.h. Another way to reduce may give another
    word: the formulas need the same residue, and a bound that is no larger."""
    source = '#include "residue.h"\nvoid product(Felt *r, const Felt *a, const Felt *b);\n' \
             'void product(Felt *r, const Felt *a, const Felt *b) { fe_mul(r,a,b); }\n'
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / 'words.so'
        subprocess.run([*shlex.split(os.environ.get('CC', 'cc')), '-O2', '-DCVM_USE_INT128', '-Iinclude', '-Isrc',
                        '-shared', '-fPIC', '-x', 'c', '-', '-o', out], input=source, text=True, cwd=ROOT, check=True)
        product = c.CDLL(str(out)).product
        cases = []
        while len(cases) < count:
            a, b = (rng.choice([numbers(rng), rng.randrange(32) * P + rng.randrange(3), rng.getrandbits(256)])
                    for _ in range(2))
            # The bounds of the formulas: a product below 31 P * 31.9 P fits in one word.
            if a >= R or b >= R or a * b > (R - P) * R:
                continue
            r = Felt()
            product(c.byref(r), c.byref(felt(a)), c.byref(felt(b)))
            cases.append((f'reduce {a} {b}', f'ok {int(r):#x}'))

        def equal(ours, theirs):
            x, y = (int(z.split()[1], 16) for z in (ours, theirs))
            return x <= y and (y - x) % P == 0
        compare('unreduced product', cases, equal)
        seen = Counter('above p' if int(ours.split()[1], 16) >= P else 'below p' for _, ours in cases)
        reached('unreduced product', seen, ['above p', 'below p'])


def add(p, q):
    """Affine addition in Python, to make inputs. None is the point at infinity."""
    if p is None or q is None:
        return p or q
    if p[0] == q[0]:
        if (p[1] + q[1]) % P == 0:
            return None
        slope = (3*p[0]*p[0] + 1) * pow(2*p[1], -1, P)
    else:
        slope = (q[1] - p[1]) * pow(q[0] - p[0], -1, P)
    x = (slope*slope - p[0] - q[0]) % P
    return x, (slope*(p[0] - x) - p[1]) % P


def times(n, p):
    n, r = n % ORDER, None
    while n:
        if n & 1:
            r = add(r, p)
        p, n = add(p, p), n >> 1
    return r


def look_alikes(q):
    """The point with the x of q, and one with its y if there is any. The x of such points are
    the roots of x^3 + x = y^2 - beta, so the two others have the sum -x and the product
    1 + x^2. Who remembers bases by one coordinate takes one of these for q."""
    root, square = Felt(), (-3*q[0]*q[0] - 4) % P
    lib.felt_sqrt(c.byref(root), felts(square))
    root = int(root)
    other = [((root - q[0]) * pow(2, -1, P) % P, q[1])] if root*root % P == square else []
    return [(q[0], P - q[1]), *other]


def curve(rng, count):
    cases, seen = [], Counter()
    for a, b in pairs(rng, count):
        seen.update(['zero'] * (not a or not b) + ['near p'] * (max(a, b) > P - 4) + ['above 2^248'] * (max(a, b) >> 248 > 0))
        r = Felt()
        lib.cvm_pedersen(c.byref(r), felts(a, b))
        cases.append((f'pedersen {a} {b}', f'ok {int(r):#x}'))
    compare('Pedersen', cases)
    reached('Pedersen', seen, ['zero', 'near p', 'above 2^248'])

    # The library walks in windows for G, and keeps tables for a base that comes back.
    known = []
    while len(known) < 3:
        q = times(rng.randrange(1, ORDER), G)
        known += [q] * (len(look_alikes(q)) == 2)
    # At bit zero P and Q have equal x even though that bit is clear.
    # These distinct non-generator bases visit both fresh walks before
    # cache admission. Omitting the check would make each sum finite.
    inputs = [(q, q, m) for q, m in ((times(11, G), 2), (times(13, G), 1 << 30))]
    for _ in range(count):
        q, m = rng.choice([G, G, *known, times(rng.randrange(1, ORDER), G)]), rng.choice([numbers(rng), runs(rng), rng.getrandbits(rng.randrange(1, 60))])
        inputs.append((times(rng.randrange(1, ORDER), G), q, m))
        inputs += [(times(rng.randrange(1, ORDER), G), other, m) for other in look_alikes(q)]
        # The theorem Spec.Curve.ecOp_iff names every P that is refused. Hit it, and miss it by one.
        i = rng.randrange(max(m.bit_length(), 1))
        low = m % (1 << i)
        for k in ((1 << i) - low, -(1 << i) - low, (1 << i) - low + 1, 1 << m.bit_length()):
            if k % ORDER:
                inputs.append((times(k, q), q, m))
    x, y = G
    inputs += [((x, (y+1) % P), G, 1), (G, ((x+1) % P, y), 1), (G, (x, y+1), 0), (G, G, 0), ((0, 0), G, 5)]
    table = vm.bind('curve_table_new', c.c_void_p)()
    bases = vm.bind('bases_new', c.c_void_p, Word)(4)
    fast = vm.bind('ec_op_fast', c.c_int, c.c_void_p, c.c_void_p, c.c_void_p, c.c_void_p)
    cases = []
    for p, q, m in inputs:
        for f in (lambda r, i: lib.cvm_ec_op(r, i), lambda r, i: fast(r, i, table, bases)):
            r = (Felt * 2)()
            fine = f(r, felts(*p, *q, m))
            # C does not say which refusal it is. Ask for the curve equation.
            on = all((v*v - u*u*u - u - 3141592653589793238462643383279502884197169399375105820974944592307816406665) % P == 0
                     for u, v in (p, q))
            cases.append((f'ec_op {p[0]} {p[1]} {q[0]} {q[1]} {m}',
                          f'ok {int(r[0]):#x} {int(r[1]):#x}' if fine else f'refused {"sameX" if on else "curve"}'))
    vm.bind('curve_table_free', None, c.c_void_p)(table)
    vm.bind('bases_free', None, c.c_void_p)(bases)
    answers = compare('EC_OP', cases)
    seen = Counter(a.split()[1] if a.startswith('refused') else 'accepted' for a in answers)
    reached('EC_OP', seen, ['accepted', 'curve', 'sameX'])


def blake(rng, count):
    cases = []
    word = c.c_uint
    for _ in range(count):
        h = [rng.getrandbits(32) for _ in range(8)]
        m = [rng.choice([0, 0xffffffff, rng.getrandbits(32)]) for _ in range(16)]
        t, last = rng.choice([0, 64, 0xffffffff, rng.getrandbits(32)]), rng.randrange(2)
        out = (word * 8)()
        lib.cvm_blake_compress(out, (word * 8)(*h), (word * 16)(*m), word(t), last)
        cases.append((f'compress {" ".join(map(str, h + m))} {t} {last}', 'ok ' + ' '.join(map(hex, out))))
    compare('Blake2s compression', cases)
    reached('Blake2s compression', Counter('last' if r.endswith(' 1') else 'not last' for r, _ in cases), ['last', 'not last'])
    cases = []
    for n in range(count):
        data = [numbers(rng) for _ in range(n % 40)]
        r = Felt()
        lib.cvm_blake_felts(c.byref(r), felts(*data) if data else None, c.c_size_t(len(data)))
        cases.append((f'blake_felts {" ".join(map(str, data))}'.rstrip(), f'ok {int(r):#x}'))
    compare('Blake2s of field elements', cases)
    # Not the C library but a third implementation, for the lengths that Cairo does not use.
    data = [rng.randbytes(n) for n in range(200)]
    compare('Blake2s of bytes, with hashlib', [(f'blake2s {d.hex() or "-"}', f'ok {hashlib.blake2s(d).hexdigest()}')
                                               for d in data])


AP, FP = 0, 1
OP0, IMM, FROM_FP, FROM_AP = 0, 1, 2, 4


def encode(dst, op0, op1, dst_reg, op0_reg, source, res=0, jump=0, bump=0, opcode=0, extension=0):
    flags = dst_reg | op0_reg << 1 | source << 2 | res << 5 | jump << 7 | bump << 10 | opcode << 12 | extension << 15
    return (dst + 0x8000) | (op0 + 0x8000) << 16 | (op1 + 0x8000) << 32 | flags << 48


def instruction(rng):
    """One of the forms of version 4, with offsets near the registers. Sometimes with a wrong bit."""
    off = lambda: rng.randrange(-6, 4)
    reg = lambda: rng.randrange(2)
    bump = rng.choice([0, 2])
    source = rng.choice([IMM, FROM_FP, FROM_AP])
    op1 = 1 if source == IMM else off()
    dst = (0, AP) if rng.random() < .6 else (off(), reg())
    form = rng.randrange(13)
    if form < 3:
        word = encode(dst[0], -1, op1, dst[1], FP, source, 0, 0, bump, 4)
    elif form < 6:
        word = encode(dst[0], off(), op1, dst[1], reg(), source, rng.choice([1, 2]), 0, bump, 4)
    elif form == 6:
        word, source = encode(dst[0], off(), off(), dst[1], reg(), OP0, 0, 0, bump, 4), OP0
    elif form == 7:
        word = encode(-1, -1, op1, FP, FP, source, 0, *rng.choice([(0, 1), (2, bump), (1, bump)]))
    elif form == 8:
        word, source = encode(off(), -1, 1, reg(), FP, IMM, 0, 4, bump), IMM
    elif form == 9:
        word = encode(0, 1, op1, AP, AP, source, 0, 2 if source == IMM else 1, 0, 1)
    elif form == 10:
        word, source = encode(-2, -1, -1, FP, FP, FROM_FP, 0, 1, 0, 2), FROM_FP
    elif form == 11:
        word, source = encode(-1, off(), off(), FP, reg(), OP0, 0, 1, bump), OP0
    else:
        source = rng.choice([FROM_FP, FROM_AP])
        word = encode(-3, -5, -4 if source == FROM_FP else off(), FP, FP, source, 0, 0, bump, 0, rng.choice([1, 2]))
    if rng.random() < .04:
        word ^= 1 << rng.randrange(66)
    imm = [rng.choice([0, 1, 2, 3, 4, P-1, P-2, P-3, numbers(rng)])] if source == IMM else []
    return [word] + imm


def trim(cells):
    """Empty cells at the end of a segment are not part of an answer."""
    while cells and cells[-1] is None:
        cells.pop()
    return cells


def scenario(rng):
    code = []
    for _ in range(rng.randrange(1, 10)):
        code += instruction(rng)
    small = lambda: rng.randrange(8)
    def value():
        kind = rng.randrange(12)
        if kind < 5:
            return small()
        if kind < 6:
            return numbers(rng)
        if kind < 7:
            return 0, rng.randrange(len(code) + 1)
        if kind < 8:
            return 1, rng.choice([small(), small(), 2**64 - 1 - small()])
        return rng.choice([2, 2, 3, 4]), rng.choice([small(), 0, 1])
    fp = rng.randrange(5, 9)
    ap = fp + rng.randrange(3)
    # [fp-5], [fp-4], [fp-3] and [ap] serve the Blake2s instruction half of the time.
    stack = [None if rng.random() < .08 else value() for _ in range(ap)]
    if rng.random() < .5:
        stack[fp-5], stack[fp-4], stack[fp-3] = (2, 0), (3, 0), rng.choice([64, small(), 1 << 32])
        stack.append((4, small()))
    word = lambda: rng.choice([rng.getrandbits(32), rng.getrandbits(32), 0, 0xffffffff])
    few = lambda n: [None if rng.random() < .01 else word() for _ in range(n)]
    data = [few(8), few(16), few(rng.randrange(6))]
    trim(stack)
    for d in data:
        trim(d)
    if rng.random() < .25:
        # Arguments of a syscall: stack cells in a row to the end of a segment, through one pointer.
        stack[0] = (4, 0)
        row = []
        for i in range(rng.randrange(2, 8)):
            if rng.random() < .9:
                row.append(encode(rng.randrange(1, fp) - fp, -fp, len(data[2]) + i, FP, FP, OP0, 0, 0, rng.choice([0, 2]), 4))
            else:
                row += instruction(rng)
        code = row + code
    caps = [len(code), len(stack) + rng.choice([2, 40]), 20, 30, 24]
    ranged = rng.random() < .3
    stop = (0, rng.randrange(len(code) + 2)) if rng.random() < .4 else None
    return dict(code=code, segments=[stack, *data], caps=caps, ranged=ranged, stop=stop, ap=ap, fp=fp,
                strict=rng.random() < .8, blake=rng.random() < .9, steps=rng.choice([1, 5, 30, 30]))


def grow(rng, s, tries):
    """Random programs stop early. Replace the instruction that stopped this one, some times over.
    C only steers what is asked here. What is right is decided afterwards, by the definition."""
    chunks = []
    k = 0
    while k < len(s['code']):
        n = min(2 if s['code'][k] >> 50 & 7 == IMM else 1, len(s['code']) - k)
        chunks.append(s['code'][k:k+n])
        k += n
    for _ in range(tries):
        s['code'] = [w for chunk in chunks for w in chunk]
        s['caps'][0] = len(s['code'])
        ours = run_c(s, 'single')
        if 'error=none' in ours:
            break
        seg, off = map(int, ours.split('pc=')[1].split()[0].split(':'))
        starts = [sum(map(len, chunks[:i])) for i in range(len(chunks))]
        if seg == 0 and off == len(s['code']) and len(chunks) < 60:
            chunks.append(instruction(rng))
        elif seg == 0 and off in starts:
            chunks[starts.index(off)] = instruction(rng)
        else:
            break
    s['code'] = [w for chunk in chunks for w in chunk]
    s['caps'][0] = len(s['code'])


def cell(v):
    return '_' if v is None else f'{v[0]}:{v[1]}' if isinstance(v, tuple) else hex(v)


def request(s, trace):
    parts = [f'run steps={s["steps"]} pc=0:0 ap={s["ap"]} fp={s["fp"]} trace={int(trace)} strict={int(s["strict"])} blake={int(s["blake"])}']
    if s['stop']:
        parts.append(f'stop={cell(s["stop"])}')
    for i, cells in enumerate([s['code'], *s['segments']]):
        parts.append(('range=' if i == 4 and s['ranged'] else 'seg=') + f'{s["caps"][i]}/' + ','.join(map(cell, cells)))
    return ' '.join(parts)


def run_c(s, loop):
    program = vm.program(felts(*s['code']), len(s['code']))
    machine = vm.new(program, (Word * 5)(*s['caps']), 5, 3 if s['blake'] else 0)
    try:
        if s['ranged']:
            assert not bind(machine, 4, RANGE128)
        for i, cells in enumerate(s['segments'], 1):
            for k, v in enumerate(cells):
                if v is not None:
                    x = Value(2, Payload(p=Addr(*v))) if isinstance(v, tuple) else Value(1, Payload(f=felt(v)))
                    assert not vm.write(machine, Addr(i, k), x)
        vm.require_v4(machine, s['strict'])
        vm.start(machine, Regs(Addr(0, 0), s['ap'], s['fp']))
        # Room to see a run past the limit.
        rows, done = (Regs * (s['steps']+512))(), Word()
        stop = c.byref(Addr(*s['stop'])) if s['stop'] else None
        if loop.startswith('class'):
            table = casm.hints(program, None, 0)
            host = c.byref(casm.Host(5, None, None))
            rc = (casm.run(machine, table, host, s['steps'], stop, None, c.byref(done), 1) if loop == 'class'
                  else observe(machine, table, host, s['steps'], stop, rows, c.byref(done)))
            casm.release(table)
        else:
            rc = vm.execute(machine, s['steps'], stop, rows if has_rows(loop) else None, c.byref(done), loop != 'single')
        r = vm.regs(machine)
        def show(i, k):
            v = vm.read(machine, Addr(i, k))
            return cell(None if not v.kind else int(v.v.f) if v.kind == 1 else (v.v.p.seg, v.v.p.off))
        memory = [','.join(show(i, k) for k in range(vm.size(machine, i))) for i in range(5)]
        trace = ' trace=' + ';'.join(f'{x.pc.off},{x.ap},{x.fp}' for x in rows[:done.value]) if has_rows(loop) else ''
        return (f'ok done={done.value} error={ERRORS[rc]} pc={r.pc.seg}:{r.pc.off} ap={r.ap} fp={r.fp}{trace}'
                + ''.join(' seg=' + m for m in memory))
    finally:
        vm.free(machine)
        vm.release(program)


def hash_steps(rng):
    """One Blake2s instruction, perhaps with one thing wrong, or with its output in place."""
    kind = rng.choice(['hash', 'word above 32 bits', 'empty word', 'pointer as word', 'output in place', 'other output',
                       'output half in place', 'output past the segment'])
    data = [rng.choice([rng.getrandbits(32), 0, 2**32 - 1]) for _ in range(25)]
    last = rng.randrange(2)
    if kind in ('word above 32 bits', 'empty word', 'pointer as word'):
        bad = {'word above 32 bits': rng.choice([2**32, 2**64, P - 1, rng.randrange(2**32, P)]),
               'empty word': None, 'pointer as word': (1, 0)}[kind]
        data[rng.choice([24, rng.randrange(24)])] = bad
    out = []
    if 'output' in kind and 'past' not in kind:
        words = (c.c_uint * 8)()
        lib.cvm_blake_compress(words, (c.c_uint * 8)(*data[:8]), (c.c_uint * 16)(*data[8:24]), c.c_uint(data[24]), last)
        out = list(words)[:3 if 'half' in kind else 8]
        if kind == 'other output':
            out[rng.randrange(8)] ^= 1 << rng.randrange(32)
    count = data.pop()
    code = [encode(-3, -5, -4, FP, FP, FROM_FP, 0, 0, 2, 0, 1 + last)]
    return dict(code=code, segments=[[(2, 0), (3, 0), count, 0, 0, (4, 0)], trim(data[:8]), trim(data[8:]), out],
                caps=[1, 40, 20, 30, 4 if 'past' in kind else 24], ranged=False, stop=None, ap=5, fp=5,
                strict=True, blake=True, steps=1, kind=kind)


def situation(s, answer):
    """The kinds of a run, from its text and its result."""
    fields = dict(x.split('=', 1) for x in answer.split() if '=' in x)
    done, error, stop = int(fields['done']), fields['error'], s['stop']
    out = [s['kind']] if 'kind' in s else []
    if error == 'none' and stop and fields['pc'] == f'{stop[0]}:{stop[1]}' and done:
        out.append('exit inside a program')
    if error == 'none' and done == s['steps'] and done > 1:
        out.append('step limit inside a program')
    if error != 'none' and done > 1:
        out.append('error after good steps')
    if done >= 20:
        out.append('20 steps or more')
    return [*out, error]


def steps(rng, count):
    cases, scenes = [], []
    for i in range(count):
        s = hash_steps(rng) if i % 10 == 0 else scenario(rng)
        if 'kind' not in s:
            grow(rng, s, rng.choice([0, 0, 10, 60]))
        for loop in LOOPS:
            scene = for_loop(s, loop)
            scenes.append(scene)
            cases.append((request(scene, has_rows(loop)), run_c(scene, loop)))
    answers = compare('steps', cases)
    print(f'  {sum(int(a.split("done=")[1].split()[0]) for a in answers)} completed steps')
    seen = Counter(kind for s, a in zip(scenes, answers) for kind in situation(s, a))
    reached('steps', seen, ['none', 'instruction', 'operand', 'address', 'missing', 'conflict', 'assertion', 'extension',
                            'limit', 'hash', 'word above 32 bits', 'empty word', 'pointer as word', 'output in place',
                            'other output', 'output half in place', 'output past the segment', 'exit inside a program',
                            'step limit inside a program', 'error after good steps', '20 steps or more'])


# ---- Groups of steps ----------------------------------------------------

def assertion(dst, op0, op1, source, res=0, bump=2):
    """dst and op0 are pairs of an offset and a register."""
    return encode(dst[0], op0[0], op1, dst[1], op0[1], source, res, 0, bump, 4)


UNUSED = (-1, FP)
CELL = (0, AP)
# Cells below fp: [fp-9] and [fp-8] point to data, [fp-7] to the segment that is filled.
SMALL, LARGE, LOADS, STORES = -3, -4, -9, -7


def stretch(rng, kind, at):
    """A row of instructions that C may take at once. `at` is the free end of the segment for stores."""
    n = rng.randrange(2, 9)
    small = lambda: rng.choice([1, 2, 3, 7, P-1, P-2, numbers(rng)])
    slot = lambda: rng.choice([SMALL, LARGE, -5, -6])
    def append():
        form = rng.randrange(8)
        if form == 0:
            return [assertion(CELL, UNUSED, 1, IMM), small()]
        if form == 1:
            return [assertion(CELL, UNUSED, rng.choice([slot(), slot(), STORES]), FROM_FP)]
        if form == 2:
            return [assertion(CELL, UNUSED, -rng.randrange(1, 4), FROM_AP)]
        if form == 3:
            return [assertion(CELL, (slot(), FP), 1, IMM, 1), small()]
        if form == 4:
            return [assertion(CELL, (slot(), FP), -1, FROM_AP, rng.choice([1, 2]))]
        if form == 5:
            return [assertion(CELL, (-1, AP), slot(), FROM_FP, rng.choice([1, 2]))]
        # [dst] = [ap] + x: the difference is appended.
        return [assertion((slot(), FP), CELL, slot(), FROM_FP, 1)] if form == 6 else \
               [assertion((-1, AP), CELL, 1, IMM, 1), small()]
    if kind == 'appends':
        return [append() for _ in range(n)]
    if kind == 'copies':
        one = rng.choice([[assertion(CELL, UNUSED, 1, IMM), small()], [assertion(CELL, UNUSED, slot(), FROM_FP)],
                          [assertion(CELL, UNUSED, -1, FROM_AP)]])
        return [one] * (n + 3)
    if kind == 'sums':
        one = rng.choice([[assertion(CELL, (-1, AP), 1, IMM, 1), rng.choice([1, 2**63, small()])],
                          [assertion(CELL, (-1, AP), slot(), FROM_FP, 1)]])
        return [one] * (n + 1)
    if kind == 'chains':
        # Repeated arithmetic that is no sum of words. One source or both move with ap.
        op = rng.choice([1, 2])
        one = rng.choice([[assertion(CELL, (-1, AP), slot(), FROM_FP, 2)], [assertion(CELL, (-1, AP), 1, IMM, 2), small()],
                          [assertion(CELL, (slot(), FP), -1, FROM_AP, op)], [assertion(CELL, (-1, AP), -2, FROM_AP, op)],
                          [assertion(CELL, (-2, AP), -1, FROM_AP, op)]])
        return [[assertion(CELL, UNUSED, 1, IMM), rng.randrange(2, P-1)] for _ in range(2)] + [one] * (n + 1)
    if kind == 'stores':
        return [[assertion((slot(), FP), (STORES, FP), at + i, OP0, 0, rng.choice([0, 0, 2]))] for i in range(n)]
    if kind == 'loads':
        first, bump = rng.randrange(3), rng.choice([2, 2, 2, 0])
        # Without ap++ all go to the same cell, and the second one is compared.
        return [[assertion(CELL, (LOADS, FP), first + i, OP0, 0, bump)] for i in range(n)]
    if kind == 'call':
        # A call of the instruction behind the jump around it, which returns.
        ret = encode(-2, -1, -1, FP, FP, FROM_FP, 0, 1, 0, 2)
        return [[encode(0, 1, 1, AP, AP, IMM, 0, 2, 0, 1), 4], [encode(-1, -1, 1, FP, FP, IMM, 0, 2, 0), 3], [ret]]
    if kind == 'jump':
        return [[encode(-1, -1, 1, FP, FP, IMM, 0, 0, 1), rng.randrange(4)],
                [encode(slot(), -1, 1, FP, FP, IMM, 0, 4, rng.choice([0, 2])), 2]]
    raise ValueError(kind)


STRETCHES = ['appends', 'copies', 'sums', 'chains', 'stores', 'loads', 'call', 'jump']


def grouped_scene(rng):
    code, spans, at, broken = [], [], 0, rng.random() < .35
    kinds = [rng.choice(STRETCHES) for _ in range(rng.randrange(1, 5))]
    for kind in kinds:
        chunk = stretch(rng, kind, at)
        at += len(chunk) if kind == 'stores' else 0
        if kind == kinds[-1] and broken:
            # Something that has to end the group, at the right step and with the right error.
            chunk.insert(rng.randrange(1, len(chunk)+1), rng.choice([
                [assertion(CELL, UNUSED, 2, FROM_AP)], [assertion((-1, AP), UNUSED, 1, IMM), P-5], [2**62],
                [assertion(CELL, (LOADS, FP), 12, OP0)], [assertion((SMALL, FP), (LOADS-1, FP), 40, OP0)]]))
        spans.append((kind, len(code), len(code) + sum(map(len, chunk))))
        code += [w for one in chunk for w in one]
    fp = 10
    stack = [(3, 0), (2, 0), numbers(rng), (4, 0), numbers(rng), rng.choice([(2, 1), numbers(rng)]),
             rng.getrandbits(62), rng.getrandbits(20), 0, 0]
    assert len(stack) == fp
    ranged = rng.random() < .3
    if ranged:
        for k in (4, 5, 6):
            stack[k] = rng.choice([rng.getrandbits(128), rng.getrandbits(128), rng.getrandbits(129)])
    data = [numbers(rng) for _ in range(12)]
    if rng.random() < .3:
        data[rng.randrange(1, 11)] = None
    full = rng.random() < .15
    return dict(code=code, segments=[stack, data, [5], []], spans=spans,
                caps=[len(code), fp + (rng.randrange(1, 12) if full else 200), 20, 30, rng.choice([3, 30, 30, 30])],
                ranged=ranged, stop=(0, rng.randrange(1, len(code)+1)) if rng.random() < .5 else (0, len(code)),
                ap=fp, fp=fp, strict=True, blake=True, steps=rng.choice([60, 60, rng.randrange(1, 25)]))


def without_groups(ours, theirs):
    """The definition also says which blocks it took. Some loops give no rows."""
    theirs = re.sub(r' groups=\S*', '', theirs)
    return ours == (theirs if ' trace=' in ours else re.sub(r' trace=\S*', '', theirs))


def sums_of_words(s, fields, memory):
    """Whether a stretch of sums has the three steps that cvm_progression asks for, in one
    word, and whether it goes on past one word."""
    rows = [list(map(int, r.split(','))) for r in fields['trace'].split(';') if r]
    stack = memory[1].split(',')
    fits = lambda k: ':' not in stack[k] and stack[k] != '_' and int(stack[k], 16) < 2**64
    out = set()
    for kind, low, high in s['spans']:
        aps = [ap for pc, ap, _ in rows if low <= pc < high]
        if kind == 'sums' and len(aps) >= 3 and fits(aps[0]-1) and fits(aps[0]):
            out.add('sums of words')
            if not fits(aps[-1]):
                out.add('sums past one word')
    return out


def groups(rng, count):
    """Stretches that the library takes at once, cut by limits, exits and errors.

    The definition runs its own shortcuts, those of formal/spec/Class.lean. By `grouped_eq`
    its answer is that of single steps. So this compares C with single steps, and does not
    see whether both take the same groups."""
    cases, scenes = [], []
    for _ in range(count):
        s = grouped_scene(rng)
        for loop in LOOPS:
            scene = for_loop(s, loop)
            scenes.append(scene)
            cases.append((request(scene, True) + ' groups=1', run_c(scene, loop)))
    answers = compare('groups', cases, without_groups)
    seen, interior = Counter(), 0
    for loop, s, a in zip(LOOPS * count, scenes, answers):
        if loop == 'fast without rows and exit':
            seen.update(sums_of_words(s, dict(x.split('=', 1) for x in a.split() if '=' in x),
                                      [x[4:] for x in a.split() if x.startswith('seg=')]))
        if loop != LOOPS[0]:
            continue
        fields = dict(x.split('=', 1) for x in a.split() if '=' in x and not x.startswith('seg='))
        pcs = [int(r.split(',')[0]) for r in fields['trace'].split(';') if r]
        sizes = [int(n) for n in fields['groups'].split(',') if n]
        assert sum(sizes) == len(pcs)
        interior += sum(sizes) - len(sizes)
        blocks = [pcs[sum(sizes[:i]):sum(sizes[:i+1])] for i in range(len(sizes))]
        # The definition has to take two steps of the stretch in one block, but for calls and jumps.
        for kind, low, high in s['spans']:
            parts = [pcs] if kind in ('call', 'jump') else blocks
            seen[kind] += any(sum(low <= pc < high for pc in part) > 1 for part in parts)
        if sizes and sizes[-1] > 1:
            at_stop = fields['pc'] == f'{s["stop"][0]}:{s["stop"][1]}'
            seen['a group before an error' if fields['error'] != 'none' else
                 'a group cut by the exit' if at_stop and s['stop'][1] < len(s['code']) else
                 'a group cut by the limit' if not at_stop else 'a group at the end'] += 1
        if fields['error'] != 'none':
            seen[fields['error']] += 1
    print(f'  {interior} interior steps of groups')
    reached('groups', seen, [*STRETCHES, 'sums of words', 'sums past one word',
                             'a group before an error', 'a group cut by the exit', 'a group cut by the limit',
                             'assertion', 'missing', 'limit', 'builtin', 'instruction'])


# ---- The end of a proof run ---------------------------------------------

END = [encode(-1, -1, 1, FP, FP, IMM, 0, 2), 0]
RET = encode(-2, -1, -1, FP, FP, FROM_FP, 0, 1, 0, 2)


def proof_scene(rng):
    """A Cairo 0 program without hints, from __start__ to __end__. Returns the program, the
    layout, the limit, and whether it leaves out a cell of the output or hashes."""
    output = rng.random() < .4
    main, special = [], None
    limit = rng.choice([8, 40, 300, 1024, 4096, 4096, 5000])
    kinds = [rng.choice(['appends', 'copies', 'gap', 'gap', 'far']) for _ in range(rng.randrange(0, 5))]
    first = rng.random()
    if first < .08:
        # A Blake2s step on cells of the stack. [fp-2] points to cell 2, where the caller has its frame.
        special, below = 'a Blake2s step', 2 + output
        point = lambda k, bump: [assertion(CELL, (-2, FP), 1, IMM, 1, bump), below + k]
        for _ in range(24):
            main += [assertion(CELL, UNUSED, 1, IMM), rng.getrandbits(32)]
        main += point(0, 2) + point(8, 2) + [assertion(CELL, UNUSED, 1, IMM), 64] + point(28, 0)
        main += [encode(26, 24, 25, FP, FP, FROM_FP, 0, 0, 2, 0, 1), encode(-1, -1, 1, FP, FP, IMM, 0, 0, 1), 8]
        kinds, limit = kinds[:1], 4096
    elif first < .4:
        # The offsets alone ask for more steps: 13 units for each step, at the edge and around it.
        # [fp-1] points into the program, and reading there leaves no gap.
        n = rng.choice([512, 1024, 2048] if output else [16, 32, 64, 128, 256, 512, 1024, 2048])
        back = min(13*n - 1 + rng.choice([0, 1, -rng.randrange(1, n), rng.randrange(1, 2*n)]), 2**15)
        main += [assertion(CELL, (-1, FP), 1, IMM, 1), back, assertion(CELL, (-1, AP), -back, OP0)]
        kinds = [k for k in kinds if k == 'appends'] + ['gap'] * (rng.random() < .2)
        limit = rng.choice([n, 2*n, 4096, 4096])
    for kind in kinds:
        if kind == 'gap':
            main += [encode(-1, -1, 1, FP, FP, IMM, 0, 0, 1), rng.choice([1, 2, 3, 30, 200])]
        elif kind == 'far':
            main += [assertion((rng.choice([0, 100, 2000]), AP), UNUSED, 1, IMM, 0, 0), numbers(rng)]
            main += [encode(-1, -1, 1, FP, FP, IMM, 0, 0, 1), 2001]
        else:
            main += [assertion(CELL, UNUSED, 1, IMM), numbers(rng)] * (1 if kind == 'appends' else rng.randrange(4, 30))
    start = [encode(0, 1, 1, AP, AP, IMM, 0, 2, 0, 1), 4]
    if output:
        # The number of cells, and one that is not written. The last one always is.
        n = rng.randrange(4)
        left = rng.randrange(n-1) if n > 1 and rng.random() < .5 else None
        special = special or (left is not None and 'a cell of the output left out') or None
        start = [encode(-1, -1, 1, FP, FP, IMM, 0, 0, 1), 1] + start
        for i in range(n):
            if i == left:
                continue
            main += [assertion(CELL, UNUSED, 1, IMM), numbers(rng), assertion((-1, AP), (-3, FP), i, OP0, 0, 0)]
        main += [assertion(CELL, (-3, FP), 1, IMM, 1), n]
    if rng.random() < .1:
        main += [assertion((-1, FP), UNUSED, 1, IMM, 0, 0), 5]          # it fails
    code = start + END + main + [RET]
    document = dict(prime=hex(P), hints={}, builtins=['output'] if output else [], data=[hex(w) for w in code],
                    identifiers={'__main__.__start__': dict(pc=0), '__main__.__end__': dict(pc=len(start))})
    return document, 'small' if output else 'plain', limit, special


def proof_request(document, layout, limit):
    code = [int(w, 16) for w in document['data']]
    others = [f'{max(16, limit+1)}/'] * (4 if layout == 'small' else 0)
    stack = [(1, 2), 0] + [(2, 0)] * (layout == 'small')
    segments = [f'{len(code)}/' + ','.join(map(hex, code)), f'{2*limit+16}/' + ','.join(map(cell, stack)), *others]
    return (f'proof steps={limit} pc=0:0 ap=2 fp=2 layout={layout} '
            f'stop=0:{document["identifiers"]["__main__.__end__"]["pc"]} ' + ' '.join('seg=' + s for s in segments))


def proof_c(document, layout, limit, fast):
    try:
        r = proofs.run(document, limit, layout, fast=fast, proof=True)
    except ValueError as e:
        names = {vm.error(k).decode(): name for k, name in enumerate(ERRORS)}
        return f'refused {names[str(e)]}'
    rows = ';'.join(','.join(map(str, row)) for row in struct.iter_unpack('<QQQ', r['trace']))
    cells = ';'.join(f'{at},{int.from_bytes(word, "little"):#x}' for at, word in struct.iter_unpack('<Q32s', r['memory']))
    return (f'ok used={r["steps"]-r["padding"]} steps={r["steps"]} holes={r["holes"]} '
            f'span={r["public"]["rc_min"]}:{r["public"]["rc_max"]} sizes={",".join(map(str, r["sizes"]))} '
            f'rows={rows} cells={cells}')


def proof(rng, count):
    """The end step, the padding, the unused cells and the final addresses."""
    cases, scenes = [], []
    for _ in range(count):
        s = proof_scene(rng)
        for fast in (True, False):
            scenes.append(s)
            cases.append((proof_request(*s[:3]), proof_c(*s[:3], fast)))
    answers = compare('proof', cases)
    seen = Counter()
    for (_, layout, _, special), a in zip(scenes, answers):
        if a.startswith('refused'):
            seen[a] += 1
            seen['a Blake2s step'] += special == 'a Blake2s step' and a == 'refused instruction'
            continue
        fields = dict(x.split('=', 1) for x in a.split() if '=' in x)
        used, steps, holes = (int(fields[k]) for k in ('used', 'steps', 'holes'))
        seen[layout] += 1
        seen['one gap'] += holes == 1
        seen['more gaps'] += holes > 1
        seen['a cell of the output left out'] += special == 'a cell of the output left out' and holes > 0
        # Why half of the steps did not do. `small` also has a smallest size.
        half = steps // 2
        low, high = map(int, fields['span'].split(':'))
        if used < half and (layout == 'plain' or half >= 512):
            wide = high - low > 13*half
            gaps = holes > 2*half - (4*(half//8) + 2*(half//512) if layout == 'small' else 0)
            assert wide or gaps
            seen['more steps because of ' + ('offsets and gaps' if wide and gaps else 'offsets' if wide else 'gaps')] += 1
        seen['offsets that just fit'] += high - low > 12*steps
        seen['one row for the end'] += steps == used + 1
    reached('proof', seen, ['plain', 'small', 'one gap', 'more gaps', 'more steps because of gaps',
                            'more steps because of offsets', 'offsets that just fit',
                            'a cell of the output left out', 'a Blake2s step',
                            'one row for the end', 'refused limit', 'refused assertion'])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('parts', nargs='*', help='field, words, curve, blake, steps, groups or proof. All if left out')
    parser.add_argument('--seed', type=lambda x: int(x, 0), default=7693)
    parser.add_argument('--runs', type=int, default=5000, help='random programs, each run in six ways by the loops of the library')
    args = parser.parse_args()
    counts = {field: 500, words: 2000, curve: 60, blake: 300, steps: args.runs,
              groups: max(1, args.runs//2), proof: max(1, args.runs//20)}
    names = {f.__name__: f for f in counts}
    for name in args.parts or names:
        if name not in names:
            parser.error(f'{name} is not a part. The parts are {", ".join(names)}')
        names[name](Random(args.seed), counts[names[name]])


if __name__ == '__main__':
    main()
