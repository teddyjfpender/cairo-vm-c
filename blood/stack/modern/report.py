"""Summarize raw multi.py results for independent, single-pass runs.

    python3 -B blood/stack/modern/report.py blood/results/mainnet/multi-[1-5].json

Pass the repeated-height file separately. A single window is the sum at a
fixed round across the selected heights. No trimming of the slowest samples.
"""
import argparse
import json
from pathlib import Path
from statistics import median, quantiles


def check(ok, label):
    if not ok:
        raise ValueError(label)


def comparable(d):
    return (d.get("blood_workers", 1), d["cpu"], d["environment"], d["archive_sha256"], d["warmup"], d["rounds"],
            d["verification"]["root"], d["shared"]["outputs_sha256"], d["shared"]["heights"])


def verify_rotation(sequence):
    """Check width positions independently of the benchmark driver."""
    first = [(1, 4, 8), (8, 4, 1), (4, 8, 1), (1, 8, 4), (8, 1, 4), (4, 1, 8)]
    expected = [(width, phase, trial)
                for phase, orders in (("first", first), ("repeated", first[:2]))
                for trial, order in enumerate(orders, 1) for width in order]
    check(len(sequence) == len(expected), "incomplete width rotation")
    for position, key in enumerate(expected, 1):
        actual = sequence.get(key)
        check(type(actual) is int and actual == position, f"invalid width rotation at {position}")


def group(runs, key):
    peers = ("rust", "c") if key == "all" else ("rust", "c", "blood")
    totals = {p: [] for p in peers}
    by_block = {p: [] for p in peers}
    for d in runs:
        start, count = d["warmup"], d["rounds"]
        summary = d[key]
        heights = summary.get("heights", range(20061000, 20061100))
        blocks = [b for b in d["blocks"] if b["height"] in heights]
        check([b["height"] for b in blocks] == list(heights), "missing or reordered heights")
        check(len(blocks) == summary["blocks"], "block count")
        check(sum(b["transactions"] for b in blocks) == summary["transactions"], "tx count")
        for peer in peers:
            rows = [b[peer + "_ns"] for b in blocks]
            check(all(len(row) == start + count and min(row) > 0 for row in rows), "invalid samples")
            samples = [sum(col) for col in zip(*rows, strict=True)][start:]
            check(samples == summary[peer + "_ns"], "timed totals")
            check(median(samples) == summary[peer + "_ns_median"], "median window")
            totals[peer].append(median(samples))
            by_block[peer].append([median(row[start:]) for row in rows])
    print(f"{key} ({len(blocks)} blocks, {summary['transactions']} tx)")
    centers = {p: median(totals[p]) for p in peers}
    times = {}
    for p in peers:
        times[p] = [median(col) for col in zip(*by_block[p], strict=True)]
        p95 = quantiles(times[p], n=100, method="inclusive")[94]
        print(f"  {p:5} median {centers[p] / 1e6:8.3f} ms, "
              f"p50/p95 height {median(times[p])/1000:.1f}/{p95/1000:.1f} us, "
              f"{summary['transactions'] * 1e9 / centers[p]:.1f} tx/s, "
              f"process ms {[round(t/1e6, 3) for t in totals[p]]}")
    if "blood" in peers:
        for p in ("c", "rust"):
            wins = sum(x < y for x, y in zip(times["blood"], times[p], strict=True))
            paired = [x - y for x, y in zip(totals["blood"], totals[p], strict=True)]
            print(f"  Blood vs {p} {centers[p] / centers['blood']:.3f}x, "
                  f"lower median at {wins}/{len(blocks)} heights, "
                  f"lower total in {sum(d < 0 for d in paired)}/{len(paired)} trials, "
                  f"median paired difference {median(paired) / 1e6:+.3f} ms")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results", type=Path, nargs="+")
    args = parser.parse_args()
    runs = [json.loads(p.read_bytes()) for p in args.results]
    check(all(comparable(d) == comparable(runs[0]) for d in runs), "incompatible runs")
    for name in ("singles", "mixed", "shared", "all"):
        group(runs, name)
