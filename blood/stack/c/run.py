"""Run a signed corpus on the C executor built by make -C blockifier all."""

import argparse
import ctypes as c
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
BF = HERE.parents[2] / "blockifier"
sys.path.insert(0, str(BF))
from casm import Felt, Library, Ptr, crypto, words
from signed.run import fixture


def corpus(path):
    lines = path.read_text().splitlines()
    if not lines or any(not re.fullmatch(r"0x(?:0|[1-9a-f][0-9a-f]{0,62})", s) for s in lines):
        raise ValueError("expected one canonical hexadecimal felt per line")
    return words([int(s, 16) for s in lines])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--corpus", required=True, type=Path)
    parser.add_argument("--rounds", type=int, default=0)
    args = parser.parse_args()
    if not 0 <= args.rounds <= 10000:
        parser.error("use 0..10000 timed batches")
    data = corpus(args.corpus)
    with tempfile.TemporaryDirectory() as tmp:
        lib = Path(tmp) / "block.so"
        subprocess.run([
            *shlex.split(os.getenv("CC", "cc")), "-std=c89", "-pedantic-errors", "-Wall", "-Wextra", "-Werror",
            *shlex.split(os.getenv("CFLAGS", "-O2")), "-shared", "-fPIC",
            "-Ibuild/cvm/include/cairo-vm-c", "-I.", *crypto("--cflags"), HERE / "block.c",
            "build/libblockifier.a", "build/cvm/lib/libcvm.a", *crypto("--libs"), "-o", lib,
        ], cwd=BF, check=True)
        with Library(lib) as vm:
            run = vm.lib.bf_signed_block
            run.argtypes = [Ptr, Ptr, Ptr, c.POINTER(Felt), c.c_size_t, c.c_ulong]
            classes = [vm.image(fixture(name)) for name in ("account", "token")]
            if run(vm.engine, *classes, data, len(data), args.rounds):
                raise RuntimeError("C block execution failed")


if __name__ == "__main__":
    main()
