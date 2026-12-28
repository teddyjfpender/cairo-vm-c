"""Compare signed V3 execution on fresh ledgers with preloaded CASM classes.

Each peer prints one receipt per transaction and the final ledger before timing.
Use --corpus for longer blocks generated with build/sign-block. The default
batch covers a deploy, a transfer and a paid revert. The summary uses
the median within each process, then quartiles across processes. Speedups
use paired ratios and a 95% bootstrap interval for the median ratio.
Use --json to save all native timings and any counters reported by Blood.
"""

import argparse
import hashlib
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


def invoke(name, command, rounds, expected, transactions):
    raw = subprocess.check_output(command(str(rounds)), text=True, cwd=ROOT)
    rows = [json.loads(line) for line in raw.splitlines()]
    cut = transactions + 1
    if len(rows) != cut + rounds:
        raise ValueError(f"{name}: got {len(rows)} rows, expected {cut + rounds}")
    if expected is not None:
        for i, (got, want) in enumerate(zip(rows[:cut], expected, strict=True)):
            # Keep booleans distinct from integers and preserve event order.
            if json.dumps(got, sort_keys=True) != json.dumps(want, sort_keys=True):
                raise ValueError(f"{name}: receipt/ledger row {i}: {got} != {want}")
    for i, row in enumerate(rows[cut:], 1):
        if (type(row.get("round")) is not int or row["round"] != i
                or type(row.get("ns")) is not int or row["ns"] <= 0):
            raise ValueError(f"{name}: invalid timed batch {i}: {row}")
    return rows[:cut], rows[cut:]


def measure(commands, samples, rounds, transactions, check, native_pair=False):
    reference = None
    for name, command in commands.items():
        rows, _ = invoke(name, command, 0, reference, transactions)
        if reference is None:
            reference = rows
    for name, command in check.items():
        invoke(name, command, 0, reference, transactions)
    receipts = reference[:-1]
    if len({r["hash"] for r in receipts}) != transactions:
        raise ValueError("expected distinct transaction hashes")
    verified = dict(ledger=reference[-1], events=sum(len(r["events"]) for r in receipts),
                    reverts=sum(r["reverted"] for r in receipts),
                    sha256=hashlib.sha256(json.dumps(reference, sort_keys=True).encode()).hexdigest())
    if transactions <= 3:
        verified["receipts"] = receipts
    print(f"{transactions} receipts, ordered events, nonce and balances match.")
    if not samples:
        return dict(verified=verified, summary={}, runs=[])

    # Reverse and rotate in pairs. With three peers every six samples cover
    # all permutations. Keep each process together when resampling speedups.
    # The shorter two-peer control removes time spent between pairs on
    # the stock Rust runner. Always verify its result before timing.
    if native_pair:
        commands = {k: v for k, v in commands.items() if k != "rust"}
    order, runs = list(commands), []
    for i in range(samples):
        names = order if i % 2 == 0 else reversed(order)
        runs.append({n: invoke(n, commands[n], rounds, reference, transactions)[1] for n in names})
        if i % 2 and len(order) > 2:
            order = order[1:] + order[:1]

    times = {n: [statistics.median(r["ns"] for r in run[n]) for run in runs]
             for n in commands}
    summary = {}
    for name, ns in times.items():
        lo, mid, hi = statistics.quantiles(ns, n=4, method="inclusive")
        stats = dict(batch_ns_p25=lo, batch_ns_p50=mid, batch_ns_p75=hi,
                     tx_per_second=transactions * 1e9 / mid)
        for peer in ("c", "rust"):
            if peer not in times:
                continue
            ratios = [x / y for x, y in zip(times[peer], ns, strict=True)]
            stats[f"speedup_over_{peer}"] = statistics.median(ratios)
            stats[f"speedup_over_{peer}_ci95"] = interval(ratios)
        summary[name] = stats
        print(f"{name:6} {mid / 1e6:8.3f} ms/batch  {stats['tx_per_second']:8.1f} tx/s  "
              f"{stats['speedup_over_c']:.3f}x C" +
              (f"  {stats['speedup_over_rust']:.3f}x Rust" if "rust" in times else ""))
    return dict(verified=verified, summary=summary, runs=runs)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--samples", type=int, default=12, help="paired process groups")
    p.add_argument("--rounds", type=int, default=5, help="fresh timed batches per process")
    p.add_argument("--cpu", type=int, help="pin all peers to this logical CPU on Linux")
    p.add_argument("--corpus", type=Path, help="input words from build/sign-block")
    p.add_argument("--check-only", action="store_true")
    p.add_argument("--native-pair", action="store_true",
                   help="time C and Blood in alternating order after checking all three peers")
    p.add_argument("--json", type=Path)
    args = p.parse_args()
    if args.samples < 2 or not 1 <= args.rounds <= 10000:
        p.error("use at least two samples and 1..10000 rounds")
    if args.cpu is not None:
        if not hasattr(os, "sched_getaffinity") or args.cpu not in os.sched_getaffinity(0):
            p.error("choose an allowed CPU on Linux")
        os.sched_setaffinity(0, {args.cpu})

    blood = BUILD / "blood-vm"
    count = 3
    rust, flags = "signed-blockifier", "signed-rust"
    if args.corpus:
        corpus = args.corpus.resolve()
        with corpus.open() as f:
            count = int(f.readline(), 16)
        if not 3 <= count <= 10000:
            p.error("corpus must contain 3..10000 transactions")
        rust, flags = "block-peer", "block-rust"
    artifacts = [blood, BUILD / rust, BF / "build/libblockifier.a",
                 BF / "build/cvm/lib/libcvm.a"]
    for path in artifacts:
        if not path.is_file():
            p.error(f"missing build artifact {path}")
    report = environment(args.cpu, artifacts)
    report.update(chain="BF_SIGNED_TEST", protocol="0.14.4", transactions_per_batch=count,
                  samples=0 if args.check_only else args.samples,
                  rounds_per_sample=0 if args.check_only else args.rounds)
    report["native_pair"] = args.native_pair
    report["blood_cpu"] = os.getenv("BLOOD_CPU", "toolchain default")
    report["c_flags"] = (BF / "build/cvm/.installed").read_text().splitlines()
    report["c_driver"] = [os.getenv("CC", "cc"), os.getenv("CFLAGS", "-O2")]
    report["rust_flags"] = (BUILD / flags / ".flags").read_text().splitlines()
    with tempfile.TemporaryDirectory() as directory:
        image = Path(directory) / "signed.words"
        subprocess.run([*PYTHON, HERE / "prepare.py", image], check=True)
        if args.corpus:
            report["corpus_sha256"] = hashlib.sha256(corpus.read_bytes()).hexdigest()
            commands = {
                "c": lambda n: [*PYTHON, HERE / "c/run.py", "--corpus", corpus, "--rounds", n],
                "rust": lambda n: [*PYTHON, HERE / "rust/block.py", corpus, n],
                "blood": lambda n: [blood, "signed", image, n, "fast", corpus],
            }
        else:
            commands = {
                "c": lambda n: [*PYTHON, BF / "signed/run.py", "--built", "--json", "--rounds", n],
                "rust": lambda n: [*PYTHON, HERE / "rust/run.py", "--rounds", n],
                "blood": lambda n: [blood, "signed", image, n],
            }
        extra = [corpus] if args.corpus else []
        checks = {mode: (lambda n, m=mode: [blood, "signed-check", image, n, m, *extra])
                  for mode in ("fast", "ref")}
        report.update(measure(commands, report["samples"], report["rounds_per_sample"], count, checks, args.native_pair))
    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
