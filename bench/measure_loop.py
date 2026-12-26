"""Run a balanced before/after comparison with the existing live drivers.

Trusted builds and workloads only. Each child owns its Rust peer and runs
the receipt, root and negative controls in its historical harness. Nothing
is built, trained or instrumented here. Every measurement goes into a
fresh directory and every batch must pass the report round trip.
"""
import argparse
from datetime import datetime, timezone
from hashlib import sha256
import os
from pathlib import Path
import re
import subprocess
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import loop_report as report


def file_hash(file):
    return sha256(file.read_bytes()).hexdigest()


def sample(args, label, root, kind, native=False):
    if kind == "window":
        script = "window.py"
        specific = [args.fixtures, "--oracle", args.oracle]
        count = args.window_pairs
    else:
        script = "signed_swaps.py"
        specific = [args.artifacts, args.openzeppelin, args.account]
        count = args.swap_pairs
    raw = args.output / f"{label}-{kind}.json"
    command = [sys.executable, "-IB", root / "bench/contracts" / script, *specific,
               "--cpu", str(args.cpu), "--samples", str(count), "--constants", args.constants,
               "--live", args.live, "--json", raw]
    if native:
        command.append("--native-clock")
    print(datetime.now(timezone.utc).isoformat(), raw.name, flush=True)
    with raw.with_suffix(".log").open("xb") as log:
        subprocess.run(command, cwd=root, stdout=log, stderr=subprocess.STDOUT, check=True)
    report.require(len(report.load(raw)["samples"]) == count, "incomplete batch")
    return raw


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("before", "after", "output", "fixtures", "oracle", "constants", "live",
                 "artifacts", "openzeppelin", "account"):
        p.add_argument("--" + name, required=True, type=lambda s: Path(s).resolve())
    p.add_argument("--commit", required=True, help="full SHA of the candidate build")
    p.add_argument("--cpu", type=int, required=True)
    p.add_argument("--window-pairs", type=int, default=4, help="per batch, two batches per revision")
    p.add_argument("--swap-pairs", type=int, default=12, help="per batch, two batches per revision")
    p.add_argument("--native", action="store_true", help="also time a separate diagnostic batch")
    args = p.parse_args()
    if args.cpu not in os.sched_getaffinity(0):
        p.error("choose an allowed CPU")
    if not re.fullmatch("[0-9a-f]{40}", args.commit) or args.commit == report.BASE:
        p.error("supply the candidate commit")
    if not (4 <= args.window_pairs <= 100 and 6 <= args.swap_pairs <= 100
            and not args.window_pairs % 2 and not args.swap_pairs % 2):
        p.error("use even batch sizes (4–100 windows and 6–100 signed batches)")
    refs = report.references()
    w = refs["window"]
    report.require(file_hash(args.live) == w["rust_sha256"], "unexpected Perseverance executable")
    before, after = [file_hash(root / "build/libcvm.so") for root in (args.before, args.after)]
    report.require(before == w["c_sha256"] and after != before, "wrong baseline or same builds")
    for root in (args.before, args.after):
        report.require((root / "build/.flags").read_text().splitlines() == w["c_flags"],
                       "compiler flag mismatch")
        report.require(file_hash(root / "build/window-meter.so") == w["meter_sha256"],
                       "unexpected hole meter")
    if args.native and not (args.after / "build/window-clock.so").is_file():
        p.error("build the candidate window-clock.so first")
    args.output.mkdir()
    command = [sys.executable, "-IB", HERE / "loop_report.py", "--pack", args.commit]
    for index, order in enumerate((("before", "after"), ("after", "before")), 1):
        paths = {}
        for label in order:
            pair = [sample(args, f"{label}-{index}", getattr(args, label), k)
                    for k in ("window", "signed")]
            revision = report.BASE if label == "before" else args.commit
            row = report.pack(revision, pair, args.cpu, refs)
            report.require(row["library"] == (before if label == "before" else after),
                           "build changed during measurement")
            paths[label] = pair
        if index > 1:
            command.append("--batch")
        command.extend(paths["before"] + paths["after"])
    if args.native:
        command.append("--native")
        command.extend(sample(args, "native", args.after, k, native=True)
                       for k in ("window", "signed"))
    command.extend(["--report", args.output / "loop.json"])
    subprocess.run(command, check=True)


if __name__ == "__main__":
    main()
