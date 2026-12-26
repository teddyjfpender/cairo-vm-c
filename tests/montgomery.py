"""Independent integer oracle for the actual kernels modeled in lean_montgomery.lean."""
import argparse
import ctypes as c
import os
from pathlib import Path
from random import Random
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
B = 1 << 64
W = B**4
P = (1 << 251) + 17 * (1 << 192) + 1
NEG_INV = -pow(P, -1, W) % W
RADIX_SQUARE = W*W % P
RADIX_INV = pow(W, -1, P)
Word = c.c_ulong
Felt = Word * 4
Ptr = c.POINTER(Felt)


def build(directory, name, extra=()):
    cmd = shlex.split(os.environ.get("CC", "cc"))
    cmd += shlex.split(os.environ.get("FIELD_FLAGS", "-O3"))
    cmd += ["-std=c89", "-pedantic-errors", "-Wall", "-Wextra", "-Werror",
            "-Iinclude", "-fPIC", *extra]
    source = "tests/montgomery.c"
    obj = str(directory / (name + ".o"))
    target = str(directory / (name + ".so"))
    subprocess.run(cmd + ["-DTEST_CARRY", "-c", source, "-o", obj], check=True, cwd=ROOT)
    subprocess.run(cmd + [source, obj, "-shared", "-o", target], check=True, cwd=ROOT)
    lib = c.CDLL(target)
    lib.check_carries.argtypes = [c.POINTER(Word), Word, Word, Word]
    lib.check_carries.restype = None
    lib.check_product.argtypes = [Ptr, Ptr, Ptr]
    lib.check_field.argtypes = [Ptr, Ptr, Ptr]
    lib.check_field.restype = None
    if lib.check_mode():
        lib.check_boundary.argtypes = [Ptr, Ptr, Ptr]
        lib.check_linear.argtypes = [Ptr, Ptr, Ptr, Ptr]
    return lib


def limbs(n):
    return Felt(*(n >> (64*i) & (B-1) for i in range(4)))


def number(x):
    return sum(int(v) << (64*i) for i, v in enumerate(x))


def check_carries(lib):
    edge = [0, 1, 2, 3, B//2-1, B//2, B-3, B-2, B-1]
    pairs = [(a,b) for a in edge for b in edge]
    rng = Random(0xADC)
    for _ in range(1024):
        a = rng.randrange(B)
        pairs.extend([(a,a), (a,B-1-a), (a,rng.randrange(B))])
    out = Felt()
    for a, b in pairs:
        for bit in (0,1):
            lib.check_carries(out, a, b, bit)
            total, diff = a+b+bit, a-b-bit
            expected = [total%B, total//B, diff%B, int(diff < 0)]
            if list(out) != expected:
                raise AssertionError(("carry", a, b, bit, expected, list(out)))
    return 2*len(pairs)


def vectors():
    # Explicitly hit each 64-bit boundary, all possible multiples of p,
    # and both places where the raw reduction can discard a ninth word.
    edge = {0, 1, 2, W-1, W-2, W-B**3}
    for bit in (63, 64, 127, 128, 191, 192, 251, 255):
        edge.update((1 << bit) + d for d in (-1,0,1))
    for k in range(1,32):
        edge.update(k*P + d for d in (-1,0,1))
    edge = sorted(edge)
    for a in edge:
        for b in edge:
            yield a, b
    rng = Random(0xAD05)
    for _ in range(4096):
        yield rng.randrange(W), rng.randrange(W)


def raw(x, carries):
    # One full-width modulo operation, independent of C's sparse cancellation.
    m = x * NEG_INV % W
    q, rem = divmod(x + m*P, W)
    if rem:
        raise AssertionError(("nonintegral reduction", x))
    if q >= W:
        first = x + (m % B**3)*P
        carries.add("first" if first >= W*W else "last")
    return q % W


def check(lib):
    mode = lib.check_mode()
    name = ["canonical C", "wide C", "BMI2/ADX"][mode]
    flags = check_carries(lib)
    carries = set()
    out = (Felt*3)()
    count = 0
    checked = set()
    for a, b in vectors():
        x, y = a % P, b % P
        expected = (x*y % P, x*x % P)
        lib.check_field(out, limbs(x), limbs(y))
        got = (number(out[0]), number(out[1]))
        if got != expected:
            raise AssertionError((name, "field", a, b, expected, got))

        if mode and a not in checked:
            if not lib.check_boundary(out, limbs(x), limbs(a)):
                raise AssertionError((name, "conversion alias", a))
            expected = (raw(x*RADIX_SQUARE, carries), a * RADIX_INV % P)
            got = (number(out[0]), number(out[1]))
            if got != expected:
                raise AssertionError((name, "conversion", a, expected, got))
            checked.add(a)

        if mode:
            x, y = a % (3*P), b % (5*P)
            zero = lib.check_linear(out, limbs(x), limbs(y), limbs(a))
            plus, minus, tidy = map(number, out)
            if (zero != int(a % P == 0) or plus != x+y or minus != x+5*P-y or
                    tidy >= 2*P or tidy % P != a % P):
                raise AssertionError((name, "linear", a, b, list(map(number, out)), zero))
            x, y = a, b
            expected = (raw(x*y, carries), raw(x*x, carries))
        if not lib.check_product(out, limbs(x), limbs(y)):
            raise AssertionError((name, "alias or C disagreement", a, b))
        got = (number(out[0]), number(out[1]))
        if got != expected:
            raise AssertionError((name, "product", a, b, expected, got))
        count += 1
    if mode and carries != {"first","last"}:
        raise AssertionError(("missing carry case", carries))
    conversions = f", {len(checked)} conversions" if checked else ""
    print(f"{name}: {flags} carry/borrow cases{conversions} and "
          f"{count} product, square and alias pairs passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--require-adx", action="store_true",
                        help="fail if the requested build did not enable the ADX path")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        lib = build(directory, "selected")
        if args.require_adx and lib.check_mode() != 2:
            parser.error("ADX is disabled in FIELD_FLAGS or unsupported by the build target")
        check(lib)
        if lib.check_mode() == 2:
            # Check the same compiler flags with only hand-written assembly disabled.
            check(build(directory, "wide", ["-DCVM_NO_ASM"]))


if __name__ == "__main__":
    main()
