"""Optional v4 classifier sweep with the separate PR 229 sources.

From the repository root, once the referenced commit is available locally, run
    git worktree add --detach ../cvm-v4-oracle 804f25e7be81934143bfda3439a732cf109b9023
    python3 tests/lean_decode.py --source ../cvm-v4-oracle

Only the six Lean modules below are compiled, into a temporary directory.
The source checkout and the main project's dependency pins are left untouched.
"""
import argparse
import ctypes as c
import os
from pathlib import Path
import subprocess
import tempfile

import lean
from lean import vm


class Instruction(c.Structure):
    _fields_ = [("offsets", c.c_short * 3), ("flags", c.c_ubyte * 8)]


decode = vm.bind("decode", c.c_int, c.POINTER(Instruction), vm.Word, vm.Word)
supported = vm.bind("supported", c.c_int, c.POINTER(Instruction))


def oracle(source, lean_bin):
    modules = ["Contracts", "Decode/Encoding", "Decode/Types", "Decode/Rules",
               "Decode/Decoder", "Decode/Stwo"]
    script = lean.BASE / "tools/lean_decode.lean"
    with tempfile.TemporaryDirectory() as tmp:
        env = dict(os.environ, LEAN_PATH=tmp)
        for module in modules:
            path = Path("CairoVM") / (module + ".lean")
            out = (Path(tmp) / path).with_suffix(".olean")
            out.parent.mkdir(parents=True, exist_ok=True)
            subprocess.run([lean_bin, "-o", out, path], cwd=source, env=env, check=True)
        result = Path(tmp) / "classification.bin"
        subprocess.run([lean_bin, "--run", script, result], cwd=source, env=env, check=True)
        return result.read_bytes()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path, help="v4 oracle checkout root")
    parser.add_argument("--lean-bin", default="lean", help="Lean executable")
    args = parser.parse_args()
    if not (args.source / "CairoVM/Decode/Stwo.lean").is_file():
        parser.error("expected a separate checkout with CairoVM/Decode/Stwo.lean")
    claims = oracle(args.source, args.lean_bin)
    if len(claims) != 4*3*3*2**17:
        raise AssertionError("partial classifier table")
    d = Instruction()
    counts = [0, 0, 0]
    i = 0
    for dst in (-2, -1, 0, 32767):
        for op0 in (-1, 1, -32768):
            for op1 in (-1, 1, 0):
                low = lean.instruction(0, dst, op0, op1)
                for flags in range(1 << 17):
                    word = low | (flags << 48)
                    actual = 0
                    if decode(c.byref(d), word & vm.MAX_WORD, word >> 64):
                        actual = 1 + int(bool(supported(c.byref(d))))
                    if actual != claims[i]:
                        raise AssertionError(f"{word:#x}: C {actual}, Lean {claims[i]}")
                    counts[actual] += 1
                    i += 1
    print(f"Lean classifier passed {i} cases, {counts[0]} malformed, "
          f"{counts[1]} generic and {counts[2]} v4-supported")


if __name__ == "__main__":
    main()
