"""Store per-block timings from the existing paired Perseverance/C oracle.

Run this script from the repository root. All 100 blocks execute from a
single verified parent. At each height, the same transaction inputs are
replayed against an unchanged parent with alternating C/Rust order. Only
the final checked candidate advances the parent. Raw block arrays retain
the warmup prefix. The two summaries exclude that prefix.
"""
import argparse
import json
import os
from pathlib import Path
import platform
from statistics import median
import sys
from types import SimpleNamespace

sys.path.insert(0, str(Path("blockifier/oracle").resolve()))
import window


def summarize(rows, warmup):
    summary = dict(blocks=len(rows), transactions=sum(r["transactions"] for r in rows))
    for key in ("c_ns", "rust_ns"):
        series = zip(*(row[key] for row in rows), strict=True)
        totals = [sum(values) for values in series][warmup:]
        summary[key] = totals
        summary[key + "_median"] = median(totals)
    return summary


def profile(args, verify=None, records=None):
    width = getattr(args, "workers", 1)
    settings = SimpleNamespace(oracle=args.oracle, fees=args.bin / "fees", exe=args.bin / "window_rust",
                               chained_os=True, pair=True, workers=width, rust_workers=width,
                               rounds=args.rounds + args.warmup, capture_dir=None,
                               check_migration=False, audit_reads=width > 1)
    table = window.native.new_table()
    window.check(table, "Pedersen table")
    if records is None:
        records = []
    try:
        report = window.replay(settings, table, capture=records)
        if verify is not None:
            verify(records[1:], table)
    finally:
        window.native.free_table(table)
    rows = []
    for request, response in records[1:]:
        txs = json.loads(request)["transactions"]
        rows.append(dict(height=response["number"], transactions=len(txs),
                         c_ns=response["c_ns"], rust_ns=response["ns"]))
    window.check(len(rows) == 100, "expected 100 mainnet blocks")
    raw = summarize(rows, 0)
    window.check(raw["c_ns"] == report["candidate_ns"] and raw["rust_ns"] == report["rust_ns"],
                 "timing totals disagree with the verified run")
    singles = [r for r in rows if r["transactions"] == 1]
    window.check(len(singles) == 31, "unexpected number of single-transaction blocks")
    affinity = sorted(os.sched_getaffinity(0)) if hasattr(os, "sched_getaffinity") else None
    return dict(cpu=affinity, platform=platform.platform(),
                rounds=args.rounds, warmup=args.warmup, verification=report,
                all=summarize(rows, args.warmup), singles=summarize(singles, args.warmup), blocks=rows)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("oracle", type=Path, help="directory containing fixtures/")
    parser.add_argument("bin", type=Path, help="directory containing Perseverance fees and window_rust")
    parser.add_argument("--rounds", type=int, default=16)
    parser.add_argument("--warmup", type=int, default=2)
    args = parser.parse_args()
    if args.rounds < 1 or args.warmup < 0 or args.warmup + args.rounds > 1000:
        parser.error("require 1..1000 rounds including optional warmup")
    print(json.dumps(profile(args), indent=2))
