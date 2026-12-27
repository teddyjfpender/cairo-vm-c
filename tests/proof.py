"""Compare the proof runners to fresh CPU steps and Rust's secure runner.

The padded runs are for the layouts plain and small, the others for STWO."""
import argparse
from copy import deepcopy
import hashlib
import itertools
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

BASE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(BASE / 'tools'), str(BASE / 'tests')]
import curve
import poseidon
import qm31
import vm
from run import run

# name, pre-padding steps, padded rows, holes, range bounds, final extents
CASES = [
    ('proof', 6, 8, 1, 32766, 32769, [13, 6]),
    ('proof_exact', 8, 16, 1, 32766, 32769, [17, 7]),
    ('proof_sparse', 5, 64, 81, 32766, 32769, [11, 85]),
    ('proof_offsets', 7, 32, 1, 32467, 32769, [15, 5]),
    ('proof_output', 8, 512, 1, 32765, 32769, [16, 8, 1, 192, 64, 2]),
]

STWO = ('all_cairo_stwo', 'stwo_no_ecop')
# name, rows, layouts, what builtin segments use, cells that no instruction wrote
UNPADDED = [
    *((name, used+1, STWO, {}, 0) for name, used, *_ in CASES),
    ('proof_blake', 47, STWO, {}, 0),
    ('proof_qm31', 40, STWO, {}, 0),
    ('proof_elsewhere', 11, STWO, {}, 0),
    ('proof_stwo', 300, STWO[:1], dict(pedersen=51, range_check=2, bitwise=15, ec_op=7, poseidon=12,
                                       range_check96=20, add_mod=7, mul_mod=14), 16+7+2+5),
    # All that the layout without ec_op has. There the segments after bitwise have other numbers.
    ('proof_no_ecop', 269, STWO, dict(pedersen=6, range_check=1, bitwise=85, poseidon=12,
                                      range_check96=12, add_mod=7, mul_mod=7), 1+17*3+2+3),
]
WIDTH = dict(pedersen=3, range_check=1, bitwise=5, ec_op=7, poseidon=6, range_check96=1, add_mod=7, mul_mod=7)
DIGEST = hashlib.blake2s(struct.pack('<32I', *range(32))).digest()


def check(ok, message):
    if not ok:
        raise AssertionError(message)


def expect_rejected(document, layout, budget):
    try:
        run(document, budget, layout, proof=True)
    except ValueError:
        return
    raise AssertionError('malformed or over-budget proof run accepted')


def fixtures():
    for name, used, padded, holes, low, high, sizes in CASES:
        path = BASE / 'bench' / (name + '.json')
        document = json.loads(path.read_bytes())
        layout = 'small' if document['builtins'] else 'plain'
        yield path, document, layout, used, padded, holes, low, high, sizes


def witnesses():
    """Re-execute every padding row, then compare the complete relocated exports."""
    for path, doc, layout, used, padded, holes, low, high, sizes in fixtures():
        stack = [{'ptr': [1, 2]}, {'felt': '0'}]
        stack.extend({'ptr': [2+i, 0]} for i in range(len(doc['builtins'])))
        initial = [stack] + [[] for _ in sizes[2:]]
        scenario = dict(program=[str(int(x, 16)) for x in doc['data']], steps=padded,
                        extensions=[False]*3, data=initial, ap=2, fp=2,
                        pc=doc['identifiers']['__main__.__start__']['pc'], strict_v4=True,
                        public_output=[[2, 0]] if doc['builtins'] else [])
        raw = vm.run(scenario)
        report = run(doc, padded, layout, proof=True)
        check(not raw['error'] and raw['done'] == padded, path)
        check(raw['registers'][-1] == report['registers'], path)
        first_stop = next(i for i, r in enumerate(raw['registers'])
                          if r[:2] == report['registers'][:2])
        check(first_stop == used and report['padding'] == padded-used, path)
        check(report['holes'] == holes and report['sizes'] == sizes, path)
        check([report['public'][k] for k in ('n_steps', 'rc_min', 'rc_max')] ==
              [padded, low, high], path)
        bases = list(itertools.accumulate(sizes, initial=1))
        rows = b''.join(struct.pack('<QQQ', bases[1]+ap, bases[1]+fp, bases[seg]+pc)
                        for seg, pc, ap, fp in raw['registers'][:-1])
        check(rows == report['trace'], f'{path} padded trace')
        memory = bytearray()
        for seg, cells in enumerate(raw['memory']):
            for off, value in enumerate(cells):
                if value is None:
                    continue
                if 'felt' in value:
                    word = int(value['felt'])
                else:
                    target, idx = value['ptr']
                    word = bases[target] + idx
                memory.extend(struct.pack('<Q', bases[seg]+off))
                memory.extend(word.to_bytes(32, 'little'))
        check(memory == report['memory'], f'{path} padded memory')
        yield 'padded/' + path.stem, scenario, None


def felt(x):
    return {'felt': str(x)}


def outputs(kind, x):
    """What a builtin owes for its inputs, from the Python references of the other tests."""
    if kind == 'bitwise':
        return [x[0] & x[1], x[0] ^ x[1], x[0] | x[1]]
    if kind == 'pedersen':
        low = (1 << 248) - 1
        point = POINTS[0]
        for value, base in ((x[0] & low, 1), (x[0] >> 248, 2), (x[1] & low, 3), (x[1] >> 248, 4)):
            point = curve.combine(point, POINTS[base], value)
        return [point[0]]
    if kind == 'poseidon':
        return list(poseidon.reference(x))
    if kind == 'ec_op':
        return list(curve.combine(tuple(x[:2]), tuple(x[2:4]), x[4]))
    return []


POINTS = curve.parse(curve.VECTORS)[1]


def many(document, n):
    """The program with all builtins, with n Pedersen hashes instead of 17."""
    document = deepcopy(document)
    data = document['data']
    for old, new in ((17, n), (3*17, 3*n)):
        check(data.count(hex(old)) == 1, 'the program has changed')
        data[data.index(hex(old))] = hex(new)
    return document


def unpadded_cases():
    for name, steps, layouts, used, holes in UNPADDED:
        path = BASE / 'bench' / (name + '.json')
        document = json.loads(path.read_bytes())
        for layout in layouts:
            yield name, document, layout, steps, used, holes
        if name == 'proof_stwo':
            for n in (4, 16, 200):
                yield (f'{name} with {n} hashes', many(document, n), layout, steps+8*(n-17),
                       dict(used, pedersen=3*n), holes+n-17)


def unread(document, layout, budget):
    """The builtin cells that main leaves empty in an ordinary run."""
    result = run(document, budget, layout, pie=True)
    segments = [key >> 47 & 65535 for key, in struct.iter_unpack('<Q32x', result['raw'])]
    names = document['builtins']
    return sum(-(-result['sizes'][i] // WIDTH[x]) * WIDTH[x] - segments.count(i)
               for i, x in enumerate(names, 2) if x != 'output')


def explain(name, doc, layout, steps, used, holes):
    """One run without padding, against everything that is known without Rust."""
    # The command reserves two stack cells for a step, and one fixture skips 80.
    budget = steps+40 if name == 'proof_sparse' else steps
    result = run(doc, budget, layout, proof=True, padding=False)
    check(result == run(doc, 2*budget, layout, fast=False, proof=True, padding=False), (name, 'fast and reference'))
    check(result['steps'] == steps == len(result['rows']), (name, result['steps']))
    kinds = ['output', 'pedersen', 'range_check', 'bitwise', 'ec_op', 'poseidon', 'range_check96',
             'add_mod', 'mul_mod']
    if layout == 'stwo_no_ecop':
        kinds.remove('ec_op')
    data, last = result['data'], result['rows'][-1]
    check(len(data) == len(kinds)+3 and [len(x) for x in data] == result['used'], (name, 'segments'))
    for kind, cells, size in zip(kinds[1:], data[3:], result['sizes'][3:]):
        width = WIDTH[kind]
        check(len(cells) == used.get(kind, 0) and None not in cells, (name, kind))
        for i in range(0, len(cells), width):
            if kind in ('pedersen', 'bitwise', 'poseidon', 'ec_op'):
                x = [int(cell['felt']) for cell in cells[i:i+width]]
                y = outputs(kind, x)
                check(x[width-len(y):] == y, (name, kind, i))
        instances = len(cells)//width
        want = next((k for k in (2**i for i in range(4, 64)) if k >= instances)) if instances else 0
        check(size == want*width, (name, kind, 'reserved', size))
    check(data[-1] == [felt(0)]*4, (name, 'zeros'))
    for i in (0, 1, 2, -1):
        check(result['sizes'][i] == result['used'][i], (name, 'size', i))

    check(unread(doc, layout, budget) == holes, (name, 'unread outputs'))

    # Give the plain CPU, which knows no builtins, all their cells. It must make the same rows.
    names = doc['builtins']
    stack = [{'ptr': [1, 2]}, felt(0), *({'ptr': [2+kinds.index(x), 0]} for x in names)]
    scenario = dict(program=[str(int(x, 16)) for x in doc['data']], steps=budget, extensions=[True]*3,
                    data=[stack, *([] if i == 0 else x for i, x in enumerate(data[2:]))], ap=2, fp=2,
                    pc=doc['identifiers']['__main__.__start__']['pc'], strict_v4=True)
    raw = vm.run(scenario)
    check(not raw['error'] and raw['registers'][:steps] == result['rows'], (name, 'rows'))
    check(raw['memory'] == data and all(x == last for x in raw['registers'][steps:]), (name, 'memory'))
    end = [0, doc['identifiers']['__main__.__end__']['pc']]
    check([row[:2] for row in result['rows']].index(end) == steps-1, (name, 'first stop'))

    base = list(itertools.accumulate(result['sizes'][:-1], initial=1))
    check(result['trace'] == b''.join(struct.pack('<QQQ', base[1]+ap, base[1]+fp, base[seg]+pc)
                                      for seg, pc, ap, fp in result['rows']), (name, 'trace'))
    words = {base[i]+j: int(x['felt']) if 'felt' in x else base[x['ptr'][0]]+x['ptr'][1]
             for i, cells in enumerate(data) for j, x in enumerate(cells) if x}
    check(result['memory'] == b''.join(struct.pack('<Q', k)+x.to_bytes(32, 'little')
                                       for k, x in words.items()), (name, 'memory records'))
    cells = [*([0, i] for i in range(len(doc['data']))), *([1, i] for i in range(2+len(names))),
             *([1, i] for i in range(last[2]-len(names), last[2])), *([2, i] for i in range(len(data[2])))]
    check(result['cells'] == cells, (name, 'public cells'))
    keys = [base[i]+j for i, j in cells]
    check(result['public']['public_memory'] == [dict(address=k, page=0, value=hex(words[k]) if k in words else None)
                                                for k in keys], (name, 'public memory'))
    return result


def known():
    """The digest and the field products that the two new kinds of instructions give."""
    runs = {name: run(json.loads((BASE/'bench'/(name+'.json')).read_bytes()), 100, STWO[0],
                      proof=True, padding=False) for name in ('proof_blake', 'proof_qm31')}
    got = [int(x['felt']) for x in runs['proof_blake']['output']]
    check(struct.pack('<8I', *got) == DIGEST, 'BLAKE2s digest')
    a, b, more = (1, 2, 3, 4), (qm31.P-1, 5, qm31.P-2, 7), (9, 8, 7, 6)
    add, sub, mul, sub_left, div, constant = [
        qm31.unpack(int(x['felt'])) for x in (runs['proof_qm31']['output'][i] for i in (0, 2, 1, 3, 4, 5))]

    def plus(x, y):
        return tuple((i+j) % qm31.P for i, j in zip(x, y))

    check(add == plus(a, b) and constant == plus(a, more) and mul == qm31.product(a, b), 'QM31 forward')
    check(plus(b, sub) == a and sub == sub_left and qm31.product(b, div) == a, 'QM31 backward')


def altered():
    """Programs that must fail in both VMs, each by one word."""
    def change(name, old, new, which=0):
        document = json.loads((BASE/'bench'/(name+'.json')).read_bytes())
        data = document['data']
        at = [i for i, x in enumerate(data) if x == hex(old)]
        check(len(at) > which, (name, hex(old)))
        data[at[which]] = hex(new)
        return document

    y = 1668503676786377725805489344771023921079126552019160156920634619255970485781
    a = 1298074214647874006581370456899585
    yield 'a point that is not on the curve', change('proof_stwo', y, y+1)
    yield 'a range check of 2^128', change('proof_stwo', 2**128-1, 2**128)
    yield 'a range check of 2^96', change('proof_stwo', 5, 2**96+5)
    yield 'a gate with a wrong result', change('proof_stwo', 7, 8)
    yield 'one hash less than its pointer says', change('proof_stwo', 3*17, 3*16)
    yield 'one hash more than its pointer says', change('proof_stwo', 3*17, 3*18)
    yield 'a QM31 number that is not reduced', change('proof_qm31', a, a+2**31)
    yield 'a BLAKE2s word of 33 bits', change('proof_blake', 31, 2**32)


def differences(result, folder):
    """The parts of a run that are not what Rust wrote to a folder."""
    other = json.loads((folder/'rust.segments.json').read_bytes())
    public = json.loads((folder/'rust.public.json').read_bytes())
    for key in ('rc_min', 'rc_max'):    # only the padded path has a use for them
        del public[key]
    other.update(trace=(folder/'rust.trace').read_bytes(), memory=(folder/'rust.memory').read_bytes(), public=public)
    check(len(other) == 8, 'parts of a run')
    return sorted(key for key, value in other.items() if result[key] != value)


def ask_rust(rust, doc, layout, tmp):
    folder = Path(tempfile.mkdtemp(dir=tmp))
    path = folder/'program.json'
    path.write_text(json.dumps(doc))
    done = subprocess.run([rust, path, folder, '--proof', layout, '--no-padding'], capture_output=True)
    return folder if done.returncode == 0 else None


def notices(rust, tmp):
    """A comparison that cannot fail proves nothing."""
    name, doc, layout, steps, *_ = next(x for x in unpadded_cases() if x[0] == 'proof_stwo')
    folder = ask_rust(rust, doc, layout, tmp)
    result = run(doc, steps, layout, proof=True, padding=False)
    check(folder and differences(result, folder) == [], 'the comparison starts equal')

    def expect(part, change):
        copy = deepcopy(result)
        copy[part] = change(copy[part]) or copy[part]
        check(differences(copy, folder) == [part], ('not noticed', part))

    middle = steps//2
    for column in range(4):
        expect('rows', lambda x: x[middle].__setitem__(column, x[middle][column]+1))
    expect('rows', lambda x: x.pop())
    expect('data', lambda x: x[3].__setitem__(2, None))
    expect('data', lambda x: x[6].__setitem__(6, felt(1)))
    expect('used', lambda x: x.__setitem__(3, 50))
    expect('sizes', lambda x: x.__setitem__(3, 48))
    expect('cells', lambda x: x.pop())
    expect('cells', lambda x: x.insert(0, x.pop()))
    expect('trace', lambda x: x[:24*middle] + b'\xff' + x[24*middle+1:])
    expect('memory', lambda x: x[:-40])
    expect('public', lambda x: x['public_memory'][-1].__setitem__('value', '0x0'))
    # And one real run of another program: only a public word of the message differs.
    doc = json.loads((BASE/'bench/proof_blake.json').read_bytes())
    folder = ask_rust(rust, doc, STWO[0], tmp)
    doc['data'][doc['data'].index(hex(31))] = hex(30)
    other = differences(run(doc, 100, STWO[0], proof=True, padding=False), folder)
    check(other == ['data', 'memory', 'public'], other)


def without_padding(rust):
    known()
    with tempfile.TemporaryDirectory() as tmp:
        for name, doc, layout, steps, used, holes in unpadded_cases():
            result = explain(name, doc, layout, steps, used, holes)
            for budget in (1, steps-1):
                try:
                    run(doc, budget, layout, proof=True, padding=False)
                except ValueError as exc:
                    check(str(exc) == 'resource_limit', (name, budget, exc))
                else:
                    raise AssertionError((name, 'over budget'))
            expect_rejected(doc, layout, steps*4)
            if rust:
                folder = ask_rust(rust, doc, layout, tmp)
                check(folder, (name, layout, 'Rust refuses'))
                other = differences(result, folder)
                check(not other, (name, layout, other))
            print(f'{name}: {steps} rows in {layout}, {holes} outputs filled,',
                  'every row, cell, size and public cell as in Rust' if rust else 'checked against the plain CPU')
        count = 0
        for fault, doc in altered():
            for fast in (True, False):
                try:
                    run(doc, 5000, STWO[0], fast=fast, proof=True, padding=False)
                except ValueError as exc:
                    check(str(exc) != 'resource_limit', (fault, exc))
                else:
                    raise AssertionError(f'accepted: {fault}')
            check(not rust or not ask_rust(rust, doc, STWO[0], tmp), ('Rust accepts', fault))
            count += 1
        doc = json.loads((BASE/'bench/proof_stwo.json').read_bytes())
        for layout in ('stwo_no_ecop', 'plain', 'small', 'all_cairo', 'recursive'):
            try:
                run(doc, 5000, layout, proof=True, padding=False)
            except ValueError:
                continue
            raise AssertionError(f'accepted: ec_op in {layout}')
        if rust:
            notices(rust, tmp)
        print(count, 'altered programs refused', 'by both, and 15 planted differences noticed' if rust else '')


def main():
    target = Path(os.environ.get('CARGO_TARGET_DIR', BASE / 'bench/rust/target'))
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--live', action='store_true')
    p.add_argument('--rust', type=Path, default=target/'release/export')
    args = p.parse_args()
    for _ in witnesses():
        pass
    without_padding(args.rust if args.live else None)
    for path, doc, layout, used, padded, _, _, _, _ in fixtures():
        result = run(doc, padded, layout, proof=True)
        check(result == run(doc, padded*2, layout, fast=False, proof=True), path)
        for budget in (used, padded-1):
            expect_rejected(doc, layout, budget)
        bad = deepcopy(doc)
        bad['data'][doc['identifiers']['__main__.__end__']['pc']+1] = '0x1'
        expect_rejected(bad, layout, padded)
        expect_rejected(doc, 'recursive', padded)
        if args.live:
            with tempfile.TemporaryDirectory() as tmp:
                subprocess.run([args.rust, path, tmp, '--proof', layout], check=True)
                for kind in ('trace', 'memory'):
                    check(result[kind] == (Path(tmp)/('rust.'+kind)).read_bytes(), (path, kind))
                check(result['public'] == json.loads((Path(tmp)/'rust.public.json').read_bytes()),
                      (path, 'AIR public input'))
        print(path.stem, used, 'to', padded, 'steps, full trace and memory matched',
              'including Rust and AIR JSON' if args.live else 'against explicit CPU replay')


if __name__ == '__main__':
    main()
