"""Run trees of calls as Starknet runs them. See starknet/README.md.

    play.py                 what starknet/play.txt has
    play.py FILE            what the reference wrote into FILE
    play.py --large FILE    the same with cvm_large_limits, and that the defaults do not do
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
HERE = ROOT/"tests/starknet"
sys.path.insert(0, str(ROOT/"tools"))
from casm_text import class_text  # noqa: E402

PROGRAM = os.environ.get("PLAY", ROOT/"build/play")      # check-faults has its own
INPUT = ("run ", "script ", "points ")      # the rest is what Starknet said
WAYS = ["fast", "checked", "traced", "counting holes", "large limits"]


def split(text):
    """The runs with their input, and what is said about each."""
    runs, answers = [], []
    for line in text.splitlines():
        if line.startswith("run "):
            runs.append("")
            answers.append([line.split()[1]])
        if line.startswith(INPUT):
            runs[-1] += line+"\n"
        else:
            answers[-1].append(line)
    return runs, answers


def play(way, runs):
    casm = json.loads((HERE/"play.casm.json").read_text())
    done = subprocess.run([PROGRAM, str(WAYS.index(way))], input=class_text(casm)+"".join(runs),
                          text=True, stdout=subprocess.PIPE)
    got = split(done.stdout)[1]
    if done.returncode:
        sys.exit(f"{way}: stopped after {len(got)} of {len(runs)} runs, exit {done.returncode}")
    return got


def compare(way, runs, expected):
    got = play(way, runs)
    for mine, theirs in zip(got, expected):
        for a, b in zip(mine+["nothing"], theirs+["nothing"]):
            if a != b:
                sys.exit(f"{theirs[0]}, {way}:\n  Starknet {b[:300]}\n  here     {a[:300]}")
    if len(got) != len(expected):
        sys.exit(f"{way}: {len(got)} of {len(expected)} runs")


def main():
    names = sys.argv[1:]
    large = names[:1] == ["--large"]
    stored = Path(names[-1]) if names else HERE/"play.txt"
    runs, expected = split(stored.read_text().split("\n", 1)[1])            # without the comment
    if large:
        compare("large limits", runs, expected)
        for name, *said in play("fast", runs):
            if len(said) != 1 or not re.fullmatch(r"needs more than limits\.\w+", said[0]):
                sys.exit(f"{name}, default limits: {said[0]}")
            print(f"{name}: by default {said[0]}")
        print(f"play: {len(runs)} calls with all the gas or steps of a transaction, as on Starknet")
        return
    for way in WAYS[:4]:
        compare(way, runs, expected)
    said = [line for answer in expected for line in answer]
    syscalls = {line.split()[1] for line in said if line.startswith("syscall ")}
    if len(syscalls) != 25 or len(runs) < 100:
        sys.exit(f"{stored.name} has only {len(runs)} runs and {len(syscalls)} of 25 syscalls")
    calls = sum(line.startswith("call ") for line in said)
    print(f"play: {len(runs)} trees with {calls} calls and all 25 syscalls, the whole receipt as on Starknet")


if __name__ == "__main__":
    main()
