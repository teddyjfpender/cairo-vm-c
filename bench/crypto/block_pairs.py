"""Alternate the two builds of the same Blockifier checkout.

Run after make -C <host>/blockifier CVM=<vm> all build/test-profile
in separate trees. Only the uninstrumented signed cases are execution
timings. The heavy synthetic profiles include phase instrumentation.
"""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
from statistics import median, quantiles
from subprocess import run
import sys


def signed(path, *flags):
    result = run([sys.executable, "-B", "signed/run.py", "--built", *flags],
                 cwd=path, capture_output=True, check=True)
    return result.stdout


def sample(path, rounds):
    lines = signed(path, "--rounds", str(rounds)).splitlines()
    rows = [json.loads(line) for line in lines if line.startswith(b"{")]
    if [r["round"] for r in rows] != list(range(1, rounds + 1)):
        raise ValueError("incomplete signed trial")
    samples = {"signed": [r["ns"] for r in rows]}
    for width in (1, 4):
        result = run(["./build/test-profile", "heavy", str(width)], cwd=path,
                     capture_output=True, text=True, check=True)
        profile, work = map(json.loads, result.stderr.splitlines())
        if profile["rounds"] != work["blocks"] or not work["cpu_ns"]:
            raise ValueError("incomplete phase profile")
        if (profile["workers"], profile["profile"], profile["serial_fallback_txs"]) != (width, "heavy", 0):
            raise ValueError("unexpected worker configuration")
        samples[f"profile_{width}"] = [profile["warm_sum_ns"] / profile["rounds"]]
    if any(min(times) <= 0 for times in samples.values()):
        raise ValueError("nonpositive duration")
    return samples


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trees", nargs=2, type=Path)
    parser.add_argument("--pairs", type=int, default=11)
    parser.add_argument("--rounds", type=int, default=50)
    args = parser.parse_args()
    if args.pairs < 3 or args.rounds < 1 or args.trees[0].samefile(args.trees[1]):
        parser.error("supply two different trees and at least three pairs")
    traces = [signed(path, "--json") for path in args.trees]
    if not traces[0] or traces[0] != traces[1]:
        raise ValueError("different signed traces")
    for rel in ("Makefile", "signed/run.py", "oracle/profile.c", "oracle/work.c", "build/cvm/.installed"):
        if (args.trees[0] / rel).read_bytes() != (args.trees[1] / rel).read_bytes():
            raise ValueError(f"mismatched input or flags: {rel}")
    hashes = [sha256((path/"build/libblockifier.so").read_bytes()).hexdigest()
              for path in args.trees]
    trials = []
    for i in range(args.pairs):
        trial = [None, None]
        for k in (i % 2, 1 - i % 2):
            trial[k] = sample(args.trees[k], args.rounds)
        trials.append(trial)
    summary = {}
    for name in trials[0][0]:
        pairs = [(median(a[name]), median(b[name])) for a, b in trials]
        ratios = [a/b for a, b in pairs]
        q1, mid, q3 = quantiles(ratios, n=4, method="inclusive")
        summary[name] = dict(control_ns=median(a for a, _ in pairs),
                             candidate_ns=median(b for _, b in pairs),
                             ratio=mid, lower=q1, upper=q3)
    print(json.dumps(summary, indent=2), file=sys.stderr)
    print(json.dumps(dict(summary=summary, trials=trials, sha256=hashes,
                          cpus=sorted(os.sched_getaffinity(0)),
                          trace_sha256=sha256(traces[0]).hexdigest())))


if __name__ == "__main__":
    main()
