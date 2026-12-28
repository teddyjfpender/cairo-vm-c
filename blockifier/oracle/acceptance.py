"""Score both execution libraries in fresh, authenticated paired processes.

No block results are reused across traversals. A failed comparison aborts the
experiment. Exit 1 after printing the evidence if any median ratio misses the
requested target. This gate concerns execution only, not full node latency.
"""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import platform
from statistics import median
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = "0x79aa40da8f9137d1225175322016328723d5b3dae2b584b9c107c491f45777c"


def require(condition, detail):
    if not condition:
        raise ValueError(detail)


def identity(path):
    return {name: sha256((path / name).read_bytes()).hexdigest()
            for name in ("window_rust", "fees", "bridge")}


def check_window(row, fork, width):
    require((row["first"], row["last"], row["classes"], row["root"]) ==
            (20061000, 20061099, 75, ROOT), "wrong archive")
    require((row["SUCCEEDED"], row["REVERTED"], row["events"]) == (279, 95, 1525),
            "incomplete outputs")
    require(row["chained_os"] is fork and row["workers"] == row["rust_workers"] == width,
            "wrong engine profile")
    require(row["migration_checked"] is (width == 1) and
            ("additional_rust_reads" in row) == (width > 1), "missing read or migration check")
    require("captures" not in row and "capture_verification_only" not in row and
            "full_receipts" not in row and "full_execution_only" not in row and
            "capture_summary" not in row, "non-compact run")
    for key in ("candidate_ns", "rust_ns"):
        require(len(row[key]) == 1 and type(row[key][0]) is int and row[key][0] > 0,
                "expected one fresh traversal")
    return row["candidate_ns"][0], row["rust_ns"][0]


def collect(args):
    bins = {"public": args.public, "perseverance": args.perseverance}
    before = {target: identity(path) for target, path in bins.items()}
    require(before["public"]["window_rust"] != before["perseverance"]["window_rust"],
            "provide separate public and fork builds")
    observations = {}
    samples = {}
    affinity = sorted(os.sched_getaffinity(0))
    require(len(affinity) >= 4, "run with at least four allowed CPUs")
    for trial in range(args.trials):
        for target in list(bins)[::(-1 if trial % 2 else 1)]:
            fork = target == "perseverance"
            path = bins[target]
            flags = ["--chained-os"] if fork else []
            if args.stream_classes:
                flags.append("--stream-classes")
            for width in (1, 4):
                os.sched_setaffinity(0, affinity[:width])
                try:
                    result = subprocess.check_output([
                        sys.executable, "-B", HERE / "window.py", args.oracle, path / "fees",
                        path / "window_rust", "--pair", "--workers", str(width),
                        "--rust-workers", str(width),
                        "--check-migration" if width == 1 else "--audit-reads", *flags])
                finally:
                    os.sched_setaffinity(0, affinity)
                row = json.loads(result)
                key = f"{target}-{width}"
                samples.setdefault(key, []).append(check_window(row, fork, width))
                observations.setdefault(key, []).append(row)
                print(f"Verified {key} traversal {trial+1}", file=sys.stderr, flush=True)
    for target, path in bins.items():
        flags = ["--chained-os"] if target == "perseverance" else []
        row = json.loads(subprocess.check_output([
            sys.executable, "-B", HERE / "signed_candidate.py", path / "bridge", *flags,
            "--cpu", str(affinity[0]), "--counts", "128", "--rounds", "7"]))
        case, = row["cases"]
        require((case["count"], case["paid_reverts"]) == (128, 32), "signed payload")
        key = target + "-signed"
        times = case["samples_ns"]
        samples[key] = list(zip(times["c"], times["rust"], strict=True))
        require(len(samples[key]) == 7, "missing signed round")
        observations[key] = row
    require(before == {t: identity(p) for t, p in bins.items()}, "executable changed")
    summary = {}
    for key, pairs in samples.items():
        c, rust = zip(*pairs, strict=True)
        ratio = median(rust) / median(c)
        summary[key] = dict(c_ms=median(c)/1e6, rust_ms=median(rust)/1e6,
                            speedup=ratio, above_target=ratio > args.target)
    return dict(machine=platform.machine(), cpus=affinity[:4], trials=args.trials,
                target=args.target, sha256=before, summary=summary, observations=observations)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("oracle", "public", "perseverance"):
        parser.add_argument(name, type=lambda s: Path(s).resolve(strict=True))
    parser.add_argument("--stream-classes", action="store_true",
                        help="stream classes on replay (requires matching window_rust)")
    parser.add_argument("--trials", type=int, default=3)
    parser.add_argument("--target", type=float, default=10)
    args = parser.parse_args()
    if args.trials < 1 or not 0 < args.target < float("inf"):
        parser.error("use positive trials and a finite positive target")
    report = collect(args)
    print(json.dumps(report, indent=2))
    return int(not all(r["above_target"] for r in report["summary"].values()))


if __name__ == "__main__":
    raise SystemExit(main())
