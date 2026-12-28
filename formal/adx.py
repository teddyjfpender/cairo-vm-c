"""Check emitted ADX product and REDC kernels by symbolic execution.

The trusted base includes GNU objdump, this SysV/x86-64 subset and Z3.
The solver sees linear arithmetic. Each distinct limb product is replaced
by a shared, bounded, otherwise arbitrary integer. This relaxes the inputs
and leaves the schoolbook expression exact for every actual product.
"""
import argparse
from ctypes import CDLL, c_char_p, c_void_p
from ctypes.util import find_library
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
B = 1 << 64
R = B**4
HIGH = 2**59 + 17
P = 1 + HIGH*B**3
PRESERVED = "rbx rbp r12 r13 r14 r15".split()
REG = re.compile(r"r(?:[abcd]x|[sd]i|bp|8|9|1[0-5])$")
MEM = re.compile(r"QWORD PTR \[(\w+)([+-]0x[0-9a-f]+)?\]$")
NAMES = ("multiply", "square", "mont_mul", "mont_sqr")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def solve(query):
    z = CDLL(find_library("z3") or "libz3.so.4")
    z.Z3_mk_config.restype = c_void_p
    z.Z3_mk_context.argtypes = [c_void_p]
    z.Z3_mk_context.restype = c_void_p
    z.Z3_del_config.argtypes = z.Z3_del_context.argtypes = [c_void_p]
    z.Z3_del_config.restype = z.Z3_del_context.restype = None
    evaluate = z.Z3_eval_smtlib2_string
    evaluate.argtypes = [c_void_p, c_char_p]
    evaluate.restype = c_char_p
    config = z.Z3_mk_config()
    ctx = z.Z3_mk_context(config)
    z.Z3_del_config(config)
    try:
        return evaluate(ctx, query.encode()).decode().split()
    finally:
        z.Z3_del_context(ctx)


def disassemble(cc, register):
    with tempfile.TemporaryDirectory() as tmp:
        obj = Path(tmp) / "adx.o"
        cmd = shlex.split(cc) + ["-O3", "-fno-tree-vectorize", "-mno-sse",
                                 "-mno-avx", "-madx", "-mbmi2", "-DCVM_USE_INT128",
                                 "-Isrc", "-Iinclude", "-c", "formal/adx.c", "-o", str(obj)]
        if register:
            cmd.append("-DCVM_ADX_REG_INPUTS")
        subprocess.run(cmd, cwd=ROOT, check=True)
        asm = subprocess.check_output(["objdump", "-d", "-M", "intel",
                                       "--no-show-raw-insn", obj], text=True)
    return decode(asm, NAMES)


def decode(asm, names):
    kernels = {}
    name = None
    for line in asm.splitlines():
        label = re.fullmatch(r"[0-9a-f]+ <(\w+)>:", line)
        if label:
            require(name is None, "unterminated function")
            if label[1] in names:
                name = label[1]
                require(name not in kernels, "duplicate function")
                kernels[name] = []
        elif name and line.strip():
            match = re.fullmatch(r"\s*[0-9a-f]+:\s+(.+)", line)
            require(match, line)
            insn = match[1].strip()
            if insn == "endbr64" and not kernels[name]:
                continue
            if insn == "ret":
                name = None
            else:
                kernels[name].append(insn)
    require(name is None and set(kernels) == set(names), "missing function or ret")
    return kernels


def weighted(terms):
    return "(+ " + " ".join(f"(* {factor} {v})" for factor, v in terms) + ")"


def join(words):
    return weighted((B**i, w) for i, w in enumerate(words))


class Machine:
    def __init__(self, name):
        self.mont = name.startswith("mont")
        self.square = name in ("square", "mont_sqr")
        self.smt = ["(set-logic QF_LIA)", "(set-option :timeout 15000)"]
        self.flags = []
        self.used = set()
        self.mem = {}
        self.high = {"0": 0, str(HIGH): HIGH}
        self.reg = {r: "saved_" + r for r in PRESERVED}
        self.reg.update(rdi="out", rsi="a")
        if not self.square:
            self.reg["rdx"] = "b"
        self.sp = 0
        self.cf = self.of = None
        self.q = []
        self.products = {}
        for base in ("a",) if self.square else ("a", "b"):
            for i in range(4):
                self.mem[base, i] = self.fresh()
        terms = []
        for i in range(4):
            for j in range(4):
                a = self.mem["a", i]
                b = self.mem["a" if self.square else "b", j]
                key = tuple(sorted((a, b)))
                if key not in self.products:
                    self.products[key] = self.fresh((B-1)**2)
                terms.append((B**(i+j), self.products[key]))
        self.expected = weighted(terms)

    def fresh(self, upper=B-1):
        var = f"w{len(self.high)}"
        self.high[var] = upper
        self.smt += [f"(declare-const {var} Int)", f"(assert (<= 0 {var} {upper}))"]
        return var

    def split(self, expr, maximum, borrow=False):
        lo = self.fresh(min(maximum, B-1))
        hi = self.fresh(1 if borrow else maximum // B)
        op = "-" if borrow else "+"
        self.smt.append(f"(assert (= {expr} ({op} {lo} (* {B} {hi}))))")
        return lo, hi

    def address(self, token):
        mem = MEM.fullmatch(token)
        require(mem, f"unsupported address {token}")
        off = int(mem[2] or "0", 16)
        require(off % 8 == 0, f"unaligned {token}")
        if mem[1] == "rsp":
            require(-128 <= off < 0, "only red-zone spills are allowed")
            return "stack", self.sp + off//8
        return self.reg[mem[1]], off//8

    def read(self, token):
        if REG.fullmatch(token):
            return self.reg[token]
        if token.startswith("0x"):
            value = str(int(token, 16))
            require(value in ("0", str(HIGH)), "unexpected immediate")
            return value
        addr = self.address(token)
        if addr[0] == "stack":
            return self.mem[addr]
        require(addr[0] in ("a", "b") and not any(k == "out" for k, _ in self.mem),
                "unexpected load or late load after output store")
        return self.mem[addr]

    def step(self, instruction):
        require(len(instruction.split(None, 1)) == 2, instruction)
        op, rest = instruction.split(None, 1)
        args = rest.split(",")
        d = args[0]
        if op in ("mov", "movabs"):
            a = self.read(args[1])
            if REG.fullmatch(d):
                self.reg[d] = a
            else:
                addr = self.address(d)
                if addr[0] == "stack":
                    self.mem[addr] = a
                    return
                require(addr[0] == "out" and addr not in self.mem, "unexpected store")
                require(a in self.high, "stored a non-word")
                self.mem[addr] = a
            return
        require(REG.fullmatch(d), instruction)
        if op == "push":
            self.sp -= 1
            self.mem["stack", self.sp] = self.reg[d]
        elif op == "pop":
            require(self.sp < 0, "stack underflow")
            self.reg[d] = self.mem["stack", self.sp]
            self.sp += 1
        elif op == "xor" and args == [d, d]:
            self.reg[d] = self.cf = self.of = "0"
        elif op == "mulx":
            _, lo, source = args
            require(REG.fullmatch(lo) and lo != d, instruction)
            a, b = self.reg["rdx"], self.read(source)
            if a == str(HIGH):
                self.q.append(b)
                expr = f"(* {a} {b})"
            else:
                expr = self.products[tuple(sorted((a, b)))]
            self.reg[lo], self.reg[d] = self.split(expr, self.high[a]*self.high[b])
        elif op in ("neg", "sbb"):
            a, b, carry = ("0", self.reg[d], "0") if op == "neg" else (
                self.reg[d], self.read(args[1]), self.cf)
            require(carry is not None, instruction)
            self.reg[d], self.cf = self.split(f"(- {a} {b} {carry})", B-1, True)
            self.used.add(carry)
            self.flags.append(self.cf)
            self.of = None
        elif op in ("adc", "add", "adcx", "adox"):
            a, b = self.reg[d], self.read(args[1])
            c = "0" if op == "add" else (self.of if op == "adox" else self.cf)
            require(c is not None, "undefined or unmodelled flags: " + instruction)
            limit = self.high[a] + self.high[b] + self.high[c]
            self.reg[d], flag = self.split(f"(+ {a} {b} {c})", limit)
            self.used.add(c)
            self.flags.append(flag)
            if op == "adox":
                self.of = flag
            else:
                self.cf = flag
                if op != "adcx":
                    # Only use signed overflow after a provably small add.
                    self.of = "0" if limit < B//2 else None
        else:
            raise ValueError("unsupported instruction " + instruction)

    def query(self, code, mutation=False):
        for line in code:
            self.step(line)
        require(not self.sp and all(self.reg[r] == "saved_" + r for r in PRESERVED),
                "ABI preservation")
        result = [self.mem["out", i] for i in range(4 if self.mont else 8)]
        require(sum(k == "out" for k, _ in self.mem) == len(result), "out-of-bounds store")
        lhs, rhs = join(result), self.expected
        if self.mont:
            require(len(self.q) == 4, "expected four cancellation digits")
            # T < R(R-p) and q < R imply T+qp < R^2. Every supported
            # Montgomery call must meet this bound on the input product.
            self.smt.append(f"(assert (< {rhs} {R*(R-P)}))")
            lhs = f"(* {R} {lhs})"
            rhs = f"(+ {rhs} (* {P} {join(self.q)}))"
        else:
            require(not self.q, "unexpected reduction")
        # Every dead flag is an integer bit. Work over the strictly larger
        # real relaxation. Refuting bit=1 licenses bit=0 for the subsequent
        # queries. The final polynomial identity can then be checked without
        # a large integer search. Each query must be discharged, in order.
        constraints = []
        if not mutation:
            for flag in self.flags:
                if flag not in self.used:
                    constraints.extend(["(push)", f"(assert (= {flag} 1))", "(check-sat)",
                                        "(pop)", f"(assert (= {flag} 0))"])
        text = "\n".join(self.smt + constraints + ["(check-sat)",
                         f"(assert (distinct {lhs} {rhs}))", "(check-sat)"])
        if mutation:
            return text
        return text.replace("QF_LIA", "QF_LRA").replace(" Int)", " Real)")


def negative(kernels):
    # Drop a carry in a row, switch a diagonal to the wrong chain and
    # change one of the reduction carries. Each must admit a disagreement.
    for name, old, new in [("multiply", "adc", "add"), ("square", "adox", "adcx"),
                           ("mont_mul", "adc", "add")]:
        code = kernels[name][:]
        index = max(i for i, line in enumerate(code) if line.split()[0] == old)
        code[index] = code[index].replace(old, new, 1)
        result = solve(Machine(name).query(code, mutation=True))
        require(result == ["sat", "sat"], f"mutation escaped: {name} {result}")
    print("Rejected three changes to the carry chains")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cc", default="gcc")
    args = ap.parse_args()
    for register in (False, True):
        kernels = disassemble(args.cc, register)
        for name, code in kernels.items():
            q = Machine(name).query(code)
            result = solve(q)
            n = q.count("(push)")
            require(result == ["unsat"] * n + ["sat", "unsat"], f"{name}: {result}")
            print(name, "rm" if register else "m", len(code), "instructions,",
                  n, "dead flags proved zero, identity checked", flush=True)
        if not register:
            negative(kernels)


if __name__ == "__main__":
    main()
