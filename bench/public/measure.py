#!/usr/bin/env python3
"""Compare the C VM with cairo-vm 4.0.0 on this machine. Start it with `make bench`.

1. Both VMs must give the same complete result for every call.
2. Each program runs against a second copy of itself. This is the noise.
3. C and Rust take turns, and take turns at going first. Every sample is a
   new process.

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
import mix
import report

OUT = cases.ROOT / "build/bench"


def command(build, side, file="cases.txt"):
    contract = OUT / "class.txt" if side == "c" else cases.HERE / "contract.json"
    return [OUT / build / side, contract, OUT / file]


def ask(build, side, *lines, file="cases.txt"):
    """Start the program, give it these lines and return what it answers."""
    run = subprocess.run(list(map(str, command(build, side, file))), input="\n".join(lines) + "\n",
                         text=True, stdout=subprocess.PIPE)
    if run.returncode:
        raise SystemExit(f"{build}/{side} stopped with exit code {run.returncode} at: {lines}")
    return run.stdout.splitlines()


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


def sample(build, side, case):
    """Time one sample in a new process, after a short warm-up in it. Where the
    system puts a process in memory changes its speed by a percent or two for
    as long as it lives, so samples from one process would all share that luck."""
    warm = max(1, case.calls // 5)
    answer = ask(build, side, f"time {case.name} {warm}", f"time {case.name} {case.calls}")
    return list(map(int, answer[1].split()))


def pairs(build, a, b, case, n):
    """n timed pairs. Which side goes first changes every time."""
    out = []
    for i in range(n):
        if i % 2:
            second = sample(build, b, case)
            out.append([sample(build, a, case), second])
        else:
            out.append([sample(build, a, case), sample(build, b, case)])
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
    calls = mix.one_of_each("0x0d")
    (OUT / "each.txt").write_text(cases.case_text(calls))
    for build in args.build:
        done = {}
        for case in calls:
            agree(case, {x: ask(build, x, "check " + case.name, file="each.txt") for x in ("c", "rust")})
        print(f"{build}: both VMs give the same result for one call of each kind of the mix", flush=True)
        for case in rows:
            steps = agree(case, {x: ask(build, x, "check " + case.name) for x in ("c", "rust")})
            done[case.name] = dict(label=case.label, steps=steps, calls=case.calls)
        print(f"{build}: both VMs give the same result for all {len(rows)} calls", flush=True)
        if args.check_only:
            continue
        for case in order:
            done[case.name]["noise"] = {
                side: [[x[0], y[0]] for x, y in pairs(build, side, side, case, args.pairs)]
                for side in ("c", "rust")}
        for case in order:
            if args.reverse:
                both = [(c, rust) for rust, c in pairs(build, "rust", "c", case, args.pairs)]
            else:
                both = pairs(build, "c", "rust", case, args.pairs)
            done[case.name]["pairs"] = [[c[0], *rust] for c, rust in both]
            print(f"  timed {case.label}", flush=True)
        if shutil.which("valgrind"):
            for case in rows:
                done[case.name]["instructions"] = {
                    x: count.count(command(build, x), "time " + case.name) for x in ("c", "rust")}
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
