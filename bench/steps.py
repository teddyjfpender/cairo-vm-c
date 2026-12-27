"""Count the instructions of the class loop, here and in an older commit.

    make speed-check BASE=<commit>

Two runs that differ only in their number of repetitions give the cost of one,
without start-up. The last two rows are a whole contract call, without and with
CVM_COUNT_HOLES; an older commit may not have it. Fails if one of them needs over
0.1% more than before: the counts repeat exactly, so that is no noise.
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys

MARGIN = 0.001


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
    p.add_argument("call_before", type=Path, help="the older holes, if it has one")
    p.add_argument("call_now", type=Path, help="holes of this commit")
    args = p.parse_args()
    rows = [(name, [args.before, name], [args.now, name])
            for name in ("recurrence", "arithmetic", "hinted")]
    rows += [(name, [args.call_before, flag], [args.call_now, flag])
             for name, flag in (("call", 0), ("call, holes", 1))]
    slower = []
    print(f"{'program':11} {'steps':>7} {'before':>9} {'now':>9}  instructions per step")
    for name, before, now in rows:
        new, steps = count(now)
        if not before[0].exists():
            print(f"{name:11} {steps:7} {'none':>9} {new/steps:9.2f}")
            continue
        old, same = count(before)
        if steps != same:
            sys.exit(f"{name}: {same} steps before, {steps} now")
        print(f"{name:11} {steps:7} {old/steps:9.2f} {new/steps:9.2f}  {new/old-1:+.2%}")
        if new > old*(1+MARGIN):
            slower.append(name)
    if slower:
        sys.exit(f"over {MARGIN:.1%} slower: {', '.join(slower)}")


if __name__ == "__main__":
    main()
