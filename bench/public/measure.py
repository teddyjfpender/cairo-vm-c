#!/usr/bin/env python3
"""Compare the C VM with cairo-vm 4.0.0 on this machine. Start it with `make bench`.

1. Both VMs must give the same complete result for every call.
2. Each program runs against a second copy of itself. This is the noise.
3. C and Rust take turns, and take turns at going first.

The raw times go to a JSON file. report.py turns them into the table.
"""
import argparse
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys

import cases
import count
import report

OUT = cases.ROOT / "build/bench"
WARMUP = 2


class Driver:
    """One running copy of the C or the Rust program."""
    def __init__(self, build, side):
        self.command = [OUT / build / side, OUT / "class.txt" if side == "c" else
                        cases.HERE / "contract.json", OUT / "cases.txt"]
        self.process = subprocess.Popen(list(map(str, self.command)), text=True,
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE)

    def ask(self, line):
        try:
            self.process.stdin.write(line + "\n")
            self.process.stdin.flush()
            answer = self.process.stdout.readline()
        except BrokenPipeError:
            answer = ""
        if not answer:
            raise SystemExit(f"{self.command[0]} stopped at: {line} (exit code {self.process.wait()})")
        return answer.strip()

    def check(self, name):
        lines = [self.ask("check " + name)]
        while lines[-1] != "end":
            lines.append(self.process.stdout.readline().strip())
            if not lines[-1]:
                raise SystemExit(f"{self.command[0]} stopped while it printed {name}")
        return lines

    def time(self, case):
        return list(map(int, self.ask(f"time {case.name} {case.calls}").split()))

    def close(self):
        self.process.stdin.close()
        self.process.wait()


def agree(case, results):
    """Refuse to go on unless every program reports the same, expected result."""
    first = next(iter(results.values()))
    for who, lines in results.items():
        for a, b in zip(first, lines):
            if a != b:
                raise SystemExit(f"{case.name}: the VMs disagree, nothing was timed\n"
                                 f"  {next(iter(results))}: {a}\n  {who}: {b}")
        if len(lines) != len(first):
            raise SystemExit(f"{case.name}: {who} reports {len(lines)} lines, not {len(first)}")
    want = case.expect and " ".join(["result", *map(hex, case.expect)])
    if "panicked 0" not in first or (want and want not in first):
        raise SystemExit(f"{case.name}: unexpected result\n" + "\n".join(first))
    return int(first[0].split()[1])


def pairs(a, b, case, n):
    """n timed pairs. Which side goes first changes every time."""
    for _ in range(WARMUP):
        a.time(case), b.time(case)
    out = []
    for i in range(n):
        if i % 2:
            second = b.time(case)
            out.append([a.time(case), second])
        else:
            out.append([a.time(case), b.time(case)])
    return out


def first_line(*command):
    return subprocess.run(command, text=True, capture_output=True, check=True).stdout.splitlines()[0]


def machine(cpu):
    info = Path("/proc/cpuinfo")
    if info.exists():
        name = next((x.split(":", 1)[1].strip() for x in info.read_text().splitlines()
                     if x.startswith("model name")), platform.machine())
    else:
        name = first_line("sysctl", "-n", "machdep.cpu.brand_string")
    return dict(cpu=name, core=cpu, cores=os.cpu_count(), system=platform.system(),
                kernel=platform.release(), load_before=round(os.getloadavg()[0], 2))


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--pairs", type=int, default=24, help="timed pairs per call (default 24)")
    p.add_argument("--build", nargs="+", default=["portable", "tuned"], choices=["portable", "tuned"])
    p.add_argument("--core", type=int, help="CPU core to stay on (Linux, default: the last one)")
    p.add_argument("--reverse", action="store_true", help="run the calls and the sides in reversed order")
    p.add_argument("--where", default="unnamed machine", help="a few words for the report")
    p.add_argument("--check-only", action="store_true", help="compare the results, time nothing")
    p.add_argument("--json", type=Path, default=OUT / "result.json")
    args = p.parse_args()
    if args.pairs < 1:
        p.error("--pairs must be positive")
    core = None
    if hasattr(os, "sched_setaffinity"):
        core = max(os.sched_getaffinity(0)) if args.core is None else args.core
        os.sched_setaffinity(0, {core})
    result = dict(where=args.where, date=datetime.now(timezone.utc).strftime("%Y-%m-%d"),
                  machine=machine(core), reversed=args.reverse, builds={})
    rows = cases.write(OUT)
    order = rows[::-1] if args.reverse else rows
    for build in args.build:
        c, rust, c2, rust2 = drivers = [Driver(build, x) for x in ("c", "rust", "c", "rust")]
        done = {}
        for case in rows:
            steps = agree(case, {"C": c.check(case.name), "Rust": rust.check(case.name)})
            done[case.name] = dict(label=case.label, steps=steps, calls=case.calls)
        print(f"{build}: both VMs give the same result for all {len(rows)} calls", flush=True)
        if args.check_only:
            [x.close() for x in drivers]
            continue
        for case in order:
            noise = {}
            for side, a, b in (("c", c, c2), ("rust", rust, rust2)):
                noise[side] = [[x[0], y[0]] for x, y in pairs(a, b, case, args.pairs)]
            done[case.name]["noise"] = noise
        for case in order:
            if args.reverse:
                both = [(x, y) for y, x in pairs(rust, c, case, args.pairs)]
            else:
                both = pairs(c, rust, case, args.pairs)
            done[case.name]["pairs"] = [[x[0], *y] for x, y in both]
            print(f"  timed {case.label}", flush=True)
        [x.close() for x in drivers]
        if shutil.which("valgrind"):
            for case in rows:
                done[case.name]["instructions"] = {
                    "c": count.count(c.command, case.name), "rust": count.count(rust.command, case.name)}
        else:
            print("  valgrind is not installed: no instruction counts")
        flags = json.loads((OUT / build / "flags.json").read_text())
        result["builds"][build] = dict(flags, workloads=done)
    if args.check_only:
        return
    args.json.parent.mkdir(parents=True, exist_ok=True)
    args.json.write_text(report.dump(result))
    print(f"raw times: {args.json}\n\n" + report.text(result))
    if any(report.refusals(result).values()):
        sys.exit(1)


if __name__ == "__main__":
    main()
