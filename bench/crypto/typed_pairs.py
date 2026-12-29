"""Measure two typed Blockifier builds against the same published Rust executor.

Each process rebuilds and signs its own deterministic payloads before timing.
The bridge reverses the order of C and Rust every round, compares all of its
ordinary checked outputs and requires one paid revert per four transactions.
Alternate the order of bridge processes too. Keep individual times in JSON.
"""
import argparse
import json
from pathlib import Path
from statistics import median
import subprocess
import sys


def measure(args, side, count):
    command = [sys.executable, "-IB", str(args.host / "oracle/signed_candidate.py"),
               str(getattr(args, side)), "--counts", str(count), "--rounds", "4"]
    row = json.loads(subprocess.check_output(command, text=True))
    case, = row["cases"]
    if case["count"] != count or case["paid_reverts"] != count//4:
        raise ValueError("wrong workload")
    if row["rust_class_steps"] or row["chained_os"]:
        raise ValueError("unexpected pricing")
    return row


def run(args, count):
    sides = ["control", "candidate"]
    samples = {side: {"c": [], "rust": []} for side in sides}
    hashes = {}
    inputs = None
    pairs = []
    for i in range(args.pairs):
        order = sides[::-1] if i % 2 else sides
        times = {}
        for side in order:
            row = measure(args, side, count)
            digests = [row[k + "_sha256"] for k in ("account", "token")]
            if inputs is None:
                inputs = digests
            if inputs != digests or hashes.setdefault(side, row["bridge_sha256"]) != row["bridge_sha256"]:
                raise ValueError("binary or class changed during measurement")
            times[side] = row["cases"][0]["samples_ns"]
            for k in ("c", "rust"):
                samples[side][k].extend(times[side][k])
        if hashes["control"] == hashes["candidate"]:
            raise ValueError("the same bridge was built twice")
        pairs.append(dict(order=order, ns=times))
    med = {side: {k: median(v) for k, v in samples[side].items()} for side in sides}
    ratios = [median(row["ns"]["control"]["c"])/median(row["ns"]["candidate"]["c"])
              for row in pairs]
    result = {side: med[side]["rust"]/med[side]["c"] for side in sides}
    print("signed", count, med, "Rust/C", result, "control/candidate", median(ratios),
          file=sys.stderr, flush=True)
    return dict(count=count, class_sha256=inputs, bridge_sha256=hashes,
                median_ns=med, rust_over_c=result, paired_c_ratio=median(ratios), samples=pairs)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("host", "control", "candidate"):
        p.add_argument(name, type=lambda s: Path(s).resolve(strict=True))
    p.add_argument("--pairs", type=int, default=6)
    args = p.parse_args()
    if args.pairs <= 0 or args.pairs % 2:
        p.error("use a positive even number of pairs")
    print(json.dumps([run(args, n) for n in (4, 32, 128)], indent=2))


if __name__ == "__main__":
    main()
