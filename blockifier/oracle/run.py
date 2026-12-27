"""Decode two CASM files once, then drive the C transaction benchmark."""
import ctypes as c
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests"))
from metered import Ptr, Word, create, destroy, image, release

def main(account, token, count, rounds):
    if not 1 <= int(count) <= 100000 or not 0 <= int(rounds) <= 10000:
        raise ValueError("invalid batch length or number of rounds")
    lib = c.CDLL(str(ROOT / "build/bf-oracle.so"))
    fn = lib.bf_compare
    fn.argtypes = [Ptr, Ptr, Ptr, Word, Word]
    fn.restype = c.c_int
    engine = Ptr()
    if create(1, 1, c.byref(engine)):
        raise RuntimeError("engine allocation")
    classes = []
    try:
        for path in (account, token):
            classes.append(image(engine, json.loads(Path(path).read_bytes())))
        return fn(engine, *classes, int(count), int(rounds))
    finally:
        for cls in classes:
            release(cls)
        destroy(engine)

if __name__ == "__main__":
    raise SystemExit(main(*sys.argv[1:]))
