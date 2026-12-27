"""Check Stark ECDSA in one or more builds using public test data only.

Pass the portable and tuned .so files together to exercise mismatched tables.
The optional --baseline library needs only the public cvm_ecdsa entry point.
"""
import argparse
import ctypes as c
from pathlib import Path
import random
import secrets
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests"))
from ecdsa import vectors, VECTORS
from field import Felt, P

G = (0x1ef15c18599971b7beced415a40f0c7deacfd9b0d1819e03d723d8bc943cfca,
     0x5668060aa49730b7be4801df46ec62de53ecd11abe43a32873000c36e8dc1f)
N = 0x800000000000010ffffffffffffffffb781126dcae7b2321e66a241adc64d2f
BETA = (G[1]**2 - G[0]**3 - G[0]) % P
BOUND = 1 << 251


def add(a, b):
    if a is None:
        return b
    if b is None:
        return a
    x, y = a
    u, v = b
    if a == b:
        slope = (3*x*x + 1) * pow(2*y, -1, P) % P
    elif x == u:
        return None
    else:
        slope = (v-y) * pow(u-x, -1, P) % P
    z = (slope*slope - x - u) % P
    return z, (slope*(x-z) - y) % P


def fixtures(seed):
    rng = random.Random(seed)
    powers = [G]
    for _ in range(251):
        powers.append(add(powers[-1], powers[-1]))

    def point(k):
        out = None
        for i, power in enumerate(powers):
            if k >> i & 1:
                out = add(out, power)
        return out

    def expected(d, msg, r, s):
        # d is the known fixture scalar for the *smaller* y lift.
        # Check the sum before the difference, stopping on infinity.
        if not (0 < r < BOUND and 0 < s < BOUND):
            return False
        w = pow(s, -1, N)
        if w >= BOUND:
            return False
        for sign in (1, -1):
            q = point((msg + sign*r*d)*w % N)
            if q is None:
                return False
            if q[0] == r:
                return True
        return False

    rows = vectors(VECTORS / "Ecdsa.lean")
    edge = (0, 1, 2, 3, BOUND-1, BOUND-2, 1 << 192)
    for i in range(160):
        d = rng.randrange(1, N)
        x, y = point(d)
        msg = edge[i] if i < len(edge) else rng.randrange(BOUND)
        while True:
            # Deterministic, public fixtures. Never use this RNG for keys.
            nonce = rng.randrange(1, N)
            r = point(nonce)[0]
            s = (msg + r*d) * pow(nonce, -1, N) % N
            if 0 < r < BOUND and 0 < s < BOUND and pow(s, -1, N) < BOUND:
                break
        if y > P-y:
            d = N-d
        rows.append(((x, msg, r, s), True))
        for args in ((msg ^ 1, r, s), (msg, r ^ 1, s), (msg, r, s ^ 1)):
            rows.append(((x, *args), expected(d, *args)))
    for _ in range(250):
        # Euler's criterion certifies the key has no y coordinate.
        x = rng.randrange(P)
        while pow(x**3 + x + BETA, (P-1)//2, P) != P-1:
            x = rng.randrange(P)
        rows.append(((x, *(rng.randrange(1, BOUND) for _ in range(3))), False))
    for i in range(4):
        for bad in (P, 1 << 252, (1 << 256)-1):
            row = list(rows[0][0])
            row[i] = bad
            rows.append((tuple(row), False))
    return rows


def verify(path, rows, tables=None):
    lib = c.CDLL(str(path.resolve()))
    lib.cvm_ecdsa.argtypes = [c.POINTER(Felt)] * 4
    if tables is not None:
        lib.cvm_ecdsa_fast.argtypes = lib.cvm_ecdsa.argtypes + [c.c_void_p]
    for i, (args, want) in enumerate(rows):
        fields = list(map(Felt, args))
        if lib.cvm_ecdsa(*fields) != want:
            raise ValueError((path, i, "direct", args, want))
        for j, table in enumerate(tables or ()):
            if lib.cvm_ecdsa_fast(*fields, table) != want:
                raise ValueError((path, i, "table", j, args, want))
    print(path, "passed", len(rows), "vectors", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seed", type=int, default=secrets.randbits(64))
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("libs", nargs="*", type=Path, default=[Path("build/libcvm.so")])
    args = parser.parse_args()
    print("seed", args.seed, flush=True)
    cases = fixtures(args.seed)
    if args.baseline:
        verify(args.baseline, cases)
    tables = []
    try:
        for path in args.libs:
            lib = c.CDLL(str(path.resolve()))
            lib.cvm_curve_table_new.restype = c.c_void_p
            lib.cvm_curve_table_free.argtypes = [c.c_void_p]
            lib.cvm_curve_table_free.restype = None
            t = lib.cvm_curve_table_new()
            if not t:
                raise MemoryError(path)
            tables.append((lib, t))
        for path in args.libs:
            verify(path, cases, [None, *(t for _, t in tables)])
    finally:
        for lib, table in tables:
            lib.cvm_curve_table_free(table)
