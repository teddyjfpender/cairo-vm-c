"""Compare matched static libraries with the same C drivers. Prints JSON."""
import argparse
from hashlib import sha256
import json
import shlex
from pathlib import Path
from statistics import median
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


DRIVERS = ["sha_calls", "ecdsa_calls", "hash_calls", "primitives", "public"]


def build(root, cc, host, drivers):
    for driver in drivers:
        source = HERE.parent / "public/drive.c" if driver == "public" else HERE / (driver + ".c")
        args = [cc, "-Iinclude", "-Iexamples", "-Itests", "-Isrc", "-O3", "-std=c99", "-pedantic-errors",
                "-Wall", "-Wextra", "-Werror", source]
        if driver in ("field_calls", "pedersen_calls"):
            # This driver includes the internal residue kernels: apply
            # the very same feature switches as the library it measures.
            args.extend(shlex.split((root / "build/.flags").read_text().splitlines()[2]))
        if host:
            args.append("-DHOST_DIGESTS")
        if driver == "sha_calls":
            args.append("tests/contract.c")
            if (root / "tests/shown.c").is_file():
                args.append("tests/shown.c")
        subprocess.run([*args, "build/libcvm.a", "-o", "build/" + driver], cwd=root, check=True)


def read_public(root, rows):
    # Use a single class/input file for both drivers and compare the
    # complete printed receipt. Keep the same repetition counts as #12.
    folder = ROOT / "build/crypto"
    checks = "".join(f"check {r.name}\n" for r in rows)
    times = "".join(f"time {r.name} {r.calls}\n" for r in rows)
    result = subprocess.check_output([root/"build/public", folder/"class.txt", folder/"cases.txt"],
                                     input=checks+times, text=True).splitlines()
    receipts = result[:-len(rows)]
    if receipts.count("panicked 0") != len(rows):
        raise ValueError(receipts)
    return {"contract_" + r.name: (int(line.split()[0])/r.calls, receipts)
            for r, line in zip(rows, result[-len(rows):], strict=True)}


def read(root, driver, seed, poseidon_tails=False):
    param = {"sha_calls": 16384, "ecdsa_calls": 64, "hash_calls": seed, "primitives": seed, "curve_calls": seed, "field_calls": seed,
             "pedersen_calls": seed, "poseidon_rows": seed, "append_calls": seed}[driver]
    binary = root / "build" / driver
    if driver == "poseidon_rows":
        result = {}
        widths = [*range(1, 17), 64] if poseidon_tails else [1, 7, 8, 9, 16, 64]
        for suffix, args in (("", []), ("_cache", ["cache"])):
            if poseidon_tails:
                args.append("--tails")
            lines = subprocess.check_output([binary, *args], text=True).splitlines()
            if [int(line.split()[0]) for line in lines] != widths:
                raise ValueError("unexpected Poseidon row widths")
            for n, _, ns, _, _, digest in map(str.split, lines):
                result["poseidon_rows"+suffix+"_"+n] = float(ns), digest
        return result
    lines = subprocess.check_output([binary, str(param)], text=True).splitlines()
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
    parser.add_argument("--baseline-digests", action="store_true",
                        help="also exercise the optional byte APIs in the baseline")
    parser.add_argument("--candidate", type=Path, default=ROOT)
    parser.add_argument("--drivers", choices=DRIVERS+["curve_calls", "field_calls", "pedersen_calls", "poseidon_rows", "append_calls"], nargs="+", default=DRIVERS)
    parser.add_argument("--poseidon-tails", action="store_true",
                        help="measure every Poseidon row width from 1 to 16 and the 64-row control")
    args = parser.parse_args()
    if args.poseidon_tails and "poseidon_rows" not in args.drivers:
        parser.error("--poseidon-tails requires poseidon_rows in --drivers")
    roots = [args.baseline.resolve(), args.candidate.resolve()]
    flags = [(p / "build/.flags").read_text().splitlines() for p in roots]
    if args.pairs < 1 or roots[0] == roots[1] or flags[0] != flags[1]:
        parser.error("expected distinct trees, identical build flags and positive pair count")
    for j, root in enumerate(roots):
        build(root, args.cc, j == 1 or args.baseline_digests, args.drivers)
    if "public" in args.drivers:
        sys.path.insert(0, str(HERE.parent / "public"))
        import cases
        contracts = cases.write(ROOT / "build/crypto")
    rows = {}
    for i in range(args.pairs):
        for driver in args.drivers:
            sample = [None, None]
            for j in (i % 2, 1 - i % 2):
                sample[j] = (read_public(roots[j], contracts) if driver == "public"
                             else read(roots[j], driver, args.seed + i, args.poseidon_tails))
            before, after = sample
            for key in before.keys() | after.keys():
                if key in before and before[key][1] != after[key][1]:
                    raise ValueError(("output mismatch", i, key))
                if key not in before and (args.baseline_digests or not key.startswith(
                        ("sha3_", "blake3_", "shake"))):
                    raise ValueError(("missing baseline", key))
                pair = [r[key][0] if key in r else None for r in sample]
                rows.setdefault(key, []).append(pair)
        print("pair", i+1, file=sys.stderr, flush=True)
    for key, pairs in sorted(rows.items()):
        old, new = zip(*pairs)
        ratio = median(a/b for a, b in pairs) if old[0] else None
        print(key, median(old) if old[0] else "-", median(new), ratio, file=sys.stderr)
    print(json.dumps(dict(flags=flags[0], seed=args.seed, units="ns per call or program, per row for poseidon_rows, per step for run_",
                          libraries=[sha256((r/"build/libcvm.a").read_bytes()).hexdigest()
                                     for r in roots], samples=rows), sort_keys=True))


if __name__ == "__main__":
    main()
