#!/usr/bin/env python3
"""The mix: calls whose cost is spread over the VM as in real Starknet blocks.

    make mix             count it by part, next to the real blocks
    make mix SEED=0x7    the same with other inputs

The real profile is stored in bench/crypto/round3/data/ic-release.json: 100 mainnet
blocks, tuned build. It belongs to the code that it names, because a faster part has a
smaller share. If much has changed in src/, count the blocks again. Nothing of those
blocks is in the mix. It calls the contract of the public benchmark and counts how often
each call has to run for the shares to agree. Every call gets its own inputs from the seed.
"""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
from random import Random

import cases
import count

OUT = cases.ROOT / "build/bench"
REAL = cases.ROOT / "bench/crypto/round3/data/ic-release.json"
# Calls of each kind and rounds in one call.
CALLS = {"signature": (23, None), "everyday": (24, 62), "pedersen": (5, 36), "quotients": (2, 46),
         "circuit": (8, 7), "poseidon": (2, 15), "transfer": (16, None)}
# Calls that no change may make slower. They have no share in the score.
OTHERS = {"nothing": (100, None), "fail": (100, None), "nested": (20, 6), "blake": (4, 100),
          "arithmetic": (2, None), "dictionary": (2, None)}
# The rows of the table in issue 13, by C file.
PARTS = [
    ("EC_OP and square roots", {"ec"}),
    ("Step loop", {"cpu"}),
    ("Pedersen", {"curve"}),
    ("Field", {"felt"}),
    ("Circuits", {"circuit", "modulo"}),
    ("Hints and long division", {"hints", "natural"}),
    ("Poseidon", {"poseidon"}),
    ("Memory", {"store"}),
    ("Blake2s", {"blake"}),
    ("Other files of the VM", {"builtin", "cache", "decode", "dict", "extra", "qm31", "repeat", "touch"}),
]
# Not in the real profile: it stops at the edge of the VM.
OUTSIDE = "Calls, syscalls, receipts"


def felt(rng):
    return rng.randrange(1, cases.P)


def row(name, rounds, rng):
    """One call with new inputs."""
    sender, contract, start = felt(rng), rng.randrange(1, 2**250), felt(rng)
    args, slots, points = [start, rounds], {}, 0
    if name == "signature":
        args, points = cases.signed(rng), 8
    elif name == "transfer":
        recipient = rng.randrange(1, 2**250)
        amount = rng.randrange(1, 2**127)
        args, slots = [recipient, amount, 0], cases.balances(sender, amount + rng.randrange(2**127), recipient)
    elif name in ("nothing", "fail"):
        args, slots = [start], {cases.slot("notes", start): 0}
    elif name == "nested":
        slots = {cases.slot("notes", start): 0}
    elif name in ("arithmetic", "dictionary"):
        args = [rng.randrange(98, 103)]
    return cases.Case(name, name, 1, args, None, slots, points, rng.randrange(1, cases.P),
                      sender, contract)


def rows(kinds, seed):
    rng = Random(f"{seed}/{sorted(kinds)}")
    out = [row(name, rounds, rng) for name, (n, rounds) in kinds.items() for _ in range(n)]
    rng.shuffle(out)
    return out


def one_of_each(seed):
    """One call of each kind that the Rust side of the benchmark can run too."""
    return [row(name, rounds, Random(f"{seed}/{name}")) for name, (_, rounds) in
            {**CALLS, "blake": OTHERS["blake"]}.items()]


def text(kinds, seed):
    """Calls of these kinds, for the class that write() makes from the same seed."""
    return cases.case_text(rows(kinds, seed), disguise(seed)[1])


def disguise(seed):
    """What can differ in a class without a change of its work: where the code begins, the
    selectors, and how many entry points there are, in which order. So no part of the
    library can know it by these."""
    rng = Random(f"{seed}/class")
    contract = json.loads((cases.HERE / "contract.json").read_text())
    names = {int(e["selector"], 16): rng.randrange(1, 2**250) for e in contract["entry_points_by_type"]["EXTERNAL"]}
    more = [rng.randrange(1, 2**250) for _ in range(rng.randrange(1, 10))]
    return cases.class_text(contract, rng.randrange(1, 200), names, more), names


def write(folder, seed):
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "mix-class.txt").write_text(disguise(seed)[0])
    (folder / "mix.txt").write_text(text(CALLS, seed))
    (folder / "others.txt").write_text(text(OTHERS, seed))


def cost(program, folder, file, name, rounds=1):
    """Instructions of these calls, first use of the memory included, engine and class not."""
    command = [program, folder / "mix-class.txt", folder / file]
    return count.refs(command, f"each {name} {rounds}\n") - count.refs(command, "each - 1\n")


def modules(parts, folder, name):
    """Instructions by C file, from the build that keeps the files apart."""
    owner = {}
    for file in parts.glob("*.names"):
        for line in file.read_text().split("\n"):
            if line.split()[1:2] == ["T"]:
                owner[line.split()[2]] = file.stem
    out = Counter()
    for sign, who in ((1, name), (-1, "-")):
        table = {}
        count.refs([parts / "c", folder / "mix-class.txt", folder / "mix.txt"], f"each {who} 1\n", table)
        for function, n in table.items():
            module, dot, _ = function.partition(".")
            known = dot and (parts / f"{module}.names").is_file()
            out[module if known else owner.get(function, "C library")] += sign * n
    return out


def shares(by_file):
    """(part, instructions) for the VM, and what lies outside it."""
    named = set().union(*(files for _, files in PARTS))
    return [(part, sum(by_file[f] for f in files)) for part, files in PARTS], \
        sum(n for f, n in by_file.items() if f not in named)


def real():
    return shares(Counter(json.loads(REAL.read_text())["modules"]))[0]


def difference(ours):
    """The largest difference of a share from the real blocks, as a fraction."""
    theirs = real()
    a, b = (sum(n for _, n in x) for x in (ours, theirs))
    return max(abs(x/a - y/b) for (_, x), (_, y) in zip(ours, theirs))


def table(folder, parts=OUT / "parts"):
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        found = dict(zip(CALLS, pool.map(lambda name: modules(parts, folder, name), CALLS)))
    total = sum(found.values(), Counter())
    ours, outside = shares(total)
    vm = sum(n for _, n in ours)
    theirs = real()
    blocks = sum(n for _, n in theirs)
    lines = ["| Part | Mix | Real blocks | Difference | " + " | ".join(CALLS) + " |",
             "| --- | ---: | ---: | ---: |" + " ---: |" * len(CALLS)]
    for i, (part, n) in enumerate(ours):
        x, y = n/vm, theirs[i][1]/blocks
        lines.append(f"| {part} | {x:.1%} | {y:.1%} | {100*(x-y):+.1f} | " + " | ".join(
            f"{shares(found[name])[0][i][1]/1e6:.2f}" for name in CALLS) + " |")
    lines.append(f"| {OUTSIDE} | {outside/vm:.1%} more | not counted | | " + " | ".join(
        f"{shares(found[name])[1]/1e6:.2f}" for name in CALLS) + " |")
    lines += ["", f"The mix is {vm/1e6:.1f} million instructions in the VM. The columns of the calls are "
              f"in millions. The largest difference of a share is {100*difference(ours):.1f} points."]
    return "\n".join(lines), ours


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--seed", default="0x0d", help="of the inputs")
    args = p.parse_args()
    folder = OUT / "mix"
    write(folder, args.seed)
    print(table(folder)[0])


if __name__ == "__main__":
    main()
