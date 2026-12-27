"""Compare the actual short-add and correction helpers with Python integers."""
import ctypes as c
from pathlib import Path
from random import Random
import shlex
import subprocess
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[3]
WRAPPER = """
#include "specialize.h"
#include "residue.h"
void sum_of(Felt *r, const Felt *x, const Felt *y) { cvm_felt_result(r,x,y,1); }
void sub(Fe *r, const Fe *x, const Fe *y, Word k) { fe_sub(r,x,y,k); }
void tidy(Fe *r) { fe_tidy(r); }
"""
F = c.c_ulong * 4
P = (1 << 251) + (17 << 192) + 1
B = 1 << 64
M = B**4
rng = Random(424242)


def limbs(n):
    return F(*(n >> (64*i) & (B-1) for i in range(4)))


def expect(out, value):
    actual = sum(x << (64*i) for i, x in enumerate(out))
    if actual != value:
        raise ValueError((actual, value))


def aliases(f, a, b, result, *args):
    for target in range(3):
        cells = [F(), limbs(a), limbs(b)]
        f(cells[target], cells[1], cells[2], *args)
        expect(cells[target], result)


def check(lib):
    ptr = c.POINTER(F)
    for f, args in [(lib.sum_of, [ptr]*3), (lib.sub, [ptr]*3+[c.c_ulong]), (lib.tidy, [ptr])]:
        f.argtypes, f.restype = args, None
    edges = [0, 1, 2, P-1, P-2]
    for bit in (32, 63, 64, 127, 128, 191, 192, 193, 250):
        edges.extend([(1 << bit)+d for d in (-1, 0, 1)])
    for x in edges:
        for y in edges:
            aliases(lib.sum_of, x, y, (x+y) % P)
    for i in range(10000):
        bound = B**3 if i % 2 else P
        x, y = rng.randrange(bound), rng.randrange(bound)
        aliases(lib.sum_of, x, y, (x+y) % P)
    # Target every carry and borrow depth. For subtraction the
    # intermediate difference can wrap, and so can the correction.
    for k in range(32):
        for i in range(4):
            for d in (-1, 0, 1):
                x = ((k << 251) + (B**i if i else 0) + k+d) % M
                q = x >> 251
                z = limbs(x)
                lib.tidy(z)
                expect(z, x-max(0, q-1)*P)
                diff = ((B**(i+1))-k+d) % M
                y = rng.randrange(M)
                aliases(lib.sub, (diff+y) % M, y, (diff+k*P) % M, k)
    for _ in range(10000):
        x, y, k = rng.randrange(M), rng.randrange(M), rng.randrange(32)
        z = limbs(x)
        lib.tidy(z)
        expect(z, x-max(0, (x >> 251)-1)*P)
        aliases(lib.sub, x, y, (x-y+k*P) % M, k)
    print("33072 additions, 31152 residue subtractions and 10384 tidies passed")


if __name__ == "__main__":
    cc, cpp, flags, _ = (ROOT/"build/.flags").read_text().splitlines()
    options = shlex.split(" ".join((cc, cpp, flags)))
    if "-DCVM_USE_INT128" not in options:
        raise SystemExit("build the tuned library with -DCVM_USE_INT128 first")
    with TemporaryDirectory() as directory:
        obj = Path(directory)/"limbs.so"
        subprocess.run([*options, "-Isrc", "-std=c89", "-pedantic-errors", "-fPIC",
                        "-shared", "-x", "c", "-", "-x", "none", ROOT/"build/libcvm.so",
                        "-o", obj], input=WRAPPER, text=True, cwd=ROOT, check=True)
        check(c.CDLL(str(obj)))
