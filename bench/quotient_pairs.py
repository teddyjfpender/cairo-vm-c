"""Measure just the CPU changes against a pinned VM using one driver for both."""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shlex
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
DRIVER = ROOT / "bench/quotients.c"
OVERLAY = ("class_loop.h", "quick.h", "specialize.h", "touch.c", "touch.h")
BUILDS = {"portable": "-O3",
          "native": "-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD -mprefer-vector-width=512"}


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def build(base, flags, dst, overlay):
    # Extract regular source files only. Never write into an existing checkout.
    dst.mkdir()
    for folder in ("src", "include"):
        (dst / folder).mkdir()
        files = subprocess.check_output(
            ["git", "ls-tree", "-r", "--name-only", base, folder], cwd=ROOT, text=True)
        for name in files.splitlines():
            path = dst / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(subprocess.check_output(["git", "show", f"{base}:{name}"], cwd=ROOT))
    if overlay:
        for name in OVERLAY:
            (dst / "src" / name).write_bytes(overlay[name])
    binary = dst / "quotients"
    subprocess.run(["cc", "-std=c89", "-pedantic-errors", "-Wall", "-Wextra", "-Werror",
                    *shlex.split(flags), "-Iinclude", str(DRIVER),
                    *sorted((dst / "src").glob("*.c")), "-o", str(binary)], cwd=dst, check=True)
    return binary


def sample(binary, cpu):
    lines = subprocess.check_output(["taskset", "-c", str(cpu), binary], text=True).splitlines()
    values = {}
    for line in lines[1:]:
        name, steps, ns, checksum = line.split()
        if name in values or float(ns) <= 0:
            raise ValueError(line)
        values[name] = int(steps), float(ns), checksum
    if set(values) != {"equal", "word", "same_divisor", "chain", "unrelated"}:
        raise ValueError(values)
    return values


def measure(binaries, cpu, pairs):
    samples, controls = {}, {}
    for i in range(pairs):
        order = 1 if i % 2 == 0 else -1
        left, right = [sample(b, cpu) for b in binaries[::order]][::order]
        for name, (steps, ns, checksum) in left.items():
            control = [steps, checksum]
            if ([right[name][0], right[name][2]] != control or
                    controls.setdefault(name, control) != control):
                raise ValueError((name, left, right))
            samples.setdefault(name, []).append([ns, right[name][1]])
    for name, rows in samples.items():
        print(name, *(round(median(t), 2) for t in zip(*rows)),
              round(median(a/b for a, b in rows), 3), file=sys.stderr, flush=True)
    return {"steps_and_checksums": controls, "pairs": samples}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--base", default="8ba38cfb287bbb20ebe8e32e7e7c4912af28579d")
    p.add_argument("--overlay", default="8eee4fa8323ccc8401267f265d7c41c3b5e4cdcb")
    p.add_argument("--pairs", type=int, default=15)
    p.add_argument("--cpu", type=int, default=min(os.sched_getaffinity(0)))
    args = p.parse_args()
    if args.pairs < 1 or args.cpu not in os.sched_getaffinity(0):
        p.error("select a permitted CPU and a positive number of pairs")
    base = subprocess.check_output(["git", "rev-parse", "--verify", "--end-of-options",
                                    args.base + "^{commit}"], text=True, cwd=ROOT).strip()
    revision = subprocess.check_output(
        ["git", "rev-parse", "--verify", "--end-of-options", args.overlay + "^{commit}"],
        cwd=ROOT, text=True).strip()
    overlay = {name: subprocess.check_output(
        ["git", "show", f"{revision}:src/{name}"], cwd=ROOT) for name in OVERLAY}
    out = {"base": base, "driver": digest(DRIVER), "cpu": args.cpu,
           "compiler": subprocess.check_output(["cc", "--version"], text=True).splitlines()[0],
           "overlay": {name: hashlib.sha256(overlay[name]).hexdigest() for name in OVERLAY},
           "units": "process CPU ns per VM step, [base, candidate], alternating order"}
    with TemporaryDirectory() as work:
        for mode, flags in BUILDS.items():
            print(mode, file=sys.stderr, flush=True)
            binaries = [build(base, flags, Path(work) / (mode + str(k)), overlay if k else None) for k in (0, 1)]
            out[mode] = {"flags": flags, **measure(binaries, args.cpu, args.pairs)}
    # Keep the baseline and candidate of each pair on one line.
    data = json.dumps(out, sort_keys=True, indent=2)
    print(re.sub(r"\[\s+([0-9.]+),\s+([0-9.]+)\s+\]", r"[\1, \2]", data))


if __name__ == "__main__":
    main()
