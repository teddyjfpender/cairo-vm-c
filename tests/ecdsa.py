#!/usr/bin/env python3
"""Verify the public Stark signature vectors from Lean and starknet-crypto."""
import argparse
import ctypes as c
from pathlib import Path
from random import Random
import re
import subprocess
import tempfile

from field import Felt, P, ROOT, library
from lean_home import VECTORS


def vectors(path):
    data = path.read_text()
    key = int(re.search(r"def keyVector : Felt := (0x\w+)", data)[1], 16)
    sig = re.search(r"def sigVector : Signature :=\s*⟨(0x\w+),\s*(0x\w+)⟩", data)
    r, s = (int(v, 16) for v in sig.groups())
    guards = re.findall(r"#guard \(verify keyVector (\d+) sigVector\).toOption == some (\w+)", data)
    assert guards == [("2", "true"), ("3", "false")]
    cases = [((key, int(msg), r, s), result == "true") for msg, result in guards]
    bound = 1 << 251
    for msg in (0, bound-1, bound, P-1):
        cases.append(((key, msg, r, s), False))
    for bad in (0, bound-1, bound, P-1):
        cases.append(((key, 2, bad, s), False))
        cases.append(((key, 2, r, bad), False))

    # starknet-crypto 0.8.0 test_verify_invalid_public_key/invalid_message.
    cases.append(((0x03ee9bffffffffff26ffffffff60ffffffffffffffffffffffffffff004accff,
                   2, r, s), False))
    cases.append(((0x077a4b314db07c45076d11f62b6f9e748a39790441823307743cf00d6597ea43,
                   0x0397e76d1667c4454bfb83514e120583af836f8e32a516765497823eabe16a3f,
                   0x0173fd03d8b008ee7432977ac27d1e9d1a1f6c98b1a2f05fa84a21c84c44e882,
                   0x01f2c44a7798f55192f153b4c48ea5c1241fbb69e6132cc8a0da9c5b62a4286e), False))
    return cases


def check(lib, cases, rust):
    verify = lib.cvm_ecdsa
    verify.argtypes = [c.POINTER(Felt)] * 4
    for row, want in cases:
        assert verify(*map(Felt, row)) == want, row
    # A noncanonical field value is rejected before the curve computation.
    assert not verify(*map(Felt, (P, *cases[0][0][1:])))
    print(f"ecdsa: {len(cases)} public verification cases and malformed key passed")
    if rust:
        # Optional verification driver accepts four hex numbers per line and
        # emits 1 for Ok(true), 0 for every other return value.
        rng = Random(0x218)
        rows = [row for row, _ in cases]
        rows.extend(tuple(rng.randrange(1 << 251) for _ in range(4)) for _ in range(128))
        inputs = "".join(" ".join(map(hex, row)) + "\n" for row in rows)
        outputs = subprocess.check_output([rust], input=inputs, text=True).splitlines()
        assert len(rows) == len(outputs)
        for row, output in zip(rows, outputs):
            assert verify(*map(Felt, row)) == int(output), row
        print(f"ecdsa: {len(rows)} cross-checks with Rust passed")


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--lean", type=Path, default=VECTORS / "Ecdsa.lean")
    p.add_argument("--rust", type=Path, help="optional starknet-crypto verification driver")
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as scratch:
        check(library(scratch, "felt", "curve", "ec", "extra", "natural"), vectors(args.lean), args.rust)
