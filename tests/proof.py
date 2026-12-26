"""Compare the padded proof runner to fresh CPU steps and Rust's secure runner."""
import argparse
from copy import deepcopy
import itertools
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

BASE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BASE / 'tools'))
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


def main():
    target = Path(os.environ.get('CARGO_TARGET_DIR', BASE / 'bench/rust/target'))
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--live', action='store_true')
    p.add_argument('--rust', type=Path, default=target/'release/export')
    args = p.parse_args()
    for _ in witnesses():
        pass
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
