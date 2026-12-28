"""Check the Blood and C Cairo loops against Python, then time fresh processes.

Build the C drivers with 'make drivers' and the Blood executable in build/blood-vm.
Run 'python3 -B blood/bench.py --check-only' for just the exact memory checks.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
from random import Random
import statistics
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
sys.path.insert(0, str(ROOT / "bench"))
import compare  # Reuse the bigint model, driver protocol and wait4 accounting.


def check(kind, arms):
    # Cross the 65-step loop boundary and exercise both shallow and deep returns.
    probes = ([4, 12, 20, 28, 68, 132, 1028, 4100] if kind == "recur"
              else [1, 63, 64, 65, 66, 130, 1025, 4097])
    for steps in probes:
        state = compare.expected(kind, steps)
        cells = list(compare.recurrence_cells((steps - 4) // 8) if kind == "recur"
                     else compare.arithmetic_cells(kind, state[3]))
        for name, (binary, mode) in arms.items():
            observed = compare.run(binary, mode, kind, steps, state, dump=True)
            for i, (x, y) in enumerate(zip(cells, observed, strict=True)):
                if x != y:
                    raise RuntimeError(f"{name} {kind} {steps}: at 1:{i} expected {x:#x}, got {y:#x}")
    print(f"{kind}: {len(probes)} exact segment checks passed for each of {len(arms)} engines")
    return probes


def interval(ratios):
    """Percentile bootstrap of paired medians. Keep both members of a pair together."""
    rng = Random(47)
    estimates = sorted(statistics.median(rng.choices(ratios, k=len(ratios))) for _ in range(10_000))
    return [estimates[249], estimates[9749]]


def measure(kind, arms, steps, count):
    state = compare.expected(kind, steps)
    for binary, mode in arms.values():
        compare.run(binary, mode, kind, steps, state)  # Untimed warm-up.
    samples = []
    order = list(arms)
    for i in range(count):
        # Reverse every other round and rotate each pair. Preserve order in JSON.
        names = order if i % 2 == 0 else reversed(order)
        samples.append({name: compare.run(*arms[name], kind, steps, state) for name in names})
        if i % 2:
            order = order[1:] + order[:1]
    summary = {}
    print(f"{kind}: {steps} steps, {count} rounds")
    for name in arms:
        times = [row[name]["ns"] / steps for row in samples]
        q1, p50, q3 = statistics.quantiles(times, n=4, method="inclusive")
        ratios = [row["c-fast"]["ns"] / row[name]["ns"] for row in samples]
        speed = statistics.median(ratios)
        bounds = interval(ratios)
        process = statistics.median(row[name]["process_ns"] for row in samples)
        cpu = statistics.median(row[name]["process_cpu_ns"] for row in samples)
        rss = statistics.median(row[name]["rss_kib"] for row in samples)
        summary[name] = {
            "ns_per_step": {"p25": q1, "p50": p50, "p75": q3},
            "median_paired_speedup_over_c_fast": speed,
            "paired_speedup_bootstrap_95": bounds,
            "median_process_ns": process,
            "median_process_cpu_ns": cpu,
            "median_peak_rss_kib": rss,
        }
        print(f"  {name:10} {p50:8.2f} ns/step [{q1:.2f}, {q3:.2f}]  "
              f"{speed:6.3f}x C fast throughput [{bounds[0]:.3f}, {bounds[1]:.3f}]  "
              f"{process / 1e6:7.2f} ms process ({cpu / 1e6:.2f} ms CPU)  "
              f"{rss / 1024:5.1f} MiB peak RSS")
    return {"steps_pc_segment_pc_offset_ap_fp_checksum": state, "summary": summary, "samples": samples}


def environment(cpu, binaries):
    versions = {}
    for tool in ("blood", "clang", "cc"):
        try:
            versions[tool] = subprocess.check_output([tool, "--version"], text=True).splitlines()[0]
        except (OSError, subprocess.CalledProcessError):
            pass  # Prebuilt drivers can run without an installed toolchain.
    cpuinfo = Path("/proc/cpuinfo")
    model = platform.processor()
    if cpuinfo.exists():
        model = next((s.split(":", 1)[1].strip() for s in cpuinfo.read_text().splitlines()
                      if s.startswith("model name")), model)
    flags = BUILD / ".flags"
    hashes = {}
    for path in binaries:
        with path.open("rb") as binary:
            hashes[path.name] = hashlib.file_digest(binary, "sha256").hexdigest()
    return {
        "machine": platform.machine(), "system": platform.system(), "cpu": cpu, "model": model,
        "tools_on_path": versions, "c_flags": flags.read_text().splitlines() if flags.exists() else None,
        "binary_sha256": hashes,
    }


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--steps", type=int, default=500_000, help="recur rounds down to 8*n + 4")
    p.add_argument("--samples", type=int, default=10)
    p.add_argument("--workload", nargs="+", choices=compare.KINDS, default=compare.KINDS)
    p.add_argument("--blood", nargs="+", choices=("fast", "ref"), default=["fast"])
    p.add_argument("--cpu", type=int, help="pin all processes to this logical CPU on Linux")
    p.add_argument("--check-only", action="store_true")
    p.add_argument("--json", type=Path)
    args = p.parse_args()
    if not 4 <= args.steps <= 10_000_000 or args.samples < 2:
        p.error("use 4..10000000 steps and at least two samples")
    if args.cpu is not None:
        if not hasattr(os, "sched_getaffinity") or args.cpu not in os.sched_getaffinity(0):
            p.error("choose an allowed CPU on Linux")
        os.sched_setaffinity(0, {args.cpu})
    groups = {}
    for kind in args.workload:
        driver = BUILD / ("real" if kind == "recur" else "speed")
        groups[kind] = {f"c-{mode}": (driver, mode) for mode in ("fast", "ref", "aot")}
        groups[kind].update({f"blood-{mode}": (BUILD / "blood-vm", mode) for mode in args.blood})
    binaries = sorted({path for arms in groups.values() for path, _ in arms.values()})
    for path in binaries:
        if not os.access(path, os.X_OK):
            p.error(f"missing executable {path}")
    report = environment(args.cpu, binaries)
    report["engines"] = list(next(iter(groups.values())))
    report["exact_cell_check_steps"] = {kind: check(kind, arms) for kind, arms in groups.items()}
    report["workloads"] = {}
    if not args.check_only:
        for kind, arms in groups.items():
            steps = args.steps if kind != "recur" else (args.steps - 4) // 8 * 8 + 4
            report["workloads"][kind] = measure(kind, arms, steps, args.samples)
    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
