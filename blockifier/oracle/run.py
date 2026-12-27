"""Decode two CASM files once, then drive the C transaction benchmark."""
import ctypes as c
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from casm import Library, Ptr, Word


def main(account, token, count, rounds):
    if not 1 <= int(count) <= 100000 or not 0 <= int(rounds) <= 10000:
        raise ValueError("invalid batch length or number of rounds")
    with Library(ROOT / "build/bf-oracle.so") as vm:
        fn = vm.lib.bf_compare
        fn.argtypes = [Ptr, Ptr, Ptr, Word, Word]
        fn.restype = c.c_int
        classes = [vm.image(json.loads(Path(path).read_bytes())) for path in (account, token)]
        return fn(vm.engine, *classes, int(count), int(rounds))

if __name__ == "__main__":
    raise SystemExit(main(*sys.argv[1:]))
