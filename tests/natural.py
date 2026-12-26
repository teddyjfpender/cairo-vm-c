"""Check all native multiplication widths, carry chains and aliased results."""
from pathlib import Path
from random import Random
import ctypes as c

Word = c.c_ulong
Words = Word * 12
MASK = 2**64 - 1
mul = c.CDLL(str(Path(__file__).resolve().parents[1] / "build/libcvm.so")).cvm_nat_mul
mul.argtypes = [c.POINTER(Word)] * 3 + [c.c_int]
mul.restype = None


def limbs(x, n):
    # A nonzero tail catches both excess reads and incomplete stores.
    return Words(*((x >> (64*i)) & MASK if i < n else MASK for i in range(12)))


def cases(rng, n):
    for i in range(0, 64*n+1, 32):
        for j in range(0, 64*n+1, 32):
            yield 2**i-1, 2**j-1
            yield rng.getrandbits(i), rng.getrandbits(j)
    for _ in range(600):
        yield rng.getrandbits(n*64), rng.getrandbits(n*64)


def main():
    rng = Random(218)
    total = 0
    for n in range(1, 7):
        for x, y in cases(rng, n):
            expected = list(limbs(x*y, 2*n))
            for alias in range(3):
                a, b = limbs(x, n), limbs(y, n)
                out = [limbs(0, 0), a, b][alias]
                mul(out, a, b, n)
                if list(out) != expected:
                    raise AssertionError((n, x, y, alias, expected, list(out)))
                total += 1
    print(f"natural: {total} products across 1..6 words and both alias directions passed")


if __name__ == "__main__":
    main()
