"""Alternate two builds of a checked operation benchmark, retaining all pairs."""
import argparse
import json
import math
import os
from pathlib import Path
from statistics import median
from subprocess import check_output


def measure(binary, mode):
    flags = {'throughput': [], 'dict': ['--bench', '400'], 'hints': ['--bench'], 'source': [], 'finish': []}
    keys = {'throughput': ['copy', 'class', 'export'],
            'dict': ['equal', 'ordered128', 'byte', 'wide', 'reverse'], 'hints': ['divmod'],
            'source': ['fresh', 'retry', 'word128'], 'finish': ['none', 'isolated', 'dense']}
    lines = check_output([str(binary.resolve()), *flags[mode]], text=True).splitlines()
    values = {}
    for expected, line in zip(keys[mode], lines, strict=True):
        if mode == 'hints':
            line = 'divmod ' + line
        key, value, unit = line.split()
        want = {'copy': 'ns/step', 'class': 'ns/step', 'export': 'ns/cell',
                'divmod': 'ns/call', 'fresh': 'ns/write', 'retry': 'ns/write',
                'word128': 'ns/mul'}.get(expected, 'us')
        if key != expected or unit != want or not 0 < float(value) < math.inf:
            raise ValueError(line)
        values[key] = float(value)
    return values


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode', choices=('throughput', 'dict', 'hints', 'source', 'finish'))
    p.add_argument('baseline', type=Path)
    p.add_argument('candidate', type=Path)
    p.add_argument('--cpu', type=int)
    p.add_argument('--samples', type=int, default=15)
    args = p.parse_args()
    if args.samples < 1:
        p.error('expected a positive sample count')
    if args.cpu is not None:
        os.sched_setaffinity(0, {args.cpu})
    pairs = []
    for sample in range(args.samples):
        order = ['baseline', 'candidate']
        if sample % 2:
            order.reverse()
        row = {side: measure(getattr(args, side), args.mode) for side in order}
        print(json.dumps(dict(sample=sample, **row)), flush=True)
        pairs.append(row)
    for key in pairs[0]['baseline']:
        a = [pair['baseline'][key] for pair in pairs]
        b = [pair['candidate'][key] for pair in pairs]
        ratios = [x / y for x, y in zip(a, b)]
        print(json.dumps(dict(operation=key, baseline=median(a), candidate=median(b),
                              paired_median=median(ratios), faster=sum(r > 1 for r in ratios))))


if __name__ == '__main__':
    main()
