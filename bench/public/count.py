#!/usr/bin/env python3
"""Count the instructions of the C VM and compare them with baseline.json.

    make check-speed            fail when a call needs over 2% more
    make check-speed UPDATE=1   store today's counts

Cachegrind counts every instruction of the process. Two runs that differ only
in their number of calls give the cost of one call, without start-up. The
count depends on the compiler, so baseline.json names the one it was made with.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

import cases

MARGIN = 0.02
HERE = Path(__file__).resolve().parent
OUT = cases.ROOT / "build/bench"


def refs(command, text, functions=None):
    """All instructions of a process that reads this text. `functions`, a dict, gets
    them by name of the function."""
    with tempfile.NamedTemporaryFile("r") as out:
        # No options from the environment or from a .valgrindrc.
        run = subprocess.run(
            ["valgrind", "--command-line-only=yes", "--tool=cachegrind", "--cache-sim=no",
             f"--cachegrind-out-file={out.name if functions is not None else '/dev/null'}",
             *map(str, command)], input=text, text=True, capture_output=True)
        found = re.search(r"I\s+refs:\s+([\d,]+)", run.stderr)
        if run.returncode or not found:
            raise SystemExit(f"valgrind could not run {command[0]}:\n{run.stderr[-2000:]}")
        name = ""
        for line in out if functions is not None else ():
            if line.startswith("fn="):
                name = line[3:].strip()
            elif line[0].isdigit():
                functions[name] = functions.get(name, 0) + int(line.split()[1])
    return int(found[1].replace(",", ""))


def count(command, name, calls=2, how="time"):
    """Instructions in one call of the named case."""
    once, twice = (refs(command, f"{how} {name} {n}\n") for n in (calls, 2*calls))
    return round((twice - once) / calls)


def compare(old, new, margin=MARGIN):
    """The calls that need more instructions than the baseline allows."""
    if {k: set(v) for k, v in old.items()} != {k: set(v) for k, v in new.items()}:
        raise SystemExit("the workloads changed: run make check-speed UPDATE=1")
    return [(build, name) for build in new for name in new[build]
            if new[build][name] > old[build][name] * (1 + margin)]


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--update", action="store_true", help="store the counts as the baseline")
    p.add_argument("--compiler", required=True, help="first line of cc --version")
    args = p.parse_args()
    if not shutil.which("valgrind"):
        raise SystemExit("this check needs valgrind (Linux: apt-get install valgrind)")
    rows = cases.write(OUT)
    new = {}
    for build in ("portable", "tuned"):
        program = [OUT / build / "c", OUT / "class.txt", OUT / "cases.txt"]
        new[build] = {x.name: count(program, x.name) for x in rows}
        # Classes that Starknet meters in steps always pay for this.
        new[build]["arithmetic, counting holes"] = count(program, "arithmetic", how="holes")
    path = HERE / "baseline.json"
    if args.update:
        path.write_text(json.dumps(dict(compiler=args.compiler, instructions=new), indent=2) + "\n")
        print("wrote", path.relative_to(cases.ROOT))
        return
    stored = json.loads(path.read_text())
    old = stored["instructions"]
    slower = compare(old, new)
    print(f"{'build':9} {'call':26} {'baseline':>12} {'now':>12} {'change':>8}")
    for build in new:
        for name, n in new[build].items():
            mark = "  SLOWER" if (build, name) in slower else ""
            print(f"{build:9} {name:26} {old[build][name]:12,} {n:12,} {n/old[build][name]-1:+8.2%}{mark}")
    if stored["compiler"] != args.compiler:
        print(f"The baseline was made with {stored['compiler']}, this run with {args.compiler}.")
    if slower:
        sys.exit(f"{len(slower)} calls need over {MARGIN:.0%} more instructions. Repair that, or say in the\n"
                 "commit why it is worth it and store the new counts: make check-speed UPDATE=1")


if __name__ == "__main__":
    main()
