#!/usr/bin/env python3
"""Check raw permutation unpacking against Lean vectors and hashlib's SHA3."""
import argparse
import ctypes as c
import hashlib
from pathlib import Path
from random import Random
import re
import tempfile

from field import Felt, library
from lean_home import VECTORS


def check(lib, lean):
    permute = lib.cvm_keccak
    permute.argtypes = [c.POINTER(Felt)] * 2
    row = Felt*8

    def run(data):
        assert len(data) == 200
        state = row(*(Felt(int.from_bytes(data[i:i+25], "little")) for i in range(0, 200, 25)))
        assert permute(state, state)
        return b"".join(int(x).to_bytes(25, "little") for x in state)

    data = bytes(200)
    for name in ("zeroPermuted", "twicePermuted"):
        block = lean.split(f"def {name} :", 1)[1].split("]", 1)[0]
        lanes = [int(n, 16) for n in re.findall(r"0x[0-9a-fA-F]+", block)]
        assert len(lanes) == 25
        data = run(data)
        assert data == b"".join(x.to_bytes(8, "little") for x in lanes)
    state = row(*map(Felt, [43, 199, 0, 0, 0, 0, 0, 1]))
    assert permute(state, state)
    expected = re.search(r"#guard \(permute .*?\.val ==\s*(0x\w+)", lean).group(1)
    assert int(state[1]) == int(expected, 16)
    for i in range(8):
        state = row()
        state[i] = Felt(1 << 200)
        before = bytes(state)
        assert not permute(state, state) and bytes(state) == before
    rng = Random(0x218)
    for size in range(136):
        msg = rng.randbytes(size)
        block = bytearray(msg.ljust(200, b"\0"))
        block[size] ^= 6
        block[135] ^= 128
        assert run(block)[:32] == hashlib.sha3_256(msg).digest()
    print("keccak: 3 Lean guards, 8 range failures and 136 SHA3 messages passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lean", type=Path, default=VECTORS / "Keccak.lean")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as scratch:
        check(library(scratch, "keccak"), args.lean.read_text())
