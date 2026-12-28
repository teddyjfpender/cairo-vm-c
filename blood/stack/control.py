"""Time the checked Blood interpreter and fast path on identical envelopes."""
import argparse
import json
import os
from pathlib import Path
import statistics
import subprocess
import tempfile

from compare import BUILD, HERE, PYTHON, interval, invoke


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("corpus", type=Path)
    p.add_argument("--samples", type=int, default=12)
    p.add_argument("--rounds", type=int, default=3)
    p.add_argument("--cpu", type=int)
    args = p.parse_args()
    if args.cpu is not None:
        os.sched_setaffinity(0, {args.cpu})
    if args.samples < 2 or not 1 <= args.rounds <= 10000:
        p.error("need at least two samples and 1..10000 rounds")
    corpus = args.corpus.resolve()
    with corpus.open() as f:
        count = int(f.readline(), 16)
    with tempfile.TemporaryDirectory() as tmp:
        image = Path(tmp) / "signed.words"
        subprocess.run([*PYTHON, HERE / "prepare.py", image], check=True)
        expected = None
        results = []
        for i in range(args.samples):
            pair = {}
            for mode in (("ref", "fast") if i % 2 else ("fast", "ref")):
                cmd = lambda n: [BUILD / "blood-vm", "signed", image, n, mode, corpus]
                expected, timed = invoke(mode, cmd, args.rounds, expected, count)
                pair[mode] = statistics.median(row["ns"] for row in timed)
            results.append(pair)
        ratios = [pair["ref"] / pair["fast"] for pair in results]
        print(json.dumps(dict(cpu=args.cpu, corpus=corpus.name, rounds=args.rounds, medians_ns=results,
                              speedup=statistics.median(ratios), ci95=interval(ratios)), indent=2))


if __name__ == "__main__":
    main()
