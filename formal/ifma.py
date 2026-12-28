"""Prove the emitted IFMA radix-52 product identity by exact cancellation.

Track one arbitrary SIMD lane. Every operation is lane-wise. Each limb
product is a formal variable. Every high half and arithmetic shift gets
a symbol, and its low half is defined by exact subtraction. The integer
identity must hold even without knowing the values of these symbols.
"""
import argparse
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

from adx import ROOT, P, decode, require

B = 2**52
ZMM = re.compile(r"zmm([0-9]|[12][0-9]|3[01])$")
MEM = re.compile(r"ZMMWORD PTR \[(rdi|rsi|rdx)(?:\+(0x[0-9a-f]+))?\]$")


class Linear:
    """A linear form and an enclosing interval for an integer value."""
    def __init__(self, terms, lo, hi):
        self.terms = {k: v for k, v in terms.items() if v}
        self.lo, self.hi = lo, hi

    def __add__(self, other):
        t = self.terms.copy()
        for k, v in other.terms.items():
            t[k] = t.get(k, 0) + v
        return Linear(t, self.lo+other.lo, self.hi+other.hi)

    def __mul__(self, scalar):
        lo, hi = sorted((scalar*self.lo, scalar*self.hi))
        return Linear({k: v*scalar for k, v in self.terms.items()}, lo, hi)

    def __sub__(self, other):
        return self + other * -1

    def word(self):
        require(-2**63 <= self.lo <= self.hi < 2**63, "signed lane overflow")
        return self

    def split(self):
        # ASR gives floor division, including for a negative cancellation.
        k = ("floor", frozenset(self.terms.items()))
        high = Linear({k: 1}, self.lo//B, self.hi//B)
        low = Linear((self-high*B).terms, 0, B-1)
        return low, high


ZERO = Linear({}, 0, 0)


def combine(columns):
    return sum((x*(B**i) for i, x in enumerate(columns)), ZERO)


def multiply(a, b):
    if isinstance(a, int):
        a, b = b, a
    if isinstance(b, int):
        require(0 <= b < B, "unexpected IFMA constant")
        return a.split()[0] * b
    # Both must be unmodified normalized input digits.
    def index(x):
        ((name, v),) = x.terms.items()
        require(name[0] in ("rsi", "rdx") and v == 1 and 0 <= x.lo <= x.hi < B,
                "unexpected IFMA product input")
        return name
    key = ("mul", tuple(sorted((index(a), index(b)))))
    return Linear({key: 1}, 0, (B-1)**2)


def address(arg):
    m = MEM.fullmatch(arg)
    require(m, "unsupported vector address " + arg)
    offset = int(m[2] or "0", 16)
    require(0 <= offset <= 256 and offset % 64 == 0, "out-of-range vector")
    return m[1], offset//64


def check(code, square):
    values, stored, digits = {}, {}, []
    inputs = {(r, i): Linear({(r, i): 1}, 0, B-1)
              for r in (("rsi",) if square else ("rsi", "rdx")) for i in range(5)}

    def read(arg):
        if ZMM.fullmatch(arg):
            return values[arg]
        require(not stored, "input load after result store")
        return inputs[address(arg)]

    for line in code:
        if line == "vzeroupper":
            require(len(stored) == 5, "early vzeroupper")
            values.clear()
            continue
        require(len(line.split(None, 1)) == 2, line)
        op, rest = line.split(None, 1)
        args = rest.split(",")
        d = args[0]
        if op == "movabs":
            require(d in ("rax", "rcx", "r8", "r9", "r10", "r11"), line)
            values[d] = int(args[1], 16)
            continue
        if op in ("vpxor", "vpxord", "vpxorq") and args == [d, d, d]:
            # VEX/EVEX zeroes the upper lanes.
            require(re.fullmatch("[xyz]mm[0-9]+", d), line)
            values["z"+d[1:]] = ZERO
            continue
        if op in ("vmovdqa64", "vmovdqu64", "vmovdqa32", "vmovdqu32"):
            if ZMM.fullmatch(d):
                values[d] = read(args[1])
            else:
                reg, index = address(d)
                require(reg == "rdi" and index not in stored, "unexpected store")
                stored[index] = read(args[1])
            continue
        require(ZMM.fullmatch(d), line)
        if op == "vpbroadcastq":
            require(isinstance(values[args[1]], int), line)
            values[d] = values[args[1]]
            continue
        a = read(args[1])
        if op == "vpsraq":
            require(int(args[2], 16) == 52, line)
            lo, result = a.split()
            digits.append(lo)
        else:
            b = read(args[2])
            if op == "vpaddq":
                result = a+b
            elif op == "vpsubq":
                result = a-b
            elif op in ("vpmadd52luq", "vpmadd52huq"):
                lo, hi = multiply(a, b).split()
                result = values[d] + (lo if op == "vpmadd52luq" else hi)
            else:
                raise ValueError("unsupported instruction " + line)
        values[d] = result.word()

    require(len(digits) == len(stored) == 5, "missing digit")
    out = [stored[i] for i in range(5)]
    require(all(0 <= x.lo <= x.hi < 14*B for x in out), "column bound")
    t = ZERO
    for i in range(5):
        for j in range(5):
            t += multiply(inputs["rsi", i], inputs["rsi" if square else "rdx", j])*B**(i+j)
    require((combine(out)*B**5 - t - combine(digits)*P).terms == {},
            "incorrect Montgomery identity")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cc", default="gcc")
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        obj = Path(tmp) / "ifma.o"
        cmd = shlex.split(args.cc) + ["-O3", "-march=x86-64", "-mavx512f", "-mavx512dq",
                                      "-mavx512ifma", "-DCVM_USE_INT128", "-DCVM_USE_SIMD",
                                      "-Isrc", "-Iinclude", "-c", "formal/ifma.c", "-o", str(obj)]
        subprocess.run(cmd, cwd=ROOT, check=True)
        asm = subprocess.check_output(["objdump", "-d", "-M", "intel",
                                       "--no-show-raw-insn", obj], text=True)
    for name, code in decode(asm, ("prod8", "sqr8")).items():
        check(code, name == "sqr8")
        bad = code[:]
        i = next(i for i, op in enumerate(code) if op.startswith("vpmadd52luq"))
        bad[i] = bad[i].replace("vpmadd52luq", "vpmadd52huq")
        try:
            check(bad, name == "sqr8")
        except ValueError as err:
            require(str(err) == "incorrect Montgomery identity", "unexpected mutation verdict")
        else:
            raise ValueError("half-product substitution escaped")
        print(name, len(code), "instructions, identity and bounds checked, mutation rejected")


if __name__ == "__main__":
    main()
