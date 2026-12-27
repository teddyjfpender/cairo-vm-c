"""Paired BLAKE2s VM and host runs across short groups and wide remainders.

Build both worktrees with the same flags, then run
    python3 bench/crypto/round3/blake_sizes.py ../baseline --cc clang-19 > sizes.json
The independent and chain timings include a fresh VM, inputs and output
verification. Their *_run_* rows measure only VM execution. Every pair
uses a fresh common seed, and the first executable alternates each pair.
"""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('baseline', type=Path)
    parser.add_argument('--candidate', type=Path, default=HERE.parents[2])
    parser.add_argument('--cc', default='cc')
    parser.add_argument('--pairs', type=int, default=15)
    parser.add_argument('--seed', type=int, default=17001)
    args = parser.parse_args()
    trees = [args.baseline.resolve(), args.candidate.resolve()]
    flags = [(tree/'build/.flags').read_text().splitlines() for tree in trees]
    if trees[0] == trees[1] or flags[0] != flags[1] or args.pairs < 2 or args.seed < 1:
        parser.error('use distinct trees with equal flags, at least two pairs and a positive seed')
    samples = {}
    libraries = []
    with TemporaryDirectory() as tmp:
        programs = [Path(tmp)/str(j) for j in range(2)]
        for tree, program in zip(trees, programs):
            lib = tree/'build/libcvm.a'
            libraries.append(sha256(lib.read_bytes()).hexdigest())
            subprocess.run([args.cc, '-std=c99', '-pedantic-errors', '-Wall', '-Wextra', '-Werror',
                            '-Iinclude', '-O3', HERE/'blake_sizes.c', lib, '-o', program],
                           check=True, cwd=tree)
        for i in range(args.pairs):
            rows = [None, None]
            for j in (i % 2, 1 - i % 2):
                output = subprocess.check_output([programs[j], str(args.seed+i)], text=True)
                rows[j] = {k: (float(ns), value) for k, ns, value in map(str.split, output.splitlines())}
            if rows[0].keys() != rows[1].keys() or not rows[0]:
                raise ValueError('inconsistent workloads')
            for key, (time, result) in rows[0].items():
                other, check = rows[1][key]
                if result != check or time <= 0 or other <= 0:
                    raise ValueError((i, key, result, check))
                samples.setdefault(key, []).append([time, other])
    print(json.dumps(dict(flags=flags[0], libraries=libraries, seed=args.seed,
                          driver=args.cc, units='CPU ns per group', samples=samples), sort_keys=True))


if __name__ == '__main__':
    main()
