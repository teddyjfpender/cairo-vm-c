"""Count the instructions of the class loop, here and in an older commit.

    make speed-check BASE=<commit>

Two runs that differ only in their number of repetitions give the cost of one,
without start-up. Fails if a program needs over 2% more than before. Then shows
what counting memory holes costs on top.
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys

MARGIN = 0.02


def count(command, repeats=4):
    totals = []
    for n in (repeats, 2*repeats):
        run = subprocess.run(["valgrind", "--tool=cachegrind", "--cache-sim=no",
                              "--cachegrind-out-file=/dev/null", *map(str, command), str(n)],
                             text=True, capture_output=True)
        found = re.search(r"I\s+refs:\s+([\d,]+)", run.stderr)
        if run.returncode or not found:
            sys.exit(f"valgrind could not run {command}:\n{run.stderr[-2000:]}")
        totals.append(int(found[1].replace(",", "")))
    return (totals[1]-totals[0])/repeats, int(run.stdout)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("before", type=Path, help="steps, linked to the older library")
    p.add_argument("now", type=Path, help="steps, linked to this one")
    p.add_argument("holes", type=Path)
    args = p.parse_args()
    slower = []
    print(f"{'program':11} {'steps':>7} {'before':>9} {'now':>9}  instructions per step")
    for name in ("recurrence", "arithmetic", "hinted", "syscall", "dictionary"):
        old, steps = count([args.before, name])
        new, same = count([args.now, name])
        if steps != same:
            sys.exit(f"{name}: {steps} steps before, {same} now")
        print(f"{name:11} {steps:7} {old/steps:9.2f} {new/steps:9.2f}  {new/old-1:+.2%}")
        if new > old*(1+MARGIN):
            slower.append(name)
    off, steps = count([args.holes, 0])
    on, _ = count([args.holes, 1])
    print(f"a contract call of {steps} steps: {off/steps:.2f} instructions per step, "
          f"{on/steps:.2f} with CVM_COUNT_HOLES ({on/off-1:+.0%})")
    if slower:
        sys.exit(f"over {MARGIN:.0%} slower: {', '.join(slower)}")


if __name__ == "__main__":
    main()
