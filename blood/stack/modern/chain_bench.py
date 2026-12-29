"""Unix process-to-exit benchmark of validated, continuous Blood execution.

The image must first pass chain_check.py. A fresh worker reads the whole
image and writes every receipt to a file on each pass. Check its output
after stopping the clock. Optionally interleave a previous worker.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
from statistics import median
import subprocess
import sys
import tempfile
from time import perf_counter_ns


def digest(data):
    return hashlib.sha256(data).hexdigest()


def sample(binary, image, receipt, width):
    command = [binary, "chain", image, "fast"]
    if width != 1:
        command.append(str(width))
    with tempfile.TemporaryFile() as output:
        start = perf_counter_ns()
        with subprocess.Popen(command, stdout=output) as proc:
            _, status, usage = os.wait4(proc.pid, 0)
            elapsed = perf_counter_ns() - start
            proc.returncode = os.waitstatus_to_exitcode(status)
            if proc.returncode:
                raise ValueError(f"{binary} exited {proc.returncode}")
        output.seek(0)
        encoded = output.read()
    lines = encoded.splitlines()
    rows = [tx for line in lines for tx in json.loads(line)]
    if (len(lines), len(rows)) != (receipt["blocks"], receipt["transactions"]):
        raise ValueError("unexpected number of blocks or transactions")
    if digest(json.dumps(rows, sort_keys=True).encode()) != receipt["outputs_sha256"]:
        raise ValueError("transaction outputs differ from verified replay")
    return dict(wall_ns=elapsed, peak_rss_kib=usage.ru_maxrss // (1024 if sys.platform == "darwin" else 1), output_bytes=len(encoded))


def run(args):
    if args.cpu is not None:
        os.sched_setaffinity(0, {args.cpu})
    verified = json.loads(args.verified.read_bytes())
    if (verified["image_sha256"] != digest(args.image.read_bytes())
            or verified["modes"] != ["ref", "fast"] or not verified["rejected_in_both"]):
        raise ValueError("run chain_check.py on this image first")
    workers = {"current": (args.blood, 1)}
    for width in sorted(set(args.workers) - {1}):
        if width not in verified.get("fast_workers", [1]):
            raise ValueError("validate every requested width with chain_check.py")
        workers[f"workers-{width}"] = (args.blood, width)
    if args.baseline:
        workers["baseline"] = (args.baseline, 1)
    report = dict(cpu=args.cpu, image_sha256=verified["image_sha256"],
                  outputs_sha256=verified["outputs_sha256"], blocks=verified["blocks"],
                  transactions=verified["transactions"], workers={})
    for name, (path, width) in workers.items():
        report["workers"][name] = dict(binary_sha256=digest(path.read_bytes()), width=width, samples=[])
    for i in range(args.runs):
        order = list(workers)
        start = (i // 2) % len(order)
        order = order[start:] + order[:start]
        for name in (order if i % 2 == 0 else reversed(order)):
            binary, width = workers[name]
            report["workers"][name]["samples"].append(sample(binary, args.image, verified, width))
    for name, data in report["workers"].items():
        for field in ("wall_ns", "peak_rss_kib"):
            data["median_" + field] = median(s[field] for s in data["samples"])
        print(f"{name} {data['median_wall_ns']/1e6:.2f} ms, {data['median_peak_rss_kib']/1024:.2f} MiB")
    return report


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("image", type=Path)
    p.add_argument("verified", type=Path, help="chain_check.py JSON report")
    p.add_argument("--blood", type=Path, default=Path("build/blood-vm"))
    p.add_argument("--baseline", type=Path)
    p.add_argument("--workers", type=int, nargs="+", choices=range(1, 9), default=[1])
    p.add_argument("--cpu", type=int, help="pin both workers to a Linux CPU")
    p.add_argument("--runs", type=int, default=6)
    p.add_argument("--json", type=Path, required=True)
    args = p.parse_args()
    if args.cpu is not None and max(args.workers) > 1:
        p.error("do not pin multiple workers to one CPU")
    if args.runs < 1 or (args.cpu is not None and (
            not hasattr(os, "sched_getaffinity") or args.cpu not in os.sched_getaffinity(0))):
        p.error("select at least one run and an allowed CPU")
    result = run(args)
    args.json.write_text(json.dumps(result, indent=2) + "\n")
