"""Check six-word EvalCircuit arithmetic against C and Python integers.

Run python3 -B blood/stack/circuit_parity.py after building build/libcvm.so.
Only the temporary driver has direct access to the internal arithmetic.
"""
import argparse
import ctypes as c
import math
import random
import shutil
import subprocess
import tempfile
from pathlib import Path

from hint_parity import SRC, WORD, check, digits, integer

ROW = WORD * 6
DRIVER = """
priv fn circuit_operand(mut r: Reader) -> WitnessNat fails { Fault } {
    let x = WitnessNat {}
    for i in 0u64..3 {
        let word = take_word(mut r)?
        x.d[2 * i] = word.a
        x.d[2 * i + 1] = word.b
    }
    x
}

priv fn circuit_parity(path: str) needs { std.sys.Fs } fails { Fault } {
    let r = Reader { data: load_words(path)? }
    while r.pos < r.data.len() {
        let p = circuit_operand(mut r)?
        let a = circuit_operand(mut r)?
        let b = circuit_operand(mut r)?
        let sum = gate_residue(false, p, a, b)?
        let product = gate_residue(true, p, a, b)?
        if !nat_same(sum, circuit_operand(mut r)?) || !nat_same(product, circuit_operand(mut r)?) { fail .Assertion }
        let (g, inv) = nat_extended(b, p)?
        if !nat_same(g, circuit_operand(mut r)?) { fail .Assertion }
        if nat_same(g, nat_word(1)) && !nat_same(inv, circuit_operand(mut r)?) { fail .Assertion }
    }
}
"""


def cases(count):
    largest = 2**384 - 1
    yield largest, largest, largest
    yield largest, largest - 1, largest - 1
    yield largest, 1, 0
    yield 4 << 64, 1, (2 << 64) + 1
    yield 2, largest, largest
    rng = random.Random(0x43495243554954)
    for i in range(count):
        bits = (256, 384, rng.randrange(2, 385))[i % 3]
        p = max(2, rng.getrandbits(bits))
        yield p, rng.getrandbits(bits), rng.getrandbits(bits)


def vector(lib, p, a, b):
    inputs = [ROW(*digits(x, 6, 64)) for x in (p, a, b)]
    yield from (p, a, b)
    for mul, expected in enumerate(((a + b) % p, a * b % p)):
        out = ROW()
        check(lib.cvm_mod_eval(mul, out, *inputs) == 1 and integer(out) == expected)
        yield expected
    g = math.gcd(b, p)
    yield g
    if g == 1:
        yield pow(b, -1, p)


def main(count):
    lib = c.CDLL(str(SRC.parent / "build/libcvm.so"))
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for path in SRC.glob("*.blood"):
            shutil.copyfile(path, root / path.name)
        main_file = root / "main.blood"
        source = main_file.read_text()
        anchor = '    if args[0] == "witness"'
        if source.count(anchor) != 1:
            raise ValueError("update circuit driver anchor")
        source = source.replace(anchor, '    if args[0] == "circuit" { return circuit_parity(args[1])? }\n' + anchor)
        main_file.write_text(source + DRIVER)
        subprocess.run(["blood", "build", "--release", "--opt", "3", "-o", "driver"], cwd=root, check=True)
        with (root / "inputs").open("w") as f:
            for total, args in enumerate(cases(count), 1):
                for value in vector(lib, *args):
                    for limb in digits(value, 3, 128):
                        f.write(f"{limb:#x}\n")
        subprocess.run([root / "driver", "circuit", "inputs"], cwd=root, check=True)
    print(f"Matched {total} AddMod and MulMod cases with C and Python, gcd and unit inverses with Python.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--count", type=int, default=4096)
    args = parser.parse_args()
    if args.count < 1:
        parser.error("need at least one random case")
    main(args.count)
