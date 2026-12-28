"""Cross-check Blood arithmetic hints against C and Python with public test data.

Build the C shared library with make, then run python3 -B blood/stack/hint_parity.py.
Only a temporary copy of the Blood executable exposes the internal arithmetic.
"""
import argparse
import ctypes as c
from math import gcd, isqrt
from pathlib import Path
import random
import shutil
import subprocess
import tempfile

SRC = Path(__file__).resolve().parents[1]
MASK = 2**128 - 1
WORD = c.c_uint64
FELT = WORD * 4
DRIVER = """
priv fn parity_input(mut r: Reader, n: u64) -> WitnessNat fails { Fault } {
    let x = WitnessNat {}
    for i in 0..n {
        let word = take_word(mut r)?
        x.d[2 * i] = word.a
        x.d[2 * i + 1] = word.b
    }
    x
}

priv fn arithmetic_parity(path: str) needs { std.sys.Fs } fails { Fault } {
    let r = read_image(path)?
    while !finished(mut r) {
        let dividend = take_word(mut r)?
        let divisor = take_word(mut r)?
        let (quotient, remainder) = divmod_word(dividend, divisor)?
        if quotient != take_word(mut r)? || remainder != take_word(mut r)? { fail .Assertion }
        let x = parity_input(mut r, 6)?
        let y = parity_input(mut r, 3)?
        let (q, rem) = nat_div(x, y)?
        if !nat_same(q, parity_input(mut r, 6)?) || !nat_same(rem, parity_input(mut r, 3)?) { fail .Assertion }
        let b = parity_input(mut r, 2)?
        let n = parity_input(mut r, 2)?
        let (g, s, t) = inverse_witness(b, n)?
        if !nat_same(g, parity_input(mut r, 2)?) || !nat_same(s, parity_input(mut r, 2)?) ||
            !nat_same(t, parity_input(mut r, 2)?) { fail .Assertion }
        let (root, diff) = integer_sqrt(Felt { a: b.d[0], b: b.d[1], c: b.d[2], d: b.d[3] })
        if root != take_word(mut r)? || diff != take_word(mut r)? { fail .Assertion }
    }
}
"""


def check(ok):
    if not ok:
        raise ValueError("C arithmetic does not match the integer reference")


def digits(x, width, bits):
    mask = 2**bits - 1
    return [(x >> (bits * i)) & mask for i in range(width)]


def integer(row):
    return sum(w << (64 * i) for i, w in enumerate(row))


def felt(x):
    return FELT(*digits(x, 4, 64))


def vector(lib, rng, i):
    prime = 2**251 + 17 * 2**192 + 1
    divisors = [1, 2, 2**64 - 1, 2**64, 2**96, 2**128, prime - 1]
    dividend = prime - 1 if i < len(divisors) else rng.randrange(prime)
    divisor = (divisors[i] if i < len(divisors) else
               max(1, rng.getrandbits(rng.randrange(1, 252))))
    yield from (dividend, divisor, *divmod(dividend, divisor))
    # Both normalized and unnormalized divisors, including leading zero words.
    x = rng.getrandbits(rng.randrange(1, 769))
    y = max(1, rng.getrandbits(rng.randrange(1, 385)))
    a = (WORD * 12)(*digits(x, 12, 64))
    d = (WORD * 6)(*digits(y, 6, 64))
    q, r = (WORD * 12)(), (WORD * 6)()
    check(lib.cvm_divrem_n(q, r, a, 12, d, 6) == 1)
    check((integer(q), integer(r)) == divmod(x, y))
    yield from digits(x, 6, 128)
    yield from digits(y, 3, 128)
    yield from digits(integer(q), 6, 128)
    yield from digits(integer(r), 3, 128)

    edge = [(0, 1), (0, 16), (0, 15), (1, 1), (MASK**2, MASK), (2**256 - 1, 2**256 - 2)]
    b, n = edge[i] if i < len(edge) else (rng.getrandbits(256), max(1, rng.getrandbits(256)))
    inputs = [b & MASK, b >> 128, n & MASK, n >> 128]
    values = (FELT * 4)(*map(felt, inputs))
    outputs = (FELT * 6)()
    mask = lib.cvm_invmod256(outputs, values)
    g = gcd(b, n)
    if n == 1:
        expected = (1, b, 1)
    elif g == 1:
        inv = pow(b, -1, n)
        expected = (0, inv, (b * inv - 1) // n)
    else:
        g = g if g % 2 else 2
        expected = (g, b // g, n // g)
    check(mask == (61 if expected[0] == 0 else 63))
    check([integer(s) for s in outputs] == [h for z in expected for h in digits(z, 2, 128)])
    yield from inputs
    yield from map(integer, outputs)
    roots = (FELT * 5)()
    check(lib.cvm_isqrt256(roots, values) == 1)
    root = integer(roots[0]) + (integer(roots[1]) << 64)
    rem = integer(roots[2]) + (integer(roots[3]) << 128)
    check(root == isqrt(b) and rem == b - root**2 and integer(roots[4]) == (2 * root - rem > MASK))
    yield root
    yield rem


def main(count):
    lib = c.CDLL(str(SRC.parent / "build/libcvm.so"))
    rng = random.Random(0x434149524F)
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for path in SRC.glob("*.blood"):
            shutil.copyfile(path, root / path.name)
        main_file = root / "main.blood"
        source = main_file.read_text()
        anchor = '    if args[0] == "witness"'
        if source.count(anchor) != 1:
            raise ValueError("update arithmetic driver anchor")
        source = source.replace(anchor, '    if args[0] == "arithmetic" { return arithmetic_parity(args[1])? }\n' + anchor)
        main_file.write_text(source + DRIVER)
        subprocess.run(["blood", "build", "--release", "--opt", "3", "-o", "driver"], cwd=root, check=True)
        with (root / "inputs").open("w") as f:
            for i in range(count):
                for x in vector(lib, rng, i):
                    f.write(f"{x:#x}\n")
        subprocess.run([root / "driver", "arithmetic", "inputs"], cwd=root, check=True)
    print(f"Matched Python for {count} felt divisions, C and Python for {count} divisions, {count} inverses and {count} integer roots.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--count", type=int, default=4096)
    args = parser.parse_args()
    if args.count < 6:
        parser.error("need at least six edge cases")
    main(args.count)
