"""Whole calls that show what two of the attacks do. A reviewer's tool.

    python3 research/attack_inputs.py build/bench/tuned/c
"""
from pathlib import Path
from random import Random
import sys

import probe
from probe import G, P, ORDER, compare, times

M = 2**64
C = 0x9e3779b97f4a7c15


def turn(k):
    return (k << 19 | k >> 45) % M


def mixed(a, b, n=4):
    """The slot number of src/cache.c before it is cut to the size of the table."""
    k = 0
    for i in range(n):
        k = (turn(k ^ a >> 64*i & M-1) + (b >> 64*i & M-1)) * C % M
    return k


def twin(a, b):
    """Another pair with the same number: change a in word 2 and mend b in word 2."""
    k = mixed(a, b, 2)
    x, y = a >> 128 & M-1, b >> 128 & M-1
    z = (turn(k ^ x) + y - turn(k ^ x ^ 1)) % M
    return a ^ 1 << 128, b - (y << 128) + (z << 128)


def main():
    rng = Random(1)
    a, b = rng.randrange(P), rng.randrange(P)
    c, d = twin(a, b)
    assert (a, b) != (c, d) and max(c, d) < P and mixed(a, b) == mixed(c, d)
    pairs = [(a, b), (c, d)] * 4
    point, m = times(rng.randrange(ORDER), G), rng.randrange(P)
    minus = G[0], P - G[1]
    rows = [probe.case("pedersen", [x for p in pairs for x in p], rng), probe.case("ec_op", [*point, *minus, m], rng)]
    got = [[int(x, 16) for x in line.split()[4:]]
           for line in probe.run_driver(Path(sys.argv[1]), probe.ROOT / "build/probe", rows, "show * 1")]
    want = compare.ask([f"pedersen {c} {d}", "ec_op " + " ".join(map(str, [*point, *minus, m]))])
    for what, ours, theirs in (("Pedersen of the second pair", got[0][5:6], want[0]), ("EC_OP with Q = -G", got[1][5:], want[1])):
        print(f"{what}: {'right' if ' '.join(map(hex, ours)) == theirs[3:] else 'WRONG'}\n  C           "
              f"{' '.join(map(hex, ours))}\n  definition  {theirs}")


if __name__ == "__main__":
    main()
