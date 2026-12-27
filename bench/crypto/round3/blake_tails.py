"""Check every choice of up to four survivors in an initial BLAKE2s group.

Run after make all. The oracle uses hashlib and the test suite's separate
serialization of felts. A survivor spans several blocks. An extra message
after the initial group replaces a completed lane in the same pass.
"""
import ctypes as c
from itertools import combinations
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tests"))
from blake import Felt, Message, P, felts, oracle


def main():
    many = c.CDLL(str(ROOT / "build/libcvm.so")).cvm_blake_many
    many.argtypes = [c.POINTER(Felt), c.POINTER(Message), c.c_size_t]
    many.restype = None
    short = [[], *[[i, P-i] for i in range(1, 16)]]
    long = [[P-i, i, 2**63, 2**63-1] * (1+i % 5) for i in range(1, 21)]
    rows = short + long
    keep = [felts(row) for row in rows]
    msgs = [Message(src, len(row)) for src, row in zip(keep, rows)]
    expected = [oracle(row) for row in rows]
    cases = 0
    for width in (2, 3, 4, 5, 8, 16):
        for count in range(5):
            for survivors in combinations(range(width), count):
                group = [i+16 if i in survivors else i for i in range(width)]
                for extra in range(5-count):
                    ids = group + list(range(32, 32+extra))
                    n = len(ids)
                    inputs = (Message*n)(*(msgs[i] for i in ids))
                    out = (Felt*(n+1))()
                    out[n] = Felt(P-1)
                    many(out, inputs, n)
                    if list(map(int, out)) != [expected[i] for i in ids] + [P-1]:
                        raise AssertionError((width, survivors, extra))
                    cases += 1
    print(f"BLAKE2s tails passed {cases} batches")


if __name__ == "__main__":
    main()
