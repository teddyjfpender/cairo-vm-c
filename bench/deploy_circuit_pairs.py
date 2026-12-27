"""Rebuild and time the isolated Deploy and circuit patches on Linux x86-64."""
import argparse
import json
import math
import os
from pathlib import Path
import re
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
BASE = "8ba38cfb287bbb20ebe8e32e7e7c4912af28579d"
PATCHES = ["4e0b93504db8048c1367c86bf8ad043226af413f",  # Deploy
           "d544c0565148a3ac965a450c42d17fd09dbdc3cf",  # residue
           "36cb70fef5c72aed03dba4bd1140fe52e1b19adb",  # natural
           "bb6bab23349aaa6c2d3acabd8325108d385c7fb6"]  # circuit
FLAGS = "-O3 -DCVM_USE_INT128 -march=x86-64-v3 -madx"
WARN = "-std=c89 -pedantic-errors -Wall -Wextra -Werror"


def extract(work):
    archive = subprocess.check_output(
        ["git", "archive", BASE, "Makefile", "include", "src", "examples/starknet_0_14_4.h",
         "tests/contract.c", "tests/contract.h", "tests/shown.c", "tests/shown.h"], cwd=HERE.parent)
    subprocess.run(["tar", "-xf", "-"], input=archive, cwd=work, check=True)


def apply_sources(work, changes):
    # Restrict the public commits to the library and omit other PR changes.
    for change in changes:
        patch = subprocess.check_output(
            ["git", "diff", "--no-ext-diff", change + "^", change, "--", "src"], cwd=HERE.parent)
        subprocess.run(["git", "apply", "--no-index"], cwd=work, input=patch, check=True)


def build(work, side, drivers):
    subprocess.run(["make", "-s", "build/libcvm.a", "CC=gcc", "CFLAGS=" + FLAGS],
                   cwd=work, stdout=sys.stderr, check=True)
    for driver in drivers:
        extra = ["tests/contract.c", "tests/shown.c"] if driver == "deploy" else []
        subprocess.run(["gcc", *FLAGS.split(), *WARN.split(), "-Iinclude", "-Isrc",
                        "-Itests", "-Iexamples", HERE / (driver + ".c"), *extra,
                        "build/libcvm.a", "-o", work / (driver + side)], cwd=work, check=True)


def measure(work, driver, args, names, count, clock, patches):
    pairs = {name: [] for name in names}
    checks = {}
    for i in range(count):
        order = ("base", "candidate") if i % 2 == 0 else ("candidate", "base")
        trial = {}
        for side in order:
            lines = subprocess.check_output([work / (driver + side), *args], text=True).splitlines()
            if len(lines) != len(names):
                raise ValueError(lines)
            trial[side] = {}
            for expected, line in zip(names, lines):
                name, duration, check = line.split()
                ns = float(duration)
                if (name != expected or not math.isfinite(ns) or ns <= 0 or
                        checks.setdefault(name, check) != check):
                    raise ValueError((side, checks, line))
                trial[side][name] = ns
        for name in names:
            pairs[name].append([trial["base"][name], trial["candidate"][name]])
    for name, rows in pairs.items():
        print(name, *(round(median(times), 2) for times in zip(*rows)),
              round(median(a/b for a, b in rows), 3), file=sys.stderr, flush=True)
    return dict(clock=clock, source_patches=patches, checks=checks, pairs=pairs)


def metadata(cpu):
    return dict(base=BASE, cpu=cpu, cflags=FLAGS, warnings=WARN,
                compiler=subprocess.check_output(["gcc", "--version"], text=True).splitlines()[0],
                units="ns per call or circuit, [base, candidate], alternating order")


def dump(data):
    return re.sub(r"\[\s+([0-9.]+),\s+([0-9.]+)\s+\]", r"[\1, \2]",
                  json.dumps(data, sort_keys=True, indent=2))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpu", type=int, default=min(os.sched_getaffinity(0)))
    parser.add_argument("--pairs", type=int, help="override both stored pair counts")
    args = parser.parse_args()
    if args.cpu not in os.sched_getaffinity(0) or (args.pairs is not None and args.pairs < 1):
        parser.error("select an allowed CPU and a positive pair count")
    data = metadata(args.cpu)
    with TemporaryDirectory() as tmp:
        work = Path(tmp)
        extract(work)
        build(work, "base", ["deploy", "circuit"])
        apply_sources(work, PATCHES[:1])
        build(work, "candidate", ["deploy"])
        apply_sources(work, PATCHES[1:])
        build(work, "candidate", ["circuit"])
        os.sched_setaffinity(0, {args.cpu})
        for n in ("0", "3", "16"):
            key = "deploy-" + n
            data[key] = measure(work, "deploy", [n], [key], args.pairs or 13,
                                "CLOCK_MONOTONIC", PATCHES[:1])
        names = ["circuit-1-1", "circuit-1-32", "circuit-6-1", "circuit-6-32"]
        data["circuit"] = measure(work, "circuit", [], names, args.pairs or 11,
                                  "CLOCK_THREAD_CPUTIME_ID", PATCHES)
    print(dump(data))


if __name__ == "__main__":
    main()
