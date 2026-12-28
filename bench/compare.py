#!/usr/bin/env python3
"""Compare Cairo instruction execution on a single host. No contracts or hints.

Example, from cairo-vm-c:
    cargo build --release --locked --manifest-path bench/rust/Cargo.toml
    python3 bench/compare.py --engine ref fast --steps 500000 --samples 9
"""

import argparse
import hashlib
import json
import os
import platform
import statistics
import sys
import tempfile
from pathlib import Path
from time import perf_counter_ns

ROOT = Path(__file__).resolve().parents[1]
PRIME = (1 << 251) + 17 * (1 << 192) + 1
MASK = (1 << 64) - 1
KINDS = ("sum", "fib", "mul", "recur")


def recurrence_cells(rounds):
    """Execution stack of real.cairo. Pointers use a tag outside the field."""
    def ptr(seg, offset):
        return (MASK << 192) | (offset << 64) | seg
    x, y = 2, 3
    yield from [rounds, x, y, ptr(1, 0), ptr(0, 14)]
    for i in range(rounds):
        square = x * x % PRIME
        x, y = y, (square + y) % PRIME
        yield from [square, y, rounds-i-1, x, y, ptr(1, 5+7*i), ptr(0, 13)]
    yield from [x, y]


def arithmetic_cells(kind, ap):
    x, y = 2, 3
    for _ in range(ap):
        yield x
        if kind == "sum":
            x, y = y, y + 1
        elif kind == "fib":
            x, y = y, (x + y) % PRIME
        elif kind == "mul":
            x, y = y, (x * y) % PRIME
        else:
            raise ValueError(kind)


def expected(kind, steps):
    """Integer model. Arithmetic loops include a jump every 65th step."""
    if kind == "recur":
        if steps < 4 or (steps - 4) % 8:
            raise ValueError("recurrence requires 8*n + 4 steps")
        rounds = (steps - 4) // 8
        pc, ap, fp = 14, 7 * (rounds + 1), 0
        cells = recurrence_cells(rounds)
    else:
        ap = 2 + steps - steps // 65
        pc = steps % 65 * (2 if kind == "sum" else 1)
        fp = 2
        cells = arithmetic_cells(kind, ap)
    digest = 14695981039346656037
    for x in cells:
        for shift in (0, 64, 128, 192):
            digest = ((digest ^ ((x >> shift) & MASK)) * 1099511628211) & MASK
    return steps, 0, pc, ap, fp, digest


def run(binary, engine, kind, steps, state, dump=False):
    cmd = [str(binary), kind, str(steps)]
    if engine != "rust":
        cmd.append(engine)
    env = os.environ.copy()
    env.pop("CVM_BENCH_DUMP", None)
    env["CVM_REAL_WORDS"] = str(ROOT / "bench/real.words")
    if dump:
        env["CVM_BENCH_DUMP"] = "1"
    # Use a file so a full correctness dump cannot fill a pipe while waiting.
    with tempfile.TemporaryFile() as stream:
        started = perf_counter_ns()
        pid = os.posix_spawn(cmd[0], cmd, env, file_actions=[
            (os.POSIX_SPAWN_DUP2, stream.fileno(), 1)
        ])
        _, status, usage = os.wait4(pid, 0)
        wall_ns = perf_counter_ns() - started
        if status:
            raise RuntimeError(f"{cmd} exited with status {os.waitstatus_to_exitcode(status)}")
        stream.seek(0)
        fields = tuple(map(int, stream.readline().split()))
        if len(fields) != 7 or fields[1:] != state or fields[0] < 0:
            raise RuntimeError(f"{cmd}: expected [time, {state}], observed {fields}")
        if dump:
            cells = [int(line, 16) for line in stream]
            if len(cells) != state[3] or any(not 0 <= x <= (1 << 256) - 1 for x in cells):
                raise RuntimeError(f"{cmd}: malformed dump ({len(cells)} cells)")
            return cells
        if stream.read(1) or not fields[0]:
            raise RuntimeError(f"{cmd}: unexpected output or clock resolution too coarse")
    rss_kib = usage.ru_maxrss
    if sys.platform == "darwin":
        rss_kib /= 1024
    return {"ns": fields[0], "process_ns": wall_ns,
            "process_cpu_ns": round((usage.ru_utime + usage.ru_stime) * 1e9),
            "rss_kib": rss_kib}


def check(kind, arms, n):
    state = expected(kind, n)
    reference = run(arms["rust"], "rust", kind, n, state, dump=True)
    for engine, binary in arms.items():
        if engine == "rust":
            continue
        observed = run(binary, engine, kind, n, state, dump=True)
        for i, (x, y) in enumerate(zip(reference, observed)):
            if x != y:
                raise RuntimeError(f"{engine} {kind} {n}: at 1:{i} Rust={x:#x}, C={y:#x}")


def measure(kind, arms, steps, count):
    state = expected(kind, steps)
    for engine, binary in arms.items():
        run(binary, engine, kind, steps, state)
    samples = []
    order = list(arms)
    for i in range(count):
        # Rotate the first process. Each sample contains one run of every engine.
        samples.append({arm: run(arms[arm], arm, kind, steps, state) for arm in order})
        order = order[1:] + order[:1]
    summary = {}
    for engine in arms:
        times = [row[engine]["ns"] / steps for row in samples]
        ratios = [row["rust"]["ns"] / row[engine]["ns"] for row in samples]
        summary[engine] = {
            "median_ns_per_step": statistics.median(times),
            "min_ns_per_step": min(times),
            "max_ns_per_step": max(times),
            "median_paired_speedup": statistics.median(ratios),
            "median_process_ns": statistics.median(row[engine]["process_ns"] for row in samples),
            "median_process_cpu_ns": statistics.median(row[engine]["process_cpu_ns"] for row in samples),
            "median_peak_rss_kib": statistics.median(row[engine]["rss_kib"] for row in samples),
        }
        print(f"{kind:5} {engine:6} {statistics.median(times):8.2f} ns/step "
              f"[{min(times):.2f}, {max(times):.2f}] "
              f"{statistics.median(ratios):6.2f}x versus Rust "
              f"{summary[engine]['median_peak_rss_kib'] / 1024:6.1f} MiB peak RSS")
    return {"steps_pc_segment_pc_offset_ap_fp_checksum": state, "summary": summary, "samples": samples}


def main():
    target = Path(os.environ.get("CARGO_TARGET_DIR", ROOT / "bench/rust/target"))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rust", type=Path, default=target / "release/cvm-rust-baseline")
    parser.add_argument("--c", type=Path, default=ROOT / "build/speed")
    parser.add_argument("--real", type=Path, default=ROOT / "build/real")
    parser.add_argument("--engine", choices=["ref", "fast", "aot", "compact"], nargs="+", default=["ref", "fast"])
    parser.add_argument("--workload", choices=KINDS, nargs="+", default=KINDS)
    parser.add_argument("--steps", type=int, default=500_000)
    parser.add_argument("--samples", type=int, default=9)
    parser.add_argument("--check-only", action="store_true")
    parser.add_argument("--json", type=Path)
    parser.add_argument("--cpu", type=int, help="Pin to this logical CPU on Linux")
    args = parser.parse_args()
    if not 1 <= args.steps <= 10_000_000 or args.samples < 1:
        parser.error("steps must be in 1..10000000 and samples must be positive")
    if args.cpu is not None:
        os.sched_setaffinity(0, {args.cpu})
    binaries = {"rust": args.rust, "c": args.c, "recur_c": args.real}
    selected = {"rust"}
    if "recur" in args.workload:
        selected.add("recur_c")
        if args.steps < 4:
            parser.error("recur needs at least 4 steps")
    if any(k != "recur" for k in args.workload):
        selected.add("c")
    results = {
        "machine": platform.machine(), "system": platform.system(), "cpu": args.cpu,
        "rust_crate": "cairo-vm 4.0.0",
        "binary_sha256": {name: hashlib.sha256(binaries[name].read_bytes()).hexdigest()
                          for name in sorted(selected)},
        "exact_cell_check_steps": {},
        "workloads": {},
    }
    for kind in args.workload:
        c_path = args.real if kind == "recur" else args.c
        arms = {"rust": args.rust.resolve(), **{e: c_path.resolve() for e in args.engine}}
        steps = args.steps
        probes = [1, 63, 64, 65, 66, 130, 1025, 4097]
        if kind == "recur":
            probes = [4, 12, 20, 28, 68, 132, 1028, 4100]
            steps = 8 * ((steps - 4) // 8) + 4
        for n in probes:
            check(kind, arms, n)
        results["exact_cell_check_steps"][kind] = probes
        print(f"{kind}: all {len(probes)} exact execution segment checks passed")
        if not args.check_only:
            print(f"{kind}: {steps} timed steps per sample")
            results["workloads"][kind] = measure(kind, arms, steps, args.samples)
    if args.json:
        args.json.write_text(json.dumps(results, indent=2) + "\n")


if __name__ == "__main__":
    main()
