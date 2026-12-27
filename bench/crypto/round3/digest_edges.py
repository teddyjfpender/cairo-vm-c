"""Run on POSIX with Python 3.9+ and blake3 installed.

    python3 bench/crypto/round3/digest_edges.py build/libcvm.so

End every input immediately before a protected page. A SIMD load past
the end, even one that discards the extra lanes, will fault. Place the
output at the same boundary so that it overlaps the end of the input.
Run separately for each portable or SIMD library under test.
"""
import argparse
import ctypes as c
import hashlib
import mmap
from pathlib import Path
import random

from blake3 import blake3


def check(lib, buf, data):
    limit = len(data)
    end = c.addressof(c.c_char.from_buffer(buf)) + limit
    protect = c.CDLL(None, use_errno=True).mprotect
    protect.argtypes = [c.c_void_p, c.c_size_t, c.c_int]
    if protect(end, mmap.PAGESIZE, 0):
        raise OSError(c.get_errno(), "mprotect")
    buf[:limit] = data
    lengths = set(range(5 * 1024 + 1))
    for chunks in [*range(5, 130), 255, 256, 257, 1023, 1024]:
        lengths.update(chunks * 1024 + delta for delta in [-1, 0, 1])
    for name, oracle, size in [
        ("blake3", blake3, 32), ("sha3_256", hashlib.sha3_256, 32),
        ("shake128", hashlib.shake_128, 509), ("shake256", hashlib.shake_256, 509),
    ]:
        f = getattr(lib, "cvm_" + name)
        f.restype = None
        shake = name.startswith("shake")
        params = [c.c_void_p, c.c_size_t]
        f.argtypes = (params if shake else [c.c_void_p]) + params
        for n in sorted(lengths):
            src = end - n if n else None
            digest = oracle(data[limit-n:])
            if shake:
                f(end-size, size, src, n)
                want = digest.digest(size)
            else:
                f(end-size, src, n)
                want = digest.digest()
            if buf[limit-size:limit] != want:
                raise ValueError((name, n))
            buf[limit-size:limit] = data[limit-size:]
        print(f"{name} passed {len(lengths)} guard page checks")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path)
    args = parser.parse_args()
    payload = random.Random(13).randbytes(2**20 + mmap.PAGESIZE)
    with mmap.mmap(-1, len(payload) + mmap.PAGESIZE) as mapping:
        check(c.CDLL(str(args.library.resolve())), mapping, payload)
