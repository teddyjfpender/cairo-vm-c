"""Measure both immutable tables, including allocation and excluding free."""
import argparse
import ctypes as c
from hashlib import sha256
import json
from pathlib import Path
from time import thread_time_ns


def bind(path):
    lib = c.CDLL(str(path.resolve()))
    funcs = []
    for name in ("pedersen", "curve"):
        create = getattr(lib, "cvm_" + name + "_table_new")
        destroy = getattr(lib, "cvm_" + name + "_table_free")
        create.restype = c.c_void_p
        create.argtypes = []
        destroy.restype = None
        destroy.argtypes = [c.c_void_p]
        funcs.append((create, destroy))
    return funcs


def once(funcs):
    (pedersen, drop_pedersen), (curve, drop_curve) = funcs
    start = thread_time_ns()
    p = pedersen()
    middle = thread_time_ns()
    q = curve()
    end = thread_time_ns()
    drop_curve(q)
    drop_pedersen(p)
    if not p or not q:
        raise MemoryError("failed to build both tables")
    return [middle-start, end-middle, end-start]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("libraries", type=Path, nargs="+")
    parser.add_argument("--runs", type=int, default=39)
    args = parser.parse_args()
    functions = list(map(bind, args.libraries))
    n = len(functions)
    samples = []
    for i in range(args.runs):
        row = [None] * n
        for slot in range(n):
            j = (i + slot) % n
            row[j] = once(functions[j])
        samples.append(row)
    print(json.dumps(dict(libraries=[sha256(p.read_bytes()).hexdigest() for p in args.libraries],
                          columns=["pedersen_ns", "curve_ns", "combined_ns"], samples=samples)))
