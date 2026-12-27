"""Compare matched static libraries with the same C drivers. Prints JSON."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
from statistics import median
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def build(root, cc, host):
    for driver in ["sha_calls", "ecdsa_calls", "hash_calls"]:
        args = [cc, "-Iinclude", "-Iexamples", "-Itests", "-O3", "-std=c99", "-pedantic-errors",
                "-Wall", "-Wextra", "-Werror", HERE / (driver + ".c")]
        if host:
            args.append("-DHOST_DIGESTS")
        if driver == "sha_calls":
            args.append("tests/contract.c")
        subprocess.run([*args, "build/libcvm.a", "-o", "build/" + driver], cwd=root, check=True)


def read(root, driver, seed):
    param = {"sha_calls": 16384, "ecdsa_calls": 64, "hash_calls": seed}[driver]
    lines = subprocess.check_output([root / "build" / driver, str(param)], text=True).splitlines()
    if driver == "sha_calls":
        return {f"{r['algorithm']}_{r['blocks']}": (r["ns_per_call"], r["digest"])
                for r in map(json.loads, lines)}
    if driver == "ecdsa_calls":
        lines = lines[1:]
    return {name: (float(ns), value) for name, *_, ns, value in map(str.split, lines)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("--cc", default="cc")
    parser.add_argument("--pairs", type=int, default=11)
    parser.add_argument("--seed", type=int, default=130001)
    parser.add_argument("--candidate", type=Path, default=ROOT)
    args = parser.parse_args()
    roots = [args.baseline.resolve(), args.candidate.resolve()]
    flags = [(p / "build/.flags").read_text().splitlines() for p in roots]
    if args.pairs < 1 or roots[0] == roots[1] or flags[0] != flags[1]:
        parser.error("expected distinct trees, identical build flags and positive pair count")
    for j, root in enumerate(roots):
        build(root, args.cc, j == 1)
    rows = {}
    for i in range(args.pairs):
        for driver in ["sha_calls", "ecdsa_calls", "hash_calls"]:
            sample = [None, None]
            for j in (i % 2, 1 - i % 2):
                sample[j] = read(roots[j], driver, args.seed + i)
            before, after = sample
            for key in before.keys() | after.keys():
                if key in before and before[key][1] != after[key][1]:
                    raise ValueError(("output mismatch", i, key))
                if key not in before and not key.startswith(("sha3_", "blake3_", "shake")):
                    raise ValueError(("missing baseline", key))
                pair = [r[key][0] if key in r else None for r in sample]
                rows.setdefault(key, []).append(pair)
        print("pair", i+1, file=sys.stderr, flush=True)
    for key, pairs in sorted(rows.items()):
        old, new = zip(*pairs)
        ratio = median(a/b for a, b in pairs) if old[0] else None
        print(key, median(old) if old[0] else "-", median(new), ratio, file=sys.stderr)
    print(json.dumps(dict(flags=flags[0], seed=args.seed, units="ns per API call or program",
                          libraries=[sha256((r/"build/libcvm.a").read_bytes()).hexdigest()
                                     for r in roots], samples=rows), sort_keys=True))


if __name__ == "__main__":
    main()
