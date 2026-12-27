"""Replay the calls of Loop.qnt on the C loop and compare everything after every exit.

The C side sees only what a caller gives: a program, a step limit, a stop address
and a host that answers hints. Each path runs through every way to run a program.
"""
import ctypes as c
from collections import Counter
from itertools import product
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import casm
import paths
import vm

PEDERSEN = 5                                    # CvmBuiltin
CODES = {'': 0, 'missing': 4, 'conflict': 5, 'assert': 6, 'refused': 12}
SYSCALL, LESS = 8, 1                            # CvmHintKind
STACK, HASH = 1, 2
bind_builtin = vm.bind('bind', c.c_int, vm.Ptr, c.c_long, c.c_int)
hash_pair = vm.bind('pedersen', c.c_int, c.POINTER(vm.Felt), c.POINTER(vm.Felt))
Answer = c.CFUNCTYPE(c.c_int, vm.Ptr, vm.Ptr, vm.Addr)

# Three spellings of [ap] = [ap-1]; ap++ that take different ways through C.
COPIES = ([0x48127fff7fff8000], [0x482480017fff8000, 0], [0x484480017fff8000, 1])
# name: written rows, fast loop, hints that C answers itself, no table of hints
WAYS = {'steps': (True, False, False, False), 'fast': (False, True, False, False),
        'rows': (True, True, False, False), 'own hints': (False, True, True, False),
        'no hints': (False, True, False, True)}


def number(x):
    return vm.Value(1, vm.Payload(f=vm.Felt.parse(str(x))))


def digests():
    """The model says 10+2a+b for the hash of a and b."""
    table = {}
    for a in (0, 1):
        for b in (0, 1):
            out = vm.Felt()
            if not hash_pair(c.byref(out), (vm.Felt*2)(vm.Felt.parse(str(a)), vm.Felt.parse(str(b)))):
                raise SystemExit('no hash')
            table[int(out)] = 10 + 2*a + b
    if len(table) != 4:
        raise SystemExit('equal hashes')
    return table


def compile_program(prog, copy):
    words, at = [], []
    for i, ins in enumerate(prog):
        at.append(len(words))
        op, arg = ins['op'], ins['arg']
        words += {'const': [0x480680017fff8000, arg], 'dup': COPIES[(copy+i) % len(COPIES)],
                  'expect': [0x400680017fff7fff, arg], 'jnz': [0x20680017fff7fff, 0],
                  'put': [0x400280007ffe7fff + (arg << 32)], 'hash': [0x480280027ffe8000],
                  'bump': [0x40780017fff7fff, 1]}[op]
    at.append(len(words))
    for i, ins in enumerate(prog):
        if ins['op'] == 'jnz':
            words[at[i]+1] = (at[ins['arg']]-at[i]) % vm.P
    return words, at


class Machine:
    """One program on the C VM, seen in the terms of the model."""
    def __init__(self, first, digest, way, copy):
        self.rows, self.fast, own, bare = WAYS[way]
        self.digest, self.prog = digest, first['prog']
        words, self.at = compile_program(self.prog, copy)
        self.back = {pc: i for i, pc in enumerate(self.at)}
        self.program = vm.program((vm.Felt*len(words))(*(vm.Felt.parse(str(w)) for w in words)), len(words))
        self.v = vm.new(self.program, (vm.Word*3)(len(words), 32, 3), 3, 0)
        if not self.v or bind_builtin(self.v, HASH, PEDERSEN):
            raise MemoryError('VM')
        self.own = own
        self.table = None if bare else self.hints()
        self.done, self.asks = vm.Word(), []
        self.call = Answer(self.answer)
        self.host = casm.Host(3, c.cast(self.call, vm.Ptr), None)
        cells = first['mine']['cells']
        self.write(STACK, 0, vm.Value(2, vm.Payload(p=vm.Addr(HASH, 0))))
        self.write(STACK, 1, number(cells[0]))
        for i in (0, 1):
            if cells[20+i] >= 0:
                self.write(HASH, i, number(cells[20+i]))
        vm.start(self.v, vm.Regs(vm.Addr(0, 0), 2, 2))

    def close(self):
        if self.table:
            casm.release(self.table)
        vm.free(self.v)
        vm.release(self.program)

    def write(self, seg, off, value):
        if vm.write(self.v, vm.Addr(seg, off), value):
            raise ValueError('initial cell')

    def hints(self):
        table = []
        for i, ins in enumerate(self.prog):
            if ins['hint'] < 0:
                continue
            h = casm.Hint(pc=self.at[i], kind=SYSCALL)
            h.args[0] = casm.Expr(kind=1, a=casm.Ref(1, -2))        # [fp-2], a pointer
            if self.own and ins['hint'] < 2:
                h.kind = LESS                                       # [ap] = 0 < hint
                h.args[0] = casm.Expr(imm=vm.Felt.parse('0'))
                h.args[1] = casm.Expr(imm=vm.Felt.parse(str(ins['hint'])))
                h.out[0] = casm.Ref(0, 0)
            table.append(h)
        out = casm.hints(self.program, (casm.Hint*len(table))(*table), len(table))
        if not out:
            raise MemoryError('hints')
        return out

    def answer(self, _, v, __):
        r = vm.regs(v)
        pc = self.back[r.pc.off]
        self.asks.append((pc, r.ap-1, self.done.value))
        value = self.prog[pc]['hint']
        return CODES['refused'] if value == 2 else vm.write(v, vm.Addr(STACK, r.ap), number(value))

    def read(self, seg, off):
        x = vm.read(self.v, vm.Addr(seg, off))
        if x.kind == 1:
            return self.digest.get(int(x.v.f), int(x.v.f))
        return -1 if not x.kind else ('pointer', x.v.p.seg, x.v.p.off)

    def run(self, budget, stop):
        self.asks.clear()
        self.done.value = 0
        rows = (vm.Regs*budget)() if self.rows else None
        end = vm.Addr(0, self.at[stop])
        if self.table:
            code = casm.run(self.v, self.table, c.byref(self.host), budget, c.byref(end), rows,
                            c.byref(self.done), self.fast)
        else:
            code = vm.execute(self.v, budget, c.byref(end), rows, c.byref(self.done), self.fast)
        r = vm.regs(self.v)
        seen = {'err': code, 'pc': self.back.get(r.pc.off), 'ap': r.ap-1, 'done': self.done.value,
                'cells': {a: self.read(STACK, a+1) if a < 20 else self.read(HASH, a-20)
                          for a in [*range(14), 20, 21, 22]},
                'fixed': (r.pc.seg, r.fp, self.read(STACK, 0)),
                'extent': (vm.size(self.v, STACK), vm.size(self.v, HASH))}
        if self.rows:
            seen['rows'] = [(self.back.get(x.pc.off), x.ap-1) for x in rows[:min(self.done.value, budget)]]
        if not self.own:
            seen['asks'] = list(self.asks)
        return seen


def expected(want):
    cells = want['cells']
    last = [max((a+2 for a in range(14) if cells[a] >= 0), default=1),
            max((a-19 for a in (20, 21, 22) if cells[a] >= 0), default=0)]
    return {**want, 'err': CODES[want['err']], 'fixed': (0, 2, ('pointer', HASH, 0)), 'extent': tuple(last)}


def differ(seen, want):
    want = expected(want)
    return sorted(k for k in seen if seen[k] != want[k])


def replay(name, states, digest, count, broken=False, tamper=None):
    """All exits of a path. In a broken one the engine of the model is wrong at
    the last exit: C must give the right answer and differ from the wrong one."""
    exits = [b for a, b in zip(states, states[1:]) if a['inside'] and not b['inside']]
    kinds = set()
    for way, copy in product(WAYS, range(len(COPIES))):
        if way == 'no hints' and any(i['hint'] >= 0 for i in states[0]['prog']):
            continue
        m = Machine(states[0], digest, way, copy)
        try:
            for i, st in enumerate(exits):
                want = st['want']
                seen = m.run(st['budget'] + (tamper == 'limit'), len(m.prog) if tamper == 'stop' else st['stop'])
                if tamper:
                    if differ(seen, want):
                        return True
                    continue
                if differ(seen, want):
                    raise SystemExit(f'{name}, {way}, copy {copy}, exit {i}: {differ(seen, want)} differ\n'
                                     f'program {states[0]["prog"]}\nC     {seen}\nmodel {expected(want)}')
                kinds |= set(differ(seen, st['mine']))
                count[way] += 1
                count[want['err'] or ('stop' if want['done'] < st['budget'] else 'limit')] += 1
        finally:
            m.close()
    if tamper:
        return False
    if broken != bool(kinds):
        raise SystemExit(f'{name}: the wrong engine of the model was not noticed' if broken else
                         f'{name}: {kinds} differ')
    return kinds


def main():
    digest, count = digests(), Counter()
    good, bad = paths.tests('Loop.qnt')
    good.update(paths.samples('Loop.qnt', 400, 24, 0x10))
    for name, states in good.items():
        replay(name, states, digest, count)
        for st in states:
            if st['open'] > 1:
                count['joined'] += 1
    for source in (bad, paths.search('Loop.qnt', 24, 0x11)):
        for name, states in source.items():
            kinds = replay(name, states, digest, count, broken=True)
            print(f'  {name}: C is right, the shortcut gives another {", ".join(sorted(kinds))}')
    # The replay itself: a C call with one step more, or without its stop address.
    for tamper in ('limit', 'stop'):
        hits = sum(replay(n, s, digest, count, tamper=tamper) for n, s in good.items())
        if hits < 100:
            raise SystemExit(f'the replay does not see a wrong {tamper}: {hits}')
    missing = [k for k in [*CODES, *WAYS, 'stop', 'limit', 'joined'] if k and count[k] < 20]
    if missing:
        raise SystemExit(f'too few of {missing}: {count}')
    print(f'Quint calls -> C loop: {len(good)} paths, {dict(count)}')


if __name__ == '__main__':
    main()
