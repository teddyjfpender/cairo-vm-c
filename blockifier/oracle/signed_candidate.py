"""Compare signed V3 payloads through the typed Rust adapter and TransactionExecutor."""
import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import platform
from statistics import median
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent


def run(args, paths, count):
    command = [args.bridge, *paths, "--signed", str(count), str(args.rounds)]
    if args.use_rust_costs:
        command.append("--use-rust-costs")
    if args.chained_os:
        command.append("--chained-os")
    rows = subprocess.check_output(command, text=True).splitlines()
    if len(rows) != args.rounds + 1 or not rows[-1].startswith("Typed V3 candidate matched"):
        raise ValueError("incomplete bridge comparison")
    samples = {"c": [], "rust": []}
    for i, line in enumerate(rows[:-1]):
        tag, round_index, c, rs = line.split()
        if tag != "round" or int(round_index) != i or min(int(c), int(rs)) <= 0:
            raise ValueError("invalid measurement")
        samples["c"].append(int(c))
        samples["rust"].append(int(rs))
    times = {k: median(v) for k, v in samples.items()}
    return {"count": count, "paid_reverts": count // 4,
            "samples_ns": samples, "median_ns": times, "speedup": times["rust"] / times["c"]}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("bridge", type=lambda x: Path(x).resolve(strict=True))
    p.add_argument("--cpu", type=int)
    p.add_argument("--counts", nargs="+", type=int, default=[4, 32, 128])
    p.add_argument("--rounds", type=int, default=10)
    pricing = p.add_mutually_exclusive_group()
    pricing.add_argument("--use-rust-costs", action="store_true")
    pricing.add_argument("--chained-os", action="store_true")
    args = p.parse_args()
    if not 1 <= args.rounds <= 1000 or not all(4 <= n <= 128 for n in args.counts):
        p.error("invalid transaction count or round count")
    if args.cpu is not None:
        os.sched_setaffinity(0, {args.cpu})
    os.environ.pop("BF_TEST_UNDEPLOYED", None)
    report = {"host": platform.machine(), "cpu": args.cpu, "rounds": args.rounds,
              "rust_class_steps": args.use_rust_costs, "chained_os": args.chained_os,
              "bridge_sha256": hashlib.sha256(args.bridge.read_bytes()).hexdigest()}
    with tempfile.TemporaryDirectory() as tmp:
        paths = []
        for name in ("account", "token"):
            path = Path(tmp) / (name + ".casm.json")
            path.write_bytes(gzip.decompress((HERE.parent / "signed" / (path.name + ".gz")).read_bytes()))
            report[name + "_sha256"] = hashlib.sha256(path.read_bytes()).hexdigest()
            paths.append(path)
        report["cases"] = [run(args, paths, n) for n in args.counts]
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
