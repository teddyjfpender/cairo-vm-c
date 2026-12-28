#!/usr/bin/env python3
"""Compare ANSI C field operations with unbounded Python integer arithmetic."""
import ctypes as c
import os
from pathlib import Path
from random import Random
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
P = (1 << 251) + (17 << 192) + 1
WORD = 1 << 64


class Felt(c.Structure):
    _fields_ = [("limb", c.c_ulong * 4)]

    def __init__(self, n=0):
        super().__init__((c.c_ulong * 4)(*(n >> (64 * i) for i in range(4))))

    def __int__(self):
        return sum(int(x) << (64 * i) for i, x in enumerate(self.limb))


def library(directory, *names):
    target = Path(directory) / "check.so"
    cmd = shlex.split(os.getenv("CC", "cc"))
    cmd += shlex.split(os.getenv("FIELD_FLAGS", "-O3"))
    cmd += ["-std=c89", "-pedantic-errors", "-Wall", "-Wextra", "-Werror",
            "-fPIC", "-shared", "-Iinclude", "-o", str(target)]
    subprocess.run(cmd + [f"src/{n}.c" for n in names], cwd=ROOT, check=True)
    return c.CDLL(str(target))


def check_product_bounds():
    """Interval check for every signed accumulator in the C89 product."""
    base = 1 << 30
    # Ignore correlations between digits, including the top digit when
    # a value reaches 2^251. This covers both squares and mixed products.
    digits = [base-1]*8 + [2048]
    lo, hi = [0]*17, [0]*17
    for i, x in enumerate(digits):
        for j, y in enumerate(digits):
            hi[i+j] += x*y
    limit = 1 << 63
    assert max(hi) < limit
    for i in range(15, 6, -1):
        hi[i+1] += hi[i] >> 30
        hi[i] = min(hi[i], base-1)
    assert hi[16] < 1 << 23 and max(hi) < limit

    def subtract(index, low, high):
        assert -limit < low <= high < limit
        lo[index] -= high
        hi[index] -= low
        assert -limit < lo[index] <= hi[index] < limit

    for i in range(16, 9, -1):
        assert max(-lo[i], hi[i]) < 1 << 42
        subtract(i-9, lo[i] << 19, hi[i] << 19)
        subtract(i-2, 34*lo[i], 34*hi[i])
    assert max(-lo[9], hi[9]) < 1 << 47
    subtract(1, lo[9] >> 11, hi[9] >> 11)
    subtract(7, 34*lo[9], 34*hi[9])
    subtract(0, 0, 2047 << 19)
    for i in range(8):
        lo[i+1] += lo[i] >> 30
        hi[i+1] += hi[i] >> 30
        assert -limit < lo[i+1] <= hi[i+1] < limit
    assert max(-(lo[8] >> 11), hi[8] >> 11) < 1 << 36


def check_product_words(lib):
    if not hasattr(lib, "test_product_words"):
        return
    rng = Random(0xAD0128)
    words = c.c_ulong * 8
    mul = lib.test_product_words
    mul.argtypes = [c.POINTER(c.c_ulong), c.POINTER(Felt), c.POINTER(Felt)]
    mul.restype = None

    def product(a, b):
        result = words()
        mul(result, a, b)
        return sum(word << (64*i) for i, word in enumerate(result))

    edges = [0, 1, WORD//2, WORD-2, WORD-1]
    edges += [n-1 for n in (WORD**2, WORD**3, WORD**4)] + [P-1, P, P+1]
    pairs = [(x, y) for x in edges for y in edges]
    pairs += [(rng.getrandbits(256), rng.getrandbits(256)) for _ in range(4096)]
    for x, y in pairs:
        a, b = Felt(x), Felt(y)
        assert product(a, b) == x*y
        assert product(a, a) == x*x
    print(f"ADX: {len(pairs)} raw products and squares matched all eight limbs")


def check_divsteps(lib):
    """Replay the signed GCD one bit at a time, without matrix batching."""
    bits = lib.test_div_bits()
    assert bits in (30, 62)
    base = 1 << bits
    width = 251 // bits + 1
    digits = c.c_long * width
    lib.test_divsteps.argtypes = [c.c_int, c.POINTER(digits)]
    lib.test_divsteps.restype = c.c_int

    def expand(value):
        return digits(*[(value >> (i*bits)) % base for i in range(width)])

    def value(row):
        assert all(-base < d < base for d in row)
        return sum(d << (i*bits) for i, d in enumerate(row))

    rng = Random(0xD175)
    divisors = [rng.randrange(1, P) for _ in range(1024)]
    # Zero low digits, complete pending halvings and partial batches.
    divisors += [n for i in range(252) for n in
                 ((1 << i)-1, 1 << i, (1 << i)+1, P-(1 << i)) if 0 < n < P]
    batches = 0
    signs = set()
    for case, b in enumerate(divisors):
        a = (1, P-1, rng.randrange(P))[case % 3]
        delta, f, g = 1, P, b
        state = (digits * 4)(*(expand(n) for n in (f, g, 0, a)))
        while g:
            observed = lib.test_divsteps(delta, state)
            for _ in range(bits):
                if delta > 0 and g % 2:
                    delta, f, g = 1-delta, g, (g-f)//2
                else:
                    delta, g = 1+delta, (g+(g % 2)*f)//2
            u, v, x, y = map(value, state)
            assert (observed, u, v) == (delta, f, g), (a, b, batches)
            assert -P < x < P and -P < y < P
            assert (b*x-a*f) % P == (b*y-a*g) % P == 0
            batches += 1
        assert abs(f) == 1
        signs.add(f)
    assert signs == {-1, 1}
    print(f"divsteps: {batches} batches of {bits} signed steps, "
          f"{len(divisors)} denominators and both final signs passed")


def check(lib):
    check_product_bounds()
    rng = Random(0x218)
    ptr = c.POINTER(Felt)
    for name in ("add", "sub", "mul", "div", "neg"):
        op = getattr(lib, f"felt_{name}")
        op.argtypes = [ptr] * (2 if name == "neg" else 3)
        op.restype = c.c_int if name == "div" else None
    lib.felt_valid.argtypes = [ptr]
    lib.felt_parse.argtypes = [ptr, c.c_char_p]
    lib.felt_hex.argtypes = [c.c_char_p, ptr]
    lib.felt_hex.restype = None

    class Buffer(c.Union):
        _fields_ = [("felt", Felt), ("text", c.c_char * 67)]

    out = c.create_string_buffer(66)
    powers = (1 << k for k in (0, 1, 31, 32, 63, 64, 95, 96, 127, 128,
                               159, 160, 191, 192, 223, 224, 250, 251))
    boundaries = sorted({x for b in powers for d in (-1, 0, 1)
                         for x in (b+d, P-b+d) if 0 <= x < P})
    for x in boundaries + [rng.randrange(P) for _ in range(250)]:
        a = Felt(x)
        assert lib.felt_valid(a)
        lib.felt_hex(out, a)
        assert out.value.decode() == hex(x)
        alias = Buffer(felt=Felt(x))
        lib.felt_hex(c.cast(c.byref(alias), c.c_char_p), alias.felt)
        assert alias.text.decode() == hex(x)
        for raw in (str(x), hex(x), f"0X{x:064X}", f"{x:080d}"):
            got = Felt()
            assert lib.felt_parse(got, raw.encode()) and int(got) == x
        lib.felt_neg(a, a)
        assert int(a) == -x % P
    for bad in (None, b"", b"0x", b"-1", b"+1", b" 1", b"2\n", b"0x 1",
                b"0x-2", b"3.4", b"0xx", b"1z", b"0xc0g", b"0x" + b"f"*128,
                str(P).encode(), hex(P).encode(), str(WORD**4).encode()):
        got = Felt(42)
        assert not lib.felt_parse(got, bad) and int(got) == 42
    # Exercise every significant length and each non-NUL input byte.
    # Failure leaves the previous destination untouched.
    for base, prefix, alphabet, count in (
            (10, b"", b"0123456789", 76),
            (16, b"0x", b"0123456789abcdefABCDEF", 63)):
        for n in range(1, count+2):
            for tail in (b"0", alphabet[-1:]):
                raw = prefix + b"1" + tail*(n-1)
                value = int(raw, base)
                dest = Felt(42)
                assert lib.felt_parse(dest, raw) == (value < P)
                assert int(dest) == (value if value < P else 42)
        for byte in range(1, 256):
            raw = prefix + b"1" + bytes([byte]) + b"0"*17
            dest = Felt(42)
            assert lib.felt_parse(dest, raw) == (byte in alphabet)
            assert int(dest) == (int(raw, base) if byte in alphabet else 42)
        for suffix in (b"", b"1"):
            dest = Felt(42)
            assert lib.felt_parse(dest, prefix + b"0"*4096 + suffix)
            assert int(dest) == int(bool(suffix))
    for x in (P, P+1, P+WORD, P+WORD**2, P+WORD**3, WORD**4-1):
        assert not lib.felt_valid(Felt(x))
        guard = c.create_string_buffer(b"?"*67)
        lib.felt_hex(guard, Felt(x))
        assert guard[66] == b"?" and len(guard.value) <= 65

    pairs = [(a, b) for a in boundaries for b in boundaries]
    # Cover every initial trailing-zero count of the binary division.
    pairs += [(rng.randrange(P), 1 << k) for k in range(252)]
    # Carry chains and a zero correction at every full or partial chunk.
    pairs += [(a, 1 << k) for k in range(252)
              for a in (1, WORD, WORD+1, WORD**3-1, P-2, P-1)]
    # Exercise every low nibble on both sides of the binary difference.
    pairs += [(x, y) for i in range(16) for x in (i, P-1-i)
              for j in range(16) for y in (16+j, P-1-j)]
    pairs += [(rng.randrange(P), rng.randrange(P)) for _ in range(3000)]
    pairs += [(rng.randrange(WORD), rng.randrange(WORD)) for _ in range(100)]
    for _ in range(150):
        a, b = rng.randrange(P), rng.randrange(1 << 32)
        pairs += [(a, b), (b, a), (rng.randrange(1 << 32), b)]
    # The 192-bit by 64-bit product path carries into at most five
    # quotient bits. Include the first values outside each width.
    for a in [(1 << i)+d for i in (96, 128, 160, 187, 191, 192)
              for d in (-1, 0, 1)] + [rng.randrange(1 << 192) for _ in range(128)]:
        for b in (0, 1, (1 << 32)-1, 1 << 32, (1 << 32)+1,
                  WORD-1, WORD, rng.randrange(WORD)):
            pairs.extend(((a, b), (b, a)))
    for x in (0, 1, 3, 5, 1 << 32, WORD-2, WORD-1):
        pairs.extend((x, y) for y in (0, 1, 2, 3, 5, x, x+1))
    for index, (x, y) in enumerate(pairs):
        for op, want in ((lib.felt_add, x+y), (lib.felt_sub, x-y),
                         (lib.felt_mul, x*y),
                         (lib.felt_div, x * pow(y, -1, P) if y else None)):
            a, b = Felt(x), Felt(y)
            dest = (Felt(42), a, b)[index % 3]
            prior = int(dest)
            status = op(dest, a, b)
            if want is None:
                assert status == 0 and int(dest) == prior
            else:
                assert status in (None, 1)
                assert int(dest) == want % P, (op.__name__, x, y, int(dest), want % P)
        if x == y:
            a = Felt(x)
            lib.felt_mul(a, a, a)
            assert int(a) == x*x % P
            a = Felt(x)
            assert lib.felt_div(a, a, a) == int(x != 0)
            assert int(a) == int(x != 0)
    # Check the dedicated same-pointer square against both a distinct
    # equal input and Python. Include repeated carry chains at every
    # boundary of the nine-digit convolution.
    squares = [rng.randrange(P) for _ in range(2048)]
    squares += [n for i in range(30, 251, 30) for n in
                ((1 << i)-1, 1 << i, P-(1 << i), P-(1 << i)+1)]
    for x in squares:
        a, b, out = Felt(x), Felt(x), Felt()
        lib.felt_mul(out, a, b)
        lib.felt_mul(a, a, a)
        assert int(out) == int(a) == x*x % P
    # Force carries into already split high columns, including opposite
    # signs of the last fold. Alternate dense and empty 30-bit digits.
    dense = [(1 << k)-1 for k in (*range(30, 241, 30), 251)]
    alternating = sum(((1 << 30)-1) << k for k in range(0, 240, 60))
    dense += [alternating, alternating << 30, (1 << 251)-1-alternating]
    edges = sorted({n for x in dense for d in (-1, 0, 1)
                    for n in (x+d, P-x+d) if 0 <= n < P})
    products = [(x, y) for x in edges for y in edges]
    products += [(rng.randrange(P), rng.randrange(P)) for _ in range(3000)]
    # Two RC128 operands, including the smallest product above 2^251
    # for each divisor. Both signs of the one-word fold and the first
    # word above its shortcut are checked with all three destinations.
    cap = 1 << 128
    narrow = [WORD, WORD+1, cap//32, cap//2, cap-2, cap-1]
    for y in narrow:
        split = (1 << 251)//y
        for x in [*narrow, split-1, split, split+1]:
            if 0 <= x < cap:
                products.extend([(x, y)]*3)
    products += [(rng.randrange(cap), rng.randrange(cap)) for _ in range(2048)]
    for y in [*(1 << k for k in (32, 53, 54, 55, 58, 63)), WORD-1]:
        for b in (y-1, y, y+1):
            for x in (WORD**3-1, WORD**3, P-1, P-2, rng.randrange(P)):
                products.extend([(x, b), (b, x)]*3)
    for i, (x, y) in enumerate(products):
        a, b = Felt(x), Felt(y)
        dest = (a, b, Felt(42))[i % 3]
        lib.felt_mul(dest, a, b)
        assert int(dest) == x*y % P, (x, y)
    print(f"felt: {len(pairs)} pairs, {len(squares)} squares, "
          f"{len(products)} extra products, bounds, aliases and I/O passed")


if __name__ == "__main__":
    from div_rows import verify

    verify()
    with tempfile.TemporaryDirectory() as scratch:
        check(library(scratch, "felt"))
    with tempfile.TemporaryDirectory() as scratch:
        lib = library(scratch, "../tests/divsteps", "../tests/field_words")
        check_divsteps(lib)
        check_product_words(lib)
