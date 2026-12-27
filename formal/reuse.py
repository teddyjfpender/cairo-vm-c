"""Compile the requests of Reuse.qnt to small contracts, run them on the C library
and compare what the outside learns after every request.

The library may remember what it likes. Each path runs with a new worker for each
request, with one worker that has room for one result, and with one that has curve
tables and much room. The last two are used for all paths, one after another.
"""
import argparse
from collections import Counter
import ctypes as c
from pathlib import Path
import subprocess
import sys
from typing import NamedTuple

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from calls import felt
import paths
from vm import Felt, P, bind

# The generator of the Stark curve, from the Starknet documentation.
G = (0x1ef15c18599971b7beced415a40f0c7deacfd9b0d1819e03d723d8bc943cfca,
     0x5668060aa49730b7be4801df46ec62de53ecd11abe43a32873000c36e8dc1f)
RETURNED, PANICKED, ENDED = 0, 1, 2     # CvmStatus
WHY_VM, WRONG_BUILTIN = 1, 10           # CvmReason, CvmError
WAYS = 3


def add(p, q):
    (a, b), (u, v) = p, q
    slope = (3*a*a+1) * pow(2*b, -1, P) if p == q else (v-b) * pow(u-a, -1, P)
    x = (slope*slope - a - u) % P
    return x, (slope*(a-x) - b) % P


G2 = add(G, G)
G3, G4 = add(G2, G), add(G2, G2)
G5, G7 = add(G4, G), add(G4, G3)
# curve(a, b) is G2 + m*Q. With Q = G and m = 2 the walk meets G2 + G2: refused.
POINTS, SCALARS = [G5, G], [1, 2]


def values():
    """The number of the model for each value of the contracts."""
    pedersen = bind('pedersen', c.c_int, c.POINTER(Felt), c.POINTER(Felt))
    table = {0: 0, 1: 1, 30: 30, 31: 31}
    for a in (0, 1):
        for b in (0, 1):
            out = Felt()
            if not pedersen(c.byref(out), (Felt*2)(Felt.parse(str(a)), Felt.parse(str(b)))):
                raise SystemExit('no hash')
            table[int(out)] = 10 + 2*a + b
    table.update({G7[0]: 20, add(G7, G5)[0]: 21, G3[0]: 23})
    if len(table) != 11:
        raise SystemExit('two values are equal')
    return table


def scripts(requests):
    """One entry point for each dynamic call. Returns them by class, and the
    first entry point, and all calls of each request in order of their start."""
    classes, tops, trees = ([], []), [], []
    for ops in requests:
        stack, tree, number = [], [], 0
        for op in ops:
            if op['what'] in ('begin', 'enter'):
                entry = {'class': op['a'], 'selector': len(classes[op['a']])+1, 'ops': []}
                if op['what'] == 'begin':
                    tops.append((op['a'], entry['selector'], op['b']))
                else:
                    number += 1
                    stack[-1]['ops'].append((number, op, entry))
                classes[op['a']].append(entry)
                stack.append(entry)
                tree.append(entry)
                continue
            number += 1
            stack[-1]['ops'].append((number, op, None))
            if op['what'] == 'leave':
                stack.pop()['panic'] = op['a']
        trees.append(tree)
        # A path may end inside calls. They return, which the model has not seen.
        while stack:
            stack[-1]['ops'].append((0, {'what': 'leave', 'a': 0, 'b': 0}, None))
            stack.pop()['panic'] = 0
    return classes, tops, trees


class Assembler:
    """The code of a class. Each entry point keeps a pointer to the cell with x."""
    PEDERSEN, RANGE, CURVE, GAS, SYSTEM, ARGS = -9, -8, -7, -6, -5, -4      # [fp + these]

    def __init__(self, entries, fault):
        self.words, self.hints, self.pcs, self.fault = [], [], [], fault
        for entry in entries:
            self.pcs.append(len(self.words))
            self.entry(entry)

    def step(self, *words):                                         # an instruction with ap++
        self.words += words
        self.depth += 1

    def push(self, x):                                              # [ap] = x; ap++
        self.step(0x480680017fff8000, x % P)

    def load(self, base, i):                                        # [ap] = [[fp+base]+i]; ap++
        self.step(0x4802800000008000 | (0x8000+i) << 32 | (0x8000+base) << 16)

    def pointer(self, base, i):                                     # [ap] = [fp+base]+i; ap++
        self.step(0x4826800100008000 | (0x8000+base) << 16, i)

    def copy(self, i):                                              # [ap] = [fp+i]; ap++
        self.step(0x480a00007fff8000 | (0x8000+i) << 32)

    def put(self, base, i):                                         # [[fp+base]+i] = [ap-1]
        self.words.append(0x4002800000007fff | (0x8000+i) << 32 | (0x8000+base) << 16)

    def packet(self):                                               # the next cell of a request
        self.put(self.SYSTEM, self.system)
        self.system += 1

    def ask(self, x):
        self.push(x)
        self.packet()

    def gas(self):
        if self.left is None:
            self.copy(self.GAS)
        else:
            self.load(self.SYSTEM, self.left)

    def x_pointer(self, more):
        """The start or the end of the span with x alone."""
        base, i = self.home
        if base == 'span':                                          # both ends lie at [fp+i]
            self.copy(i+more)
        else:
            self.pointer(base, i+more)

    def syscall(self, failed, size):
        self.hints.append((len(self.words), self.start))
        self.left = self.system
        self.push(failed)                                           # memory is write-once: this
        self.put(self.SYSTEM, self.left+1)                          # checks the answer
        self.system += size

    def entry(self, entry):
        self.system, self.depth, self.left, self.home = 0, 0, None, (self.ARGS, 0)
        hashes = curves = constants = 0
        entry['at'] = {}
        for number, op, child in entry['ops']:
            what, a, b = op['what'], op['a'], op['b']
            if what == 'hash':
                for i, x in enumerate((b, a) if self.fault == 'swap' else (a, b)):
                    self.push(x)
                    self.put(self.PEDERSEN, 3*hashes+i)
                self.home = self.PEDERSEN, 3*hashes+2
                self.load(*self.home)
                hashes += 1
                if self.fault == 'extra':
                    self.push(a)
                    self.put(self.PEDERSEN, 3*hashes)
                    hashes += 1
            elif what == 'curve':
                for i, x in enumerate((*G2, *POINTS[a], SCALARS[b])):
                    self.push(x)
                    self.put(self.CURVE, 7*curves+i)
                self.home = self.CURVE, 7*curves+5
                entry['at'][len(self.words)] = number
                self.load(*self.home)
                curves += 1
            elif what == 'constant':
                self.home = self.RANGE, constants
                self.push(30+entry['class'])
                self.put(*self.home)
                constants += 1
            elif what == 'store':
                self.start = self.system
                self.ask(felt('StorageWrite'))
                self.gas()
                self.packet()
                self.ask(0)
                self.ask(0)
                if self.home[0] == 'span':
                    self.copy(self.home[1])
                    self.step(0x480080007fff8000)                   # [ap] = [[ap-1]]; ap++
                else:
                    self.load(*self.home)
                self.packet()
                self.syscall(0, 2)
            elif what == 'enter':
                self.start = self.system
                self.ask(felt('LibraryCall'))
                self.gas()
                self.packet()
                self.ask(100+child['class'])
                self.ask(child['selector'])
                for more in (0, 1):
                    self.x_pointer(more)
                    self.packet()
                self.syscall(child.get('panic', 0), 4)              # none if it never returns
                self.home = 'span', self.depth
                self.load(self.SYSTEM, self.left+2)
                self.step(0x482480017fff8000, 1)                    # [ap] = [ap-1]+1; ap++
            else:
                self.pointer(self.PEDERSEN, 3*hashes)
                self.pointer(self.RANGE, constants)
                self.pointer(self.CURVE, 7*curves)
                self.gas()
                self.pointer(self.SYSTEM, self.system)
                self.push(a)
                self.x_pointer(0)
                self.x_pointer(1)
                self.words.append(0x208b7fff7fff7ffe)               # ret


class Library:
    def __init__(self, driver):
        self.process = subprocess.Popen([driver], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.values = values()

    def close(self):
        self.process.stdin.close()
        if self.process.wait():
            raise SystemExit('the driver failed')

    def run(self, requests, fault=None):
        """What the outside learned from each request, in the terms of the model."""
        classes, tops, trees = scripts(requests)
        data = [len(tops), *(x for top in tops for x in top)]
        for entries in classes:
            code = Assembler(entries, fault)
            words, pcs = code.words or [0x208b7fff7fff7ffe], code.pcs or [0]
            data += [len(words), len(code.hints), len(pcs), *map(hex, words),
                     *(x for h in code.hints for x in h), *pcs]
        self.process.stdin.write(' '.join(map(str, data)) + '\n')
        self.process.stdin.flush()
        ways, lines = [], None
        while (line := self.process.stdout.readline().split()) != ['done']:
            if not line:
                raise SystemExit(f'the driver stopped on {requests}')
            if line[0] == 'way':
                lines = []
                ways.append(lines)
            else:
                lines.append(line)
        if len(ways) != WAYS or any(way != ways[0] for way in ways):
            raise SystemExit(f'the outside can tell what was remembered\n{requests}\n' +
                             '\n'.join(map(str, ways)))
        return self.observe(ways[0], trees)

    def observe(self, lines, trees):
        out, tree = [], iter(trees)
        asked, calls, writes, store = [], [], [], 0
        for line in lines:
            if line[0] == 'ask':
                asked.append(int(line[1]))
            elif line[0] == 'call':
                split = line.index('words:')
                parent, name, status, _, _, hashes, curves = map(int, line[1:8])
                calls.append((parent, name-100, status, hashes, curves, [int(x, 16) for x in line[split+1:]]))
            elif line[0] == 'access':
                x = self.values.get(int(line[5], 16))
                if line[1] != '1':                                  # CVM_ACCESS_WRITE
                    raise SystemExit(f'unexpected access {line}')
                writes.append(x)
                store = x if line[4] == '1' else store              # one that the host applies
            else:
                started = [name for parent, name, *_ in calls if parent >= 0]
                if asked != list(dict.fromkeys(started)):
                    raise SystemExit(f'the host was asked for {asked}, the calls run {started}')
                out.append(self.request(line, next(tree), calls, writes, store))
                asked, calls, writes, store = [], [], [], 0
        return out

    def walk(self, calls, i):
        """Starts and ends of call i and those below it, in order."""
        parent, name, status, hashes, curves, words = calls[i]
        log = [('call', name)] if parent >= 0 else []
        for j, other in enumerate(calls):
            if other[0] == i:
                log += self.walk(calls, j)
        if status in (RETURNED, PANICKED):
            x = self.values.get(words[0]) if len(words) == 1 else words
            log.append((('return', 'panic')[status], x, hashes, curves))
        return log

    def request(self, receipt, entries, calls, writes, store):
        status, why, error, call, pc = map(int, receipt[1:6])
        log = self.walk(calls, 0)
        if status in (RETURNED, PANICKED):
            return Outside(log, writes, store)
        if (status, why, error) == (ENDED, WHY_VM, WRONG_BUILTIN):
            return Outside([*log, ('ended', entries[call]['at'].get(pc))], None, 0)
        return Outside([('stopped', status, why, error)], None, None)


class Outside(NamedTuple):
    log: list           # starts and ends of calls, in order
    writes: list        # all writes, undone ones too. None if the transaction ended
    store: int          # what the host has to store, 0 if nothing

    def follows(self, want, whole):
        """Unfinished requests are compared as far as the model went."""
        if whole:
            return self == want
        return self.log[:len(want.log)] == want.log and self.writes == want.writes


def expected(world):
    """The same terms for the model, which asks the host again for each call."""
    log, writes = [], []
    for s in world['seen']:
        if s['what'] == 'ask':
            log.append(('call', s['x']))
        elif s['what'] == 'write':
            writes.append(s['x'])
        elif s['what'] == 'ended':
            log.append(('ended', s['x']))
            writes = None
        else:
            log.append((s['what'], s['x'], s['hashes'], s['curves']))
    return Outside(log, writes, world['store'])


def requests_of(states):
    """The last state of each request of a path. The last one may be unfinished."""
    ends = [a for a, b in zip(states, states[1:]) if b['script'][:1] and
            len(b['script']) == 1 and a['script'] and a['script'] != b['script']]
    return [s for s in [*ends, states[-1]] if s['script']]


def replay(library, name, states, count, fault=None):
    """Returns whether C differs from the engine of the model or, with a fault,
    from the model."""
    ends = requests_of(states)
    noticed = False
    for i, (s, got) in enumerate(zip(ends, library.run([s['script'] for s in ends], fault), strict=True)):
        want, whole = expected(s['real']), not s['real']['frames']
        good = got.follows(want, whole)
        if fault:
            noticed |= not good
            continue
        if not good:
            raise SystemExit(f'{name}, request {i}: {s["script"]}\nC     {got}\nmodel {want}')
        # The engine of the model may not know of a refusal yet. That is no
        # difference as long as it told nothing since.
        if whole and s['mine']['frames']:
            noticed |= s['mine']['seen'] != s['real']['seen'][:-1]
        else:
            noticed |= expected(s['mine']) != want
        count['requests'] += 1
        count['unfinished'] += not whole
        for item in want.log:
            count[item[0]] += 1
        count['write'] += len(want.writes or [])
    return noticed


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('driver', type=Path)
    library, count = Library(p.parse_args().driver.resolve()), Counter()
    good, bad = paths.tests('Reuse.qnt')
    good.update(paths.samples('Reuse.qnt', 400, 24, 0x20))
    for name, states in good.items():
        if states[-1]['script'] and replay(library, name, states, count):
            raise SystemExit(f'{name}: the sound engine of the model differs')
    for source in (bad, paths.search('Reuse.qnt', 24, 0x21)):
        for name, states in source.items():
            seen = replay(library, name, states, count)
            left = states[-1]['jobs'] and not states[-1]['mine']['frames']
            if not seen and (source is bad or not left):
                raise SystemExit(f'{name}: the wrong engine of the model was not noticed')
            print(f'  {name}: C is right, the shortcut ' +
                  ('tells the outside something else' if seen else 'leaves work behind'))
    # The replay itself: hashes with swapped inputs, and one hash too many.
    for fault in ('swap', 'extra'):
        hits = sum(replay(library, n, s, count, fault) for n, s in good.items() if s[-1]['script'])
        if hits < 50:
            raise SystemExit(f'the replay does not see a wrong program ({fault}): {hits}')
    library.close()
    few = [k for k in ('call', 'return', 'panic', 'ended', 'write') if count[k] < 50]
    if few:
        raise SystemExit(f'too few of {few}: {count}')
    print(f'Quint requests -> C library: {len(good)} paths, three ways each, {dict(count)}')


if __name__ == '__main__':
    main()
