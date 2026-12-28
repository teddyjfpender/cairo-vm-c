"""Compare signed V3 execution on fresh ledgers with preloaded CASM classes.

Each peer prints three checked receipts and the final ledger before timing.
One timing covers a deploy, a transfer and a paid revert. The summary uses
the median within each process, then quartiles across processes. Speedups
use paired ratios and a 95% bootstrap interval for the median ratio.
Use --json to save all native timings and any counters reported by Blood.
"""

import argparse
import json
import os
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from bench import BUILD, ROOT, environment, interval

BF = ROOT / "blockifier"
PYTHON = [sys.executable, "-B"]


def invoke(name, command, rounds, expected):
    raw = subprocess.check_output([*command, str(rounds)], text=True, cwd=ROOT)
    rows = [json.loads(line) for line in raw.splitlines()]
    if len(rows) != 4 + rounds:
        raise ValueError(f"{name}: got {len(rows)} rows, expected {4 + rounds}")
    if expected is not None:
        for i, (got, want) in enumerate(zip(rows[:4], expected, strict=True)):
            # Keep booleans distinct from integers and preserve event order.
            if json.dumps(got, sort_keys=True) != json.dumps(want, sort_keys=True):
                raise ValueError(f"{name}: receipt/ledger row {i}: {got} != {want}")
    for i, row in enumerate(rows[4:], 1):
        if (type(row.get("round")) is not int or row["round"] != i
                or type(row.get("ns")) is not int or row["ns"] <= 0):
            raise ValueError(f"{name}: invalid timed batch {i}: {row}")
    return rows[:4], rows[4:]


def measure(commands, samples, rounds):
    reference = None
    for name, command in commands.items():
        rows, _ = invoke(name, command, 0, reference)
        if reference is None:
            reference = rows
    print("Three receipts, ordered events, nonce and balances match.")
    if not samples:
        return dict(verified=reference, summary={}, runs=[])

    # Reverse and rotate in pairs. With three peers every six samples cover
    # all permutations. Keep each process together when resampling speedups.
    order, runs = list(commands), []
    for i in range(samples):
        names = order if i % 2 == 0 else reversed(order)
        runs.append({n: invoke(n, commands[n], rounds, reference)[1] for n in names})
        if i % 2:
            order = order[1:] + order[:1]

    times = {n: [statistics.median(r["ns"] for r in run[n]) for run in runs]
             for n in commands}
    summary = {}
    for name, ns in times.items():
        lo, mid, hi = statistics.quantiles(ns, n=4, method="inclusive")
        stats = dict(batch_ns_p25=lo, batch_ns_p50=mid, batch_ns_p75=hi,
                     tx_per_second=3e9 / mid)
        for peer in ("c", "rust"):
            ratios = [x / y for x, y in zip(times[peer], ns, strict=True)]
            stats[f"speedup_over_{peer}"] = statistics.median(ratios)
            stats[f"speedup_over_{peer}_ci95"] = interval(ratios)
        summary[name] = stats
        print(f"{name:6} {mid / 1e6:8.3f} ms/batch  {3e9 / mid:8.1f} tx/s  "
              f"{stats['speedup_over_c']:.3f}x C  {stats['speedup_over_rust']:.3f}x Rust")
    return dict(verified=reference, summary=summary, runs=runs)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--samples", type=int, default=12, help="paired process groups")
    p.add_argument("--rounds", type=int, default=5, help="fresh timed batches per process")
    p.add_argument("--cpu", type=int, help="pin all peers to this logical CPU on Linux")
    p.add_argument("--check-only", action="store_true")
    p.add_argument("--json", type=Path)
    args = p.parse_args()
    if args.samples < 2 or not 1 <= args.rounds <= 10000:
        p.error("use at least two samples and 1..10000 rounds")
    if args.cpu is not None:
        if not hasattr(os, "sched_getaffinity") or args.cpu not in os.sched_getaffinity(0):
            p.error("choose an allowed CPU on Linux")
        os.sched_setaffinity(0, {args.cpu})

    blood = BUILD / "blood-vm"
    artifacts = [blood, BUILD / "signed-blockifier", BF / "build/libblockifier.a",
                 BF / "build/cvm/lib/libcvm.a"]
    for path in artifacts:
        if not path.is_file():
            p.error(f"missing build artifact {path}")
    report = environment(args.cpu, artifacts)
    report.update(chain="BF_SIGNED_TEST", protocol="0.14.4", transactions_per_batch=3,
                  samples=0 if args.check_only else args.samples,
                  rounds_per_sample=0 if args.check_only else args.rounds)
    report["c_flags"] = (BF / "build/cvm/.installed").read_text().splitlines()
    report["c_driver"] = [os.getenv("CC", "cc"), os.getenv("CFLAGS", "-O2")]
    report["rust_flags"] = (BUILD / "signed-rust/.flags").read_text().splitlines()
    with tempfile.TemporaryDirectory() as directory:
        image = Path(directory) / "signed.words"
        subprocess.run([*PYTHON, HERE / "prepare.py", image], check=True)
        commands = {
            "c": [*PYTHON, BF / "signed/run.py", "--built", "--json", "--rounds"],
            "rust": [*PYTHON, HERE / "rust/run.py", "--rounds"],
            "blood": [blood, "signed", image],
        }
        report.update(measure(commands, report["samples"], report["rounds_per_sample"]))
    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
