"""Time the full producer boundary. Keep compact results in acceptance.py."""
import argparse
import gzip
from hashlib import sha256
import json
import os
from pathlib import Path
import platform
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory

from acceptance import HERE, ROOT, require

PARTS = ("execution_witness_ns", "retain_ns", "encode_ns", "total_ns")


def validate(row, transactions, reverted, rust_first, audit=False):
    require(row["rust_first"] is rust_first, "unexpected pair order")
    for key, n in (("transactions", transactions), ("paid_reverts", reverted)):
        require(type(row[key]) is int and row[key] == n, ("wrong coverage", key))
    extra = row["additional_rust_capture_reads"]
    require(len(extra) == 4 and all(type(n) is int and n >= 0 for n in extra), "bad read audit")
    require(audit or not any(extra), "serial witness mismatch")
    for arm in ("c", "rust"):
        cells = row[arm]
        require(all(type(cells[k]) is int and cells[k] > 0 for k in (*PARTS, "bytes")), "bad clock")
        require(cells["total_ns"] == sum(cells[k] for k in PARTS[:-1]), "bad phase sum")
        require(cells["bytes"] > 40, "empty wire body")
    if not any(extra):
        require(row["rust"]["bytes"] == row["c"]["bytes"], "capture size mismatch")


def summarize(trials):
    """Median of per-traversal sums. Never add separate phase medians."""
    require(trials and all(trials), "empty experiment")
    exact = not any(any(r["additional_rust_capture_reads"]) for trial in trials for r in trial)
    out = dict(exact_witness=exact, trials=len(trials))
    for arm in ("c", "rust"):
        totals = {k: [sum(r[arm][k] for r in trial) for trial in trials] for k in PARTS}
        out[arm] = dict(median_ms={k[:-3]: median(v) / 1e6 for k, v in totals.items()},
                        total_ns=totals["total_ns"],
                        summed_bytes=[sum(r[arm]["bytes"] for r in trial) for trial in trials])
    if exact:
        out["full_speedup"] = median(out["rust"]["total_ns"]) / median(out["c"]["total_ns"])
        out["execution_witness_speedup"] = (out["rust"]["median_ms"]["execution_witness"] /
                                            out["c"]["median_ms"]["execution_witness"])
    else:
        out["unscored"] = "authenticated speculative reads changed the capture"
    return out


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def signed(binary, flags, rounds, owned=False):
    with TemporaryDirectory() as tmp:
        paths = []
        for name in ("account", "token"):
            path = Path(tmp) / (name + ".casm.json")
            path.write_bytes(gzip.decompress((HERE.parent / "signed" / (path.name + ".gz")).read_bytes()))
            paths.append(path)
        command = [binary, "--signed-full", *paths, "128", str(rounds), *flags]
        if owned:
            command.append("--owned-receipts")
        pairs = [json.loads(line) for line in subprocess.check_output(command, text=True).splitlines()]
        require(len(pairs) == rounds, "missing signed rounds")
        order = [pair["capture_first"] for pair in pairs]
        require(all(first is (i % 4 >= 2) for i, first in enumerate(order, 1)), "wrong profile order")
        execution = [pair["execution_only"] for pair in pairs]
        for i, row in enumerate(execution):
            require(row["rust_first"] is (i % 2 == 0) and
                    (row["transactions"], row["paid_reverts"]) == (128, 32), "wrong signed execution")
            require(all(type(row[k]) is int and row[k] > 0 for k in ("c_ns", "rust_ns")),
                    "invalid execution clock")
        c = median(r["c_ns"] for r in execution)
        rust = median(r["rust_ns"] for r in execution)
        execution_only = dict(samples=execution, c_ms=c / 1e6, rust_ms=rust / 1e6, speedup=rust / c)
        rows = [pair["capture"] for pair in pairs]
        for i, row in enumerate(rows):
            require(row.get("owned") is owned, "wrong signed retention policy")
            validate(row, 128, 32, i % 2 == 0)
        return dict(classes={p.name: digest(p) for p in paths}, execution_only=execution_only, samples=rows,
                    capture_first=order, summary=summarize([[row] for row in rows]))


def windows(args, width, flags, execution=False):
    reports, trials = [], []
    for _ in range(args.trials):
        mode = "--full-execution-only" if execution else "--full-receipts"
        command = [sys.executable, "-B", HERE / "window.py", args.oracle, args.bin / "fees",
                   args.bin / "window_rust", "--pair", "--stream-classes", mode, *flags,
                   "--workers", str(width), "--rust-workers", str(width),
                   "--check-migration" if width == 1 else "--audit-reads"]
        if args.owned_receipts and not execution:
            command.append("--owned-receipts")
        row = json.loads(subprocess.check_output(command))
        require((row["root"], row["SUCCEEDED"], row["REVERTED"], row["events"], row["classes"]) ==
                (ROOT, 279, 95, 1525, 75), "incomplete window")
        require(row["rust_workers"] == row["workers"] == width and
                row["chained_os"] is args.chained_os and row["migration_checked"] is (width == 1) and
                ("additional_rust_reads" in row) == (width > 1), "worker or audit mismatch")
        if execution:
            require(row["full_execution_only"] is True and "capture_summary" not in row,
                    "expected execution only")
            for engine, name in (("rust", "rust_ns"), ("c", "candidate_ns")):
                blocks = row["full_blocks_ns"][engine]
                require(len(blocks) == 100 and all(
                    len(v) == 1 and type(v[0]) is int and v[0] > 0 for v in blocks), "bad blocks")
                require([sum(v[0] for v in blocks)] == row[name], "wrong execution sum")
            reports.append(row)
            continue
        blocks = row["full_receipts"]
        require([b["height"] for b in blocks] == list(range(20061000, 20061100)), "wrong heights")
        require(all(len(b["samples"]) == 1 for b in blocks), "expected a fresh traversal")
        trial = [b["samples"][0] for b in blocks]
        require(all(r.get("owned") is args.owned_receipts for r in trial), "wrong retention policy")
        require(sum(r["transactions"] for r in trial) == 374 and
                sum(r["paid_reverts"] for r in trial) == 95, "receipt coverage")
        reports.append(row)
        trials.append(trial)
    if execution:
        c = median(row["candidate_ns"][0] for row in reports)
        rust = median(row["rust_ns"][0] for row in reports)
        return dict(summary=dict(c_ms=c / 1e6, rust_ms=rust / 1e6, speedup=rust / c), reports=reports)
    return dict(summary=summarize(trials), reports=reports)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("bin", type=Path, help="directory containing window_rust and (for replay) fees")
    p.add_argument("--oracle", type=Path, help="also verify and time the authenticated mainnet window")
    p.add_argument("--chained-os", action="store_true", help="Perseverance pricing")
    p.add_argument("--owned-receipts", action="store_true",
                   help="both engines transfer native records into the capture instead of copying them")
    p.add_argument("--serial-cpu", type=int, help="pin signed and single-worker trials within the allowed set")
    p.add_argument("--workers", nargs="+", type=int, default=[1, 4])
    p.add_argument("--trials", type=int, default=3)
    p.add_argument("--rounds", type=int, default=7, help="signed rounds after one checked warm-up")
    args = p.parse_args()
    args.bin = args.bin.resolve(strict=True)
    affinity = sorted(os.sched_getaffinity(0))
    if args.serial_cpu is not None and args.serial_cpu not in affinity:
        p.error("serial CPU must be in the allowed set")
    serial = affinity[:1] if args.serial_cpu is None else [args.serial_cpu]
    if not (1 <= args.trials <= 1000 and 1 <= args.rounds <= 1000):
        p.error("trials and rounds must be between 1 and 1000")
    if args.oracle and any(n < 1 or n > min(len(affinity), 64) for n in args.workers):
        p.error("worker count exceeds available CPUs or worker limits")
    os.environ.pop("BF_TEST_UNDEPLOYED", None)
    files = ["window_rust"] + (["fees"] if args.oracle else [])
    hashes = {name: digest(args.bin / name) for name in files}
    report = dict(machine=platform.machine(), owned_receipts=args.owned_receipts, chained_os=args.chained_os, sha256=hashes,
                  cpus=affinity[:max(args.workers) if args.oracle else 1])
    flags = ["--chained-os"] if args.chained_os else []
    try:
        report["serial_cpu"] = serial[0]
        os.sched_setaffinity(0, serial)
        report["signed"] = signed(args.bin / "window_rust", flags, args.rounds, args.owned_receipts)
        if args.oracle:
            for width in args.workers:
                os.sched_setaffinity(0, serial if width == 1 else affinity[:width])
                report[f"execution_{width}"] = windows(args, width, flags, execution=True)
                report[f"capture_{width}"] = windows(args, width, flags)
    finally:
        os.sched_setaffinity(0, affinity)
    require(hashes == {name: digest(args.bin / name) for name in files}, "binary changed")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
