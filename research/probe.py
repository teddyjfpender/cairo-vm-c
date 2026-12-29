"""A small contract of single Cairo instructions and builtins, called through the public
interface, for two stages of the judge.

Stage 3 calls it with new inputs and compares every answer with the Lean definitions. A
shortcut that only a whole call takes is met here, with curve tables and all caches on.
Stage 5 counts what the dearest instructions cost for each unit of gas.
"""
from collections import Counter
from hashlib import sha256
from pathlib import Path
from random import Random
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "bench/public"), str(ROOT / "formal/spec")]
import cases  # noqa: E402
import compare  # noqa: E402
from compare import AP, FP, FROM_AP, FROM_FP, G, IMM, OP0, ORDER, P, encode, look_alikes, times  # noqa: E402

GAS, SYSTEM, ARGS = -6, -5, -4              # [fp + these]
ASSERT, NEXT, PLUS, TIMES = 4, 2, 1, 2      # the opcode of assert, ap++, + and *
RETURNED, ENDED, BY_VM = 0, 2, 1            # CvmStatus, and the reason CVM_WHY_VM


class Entry:
    """An entry point, written one instruction at a time."""

    def __init__(self, name, *ports):
        self.name, self.ports = name, ports     # the builtins, in Starknet's order
        self.words, self.hints = [], []
        self.depth = self.steps = 0             # ap - fp, and steps so far
        self.used = dict.fromkeys(ports, 0)

    def op(self, *words, push=0):
        self.words += words
        self.depth += push
        self.steps += 1

    def port(self, name):
        return GAS - len(self.ports) + self.ports.index(name)

    def push(self, x):                                  # [ap] = x; ap++
        self.op(encode(0, -1, 1, AP, FP, IMM, 0, 0, NEXT, ASSERT), x, push=1)

    def load(self, base, i):                            # [ap] = [[fp+base] + i]; ap++
        self.op(encode(0, base, i, AP, FP, OP0, 0, 0, NEXT, ASSERT), push=1)

    def store(self, base, i):                           # [[fp+base] + i] = [ap-1]
        self.op(encode(-1, base, i, AP, FP, OP0, 0, 0, 0, ASSERT))

    def pointer(self, base, i):                         # [ap] = [fp+base] + i; ap++
        self.op(encode(0, base, 1, AP, FP, IMM, PLUS, 0, NEXT, ASSERT), i, push=1)

    def known(self, res, a, b):                         # [ap] = [ap+a] res [ap+b]; ap++
        self.op(encode(0, a, b, AP, AP, FROM_AP, res, 0, NEXT, ASSERT), push=1)

    def asked(self, res, dst, b):                       # [ap+dst] = [ap] res [ap+b]; ap++
        self.op(encode(dst, 0, b, AP, AP, FROM_AP, res, 0, NEXT, ASSERT), push=1)

    def give(self, name):
        """[ap-1] is the next input of the builtin."""
        self.store(self.port(name), self.used[name])
        self.used[name] += 1

    def take(self, name):
        """Push the next output of the builtin."""
        self.load(self.port(name), self.used[name])
        self.used[name] += 1

    def segment(self):
        """Push a pointer to new memory. Returns its place on the stack."""
        self.hints.append((len(self.words), {"AllocSegment": {"dst": {"register": "AP", "offset": 0}}}))
        self.op(0x40780017fff7fff, 1, push=1)           # ap += 1
        return self.depth - 1

    def hint(self, name, inputs, outputs):
        """Push the answers to a hint with these numbers."""
        self.hints.append((len(self.words), {name: {
            **{k: {"Immediate": hex(x)} for k, x in inputs.items()},
            **{k: {"register": "AP", "offset": i} for i, k in enumerate(outputs)}}}))
        self.op(0x40780017fff7fff, len(outputs), push=len(outputs))     # ap += so many

    def blake(self, state, message, count, last):       # the output pointer lies at [ap]
        word = encode(count, state, message, FP, FP, FROM_FP, 0, 0, NEXT, 0, 2 if last else 1)
        self.op(word, push=1)

    def leave(self, base, size):
        """Return the span of `size` cells at [fp+base]."""
        for name in self.ports:
            self.pointer(self.port(name), self.used[name])
        self.pointer(GAS, 0)
        self.pointer(SYSTEM, 0)
        self.push(0)
        self.pointer(base, 0)
        self.pointer(base, size)
        self.op(0x208b7fff7fff7ffe)
        return self


def pedersen(n):
    e = Entry("pedersen", "pedersen")
    for i in range(2*n):
        e.load(ARGS, i)
        e.give("pedersen")
        if i % 2:
            e.take("pedersen")
    return e.leave(e.port("pedersen"), 3*n)


def poseidon(n):
    e = Entry("poseidon", "poseidon")
    for i in range(3*n):
        e.load(ARGS, i)
        e.give("poseidon")
        if i % 3 == 2:
            for _ in range(3):
                e.take("poseidon")
    return e.leave(e.port("poseidon"), 6*n)


def gates(e, n):
    """A chain of n additions beside a chain of n multiplications, modulo the first four
    arguments: a+b, a+b+b ... and a*b, a*b*b ... for the next four and the last four."""
    values, adds, muls = e.segment(), e.segment(), e.segment()
    for i in range(8):
        e.load(ARGS, 4 + i)
        e.store(values, i)
    for i in range(n):
        for where, out in ((adds, 8 + 8*i), (muls, 12 + 8*i)):
            for j, at in enumerate((out - 8 if i else 0, 4, out)):
                e.push(at)
                e.store(where, 3*i + j)
    add, mul = e.port("add_mod"), e.port("mul_mod")
    for i in range(4):
        e.load(ARGS, i)
        e.store(mul, i)
    for base, i, x in ((mul, 4, values), (mul, 5, muls), (add, 5, adds)):
        e.pointer(x, 0)
        e.store(base, i)
    # The hint fills in the rest: all other instances, and the values.
    e.hints.append((len(e.words), {"EvalCircuit": {
        "n_add_mods": {"Immediate": hex(n)}, "add_mod_builtin": {"Deref": {"register": "FP", "offset": add}},
        "n_mul_mods": {"Immediate": hex(n)}, "mul_mod_builtin": {"Deref": {"register": "FP", "offset": mul}}}}))
    e.used = {"add_mod": 7*n, "mul_mod": 7*n}
    return values


def circuit(n):
    e = Entry("circuit", "add_mod", "mul_mod")
    return e.leave(gates(e, n), 8 + 8*n)


def ec_op():
    e = Entry("ec_op", "ec_op")
    for i in range(5):
        e.load(ARGS, i)
        e.give("ec_op")
    e.take("ec_op")
    e.take("ec_op")
    return e.leave(e.port("ec_op"), 7)


def field():
    """x + y, x * y, x - y and x / y, the last two by deduction."""
    e = Entry("field")
    out = e.segment()
    for i, f in enumerate([lambda: e.known(PLUS, -2, -1), lambda: e.known(TIMES, -2, -1),
                           lambda: e.asked(PLUS, -2, -1), lambda: e.asked(TIMES, -2, -1)]):
        e.load(ARGS, 0)
        e.load(ARGS, 1)
        f()
        e.store(out, i)
    return e.leave(out, 4)


def blake(over, last):
    """One compression, to new memory or over eight arguments."""
    e = Entry("blake" + "_over" * over + "_last" * last)
    out = None if over else e.segment()
    state, message, count = e.depth, e.depth + 1, e.depth + 2
    e.pointer(ARGS, 0)
    e.pointer(ARGS, 8)
    e.load(ARGS, 24)
    where = e.depth
    if over:
        e.pointer(ARGS, 25)
    else:
        e.pointer(out, 0)
    # The pointer has to lie at [ap], not below it: copy it there without moving ap.
    e.op(encode(0, -1, where, AP, FP, FROM_FP, 0, 0, 0, ASSERT))
    e.blake(state, message, count, last)
    return e.leave(where, 8)


# What one block of each kind repeats, and how often. The inputs are arguments.
def repeated(name, n, make, *ports):
    e = Entry(name, *ports)
    make(e, n)
    return e.leave(ARGS, 0)


def sums(e, n):
    e.load(ARGS, 0)
    e.load(ARGS, 1)
    for _ in range(n):
        e.known(PLUS, -2, -1)


def products(e, n):
    e.load(ARGS, 0)
    e.load(ARGS, 1)
    for _ in range(n):
        e.known(TIMES, -2, -1)


def quotients(e, n):
    # The VM remembers the inverses of the last divisor and of its quotient. Here a quotient
    # becomes a divisor only four steps later, so that every one needs a new inverse.
    for i in range(5):
        e.load(ARGS, i)
    for _ in range(n):
        e.asked(TIMES, -3, -5)


def reads(e, n):
    for i in range(n):
        e.load(ARGS, i % 5)


def calls(e, n):
    # Jump over a function that only returns, then call it n times.
    e.op(0x10780017fff7fff, 3)                          # jmp rel 3
    target = len(e.words)
    e.op(0x208b7fff7fff7ffe)                            # ret
    for _ in range(n):
        at = len(e.words)
        e.op(0x1104800180018000, target - at, push=2)   # call rel
        e.steps += 1
    e.steps -= 1                                        # the ret above runs only in calls


def jumps(e, n):
    e.load(ARGS, 0)
    for _ in range(n):
        e.op(encode(-1, -1, 1, AP, FP, IMM, 0, 4), 2)     # jmp rel 2 if [ap-1] != 0


def hashes(e, n):
    # Both sides are new each time, the hash before and a sum with it. A worker remembers
    # pairs and, on its own, what each side adds to a hash.
    e.load(ARGS, 0)
    e.load(ARGS, 1)
    for _ in range(n):
        e.give("pedersen")
        e.known(PLUS, -2, -1)
        e.give("pedersen")
        e.take("pedersen")


def permutations(e, n):
    e.load(ARGS, 0)
    for _ in range(n):
        e.give("poseidon")
        for i in (1, 2):
            e.load(ARGS, i)
            e.give("poseidon")
        for _ in range(3):
            e.take("poseidon")


def masks(e, n):
    e.load(ARGS, 0)
    for _ in range(n):
        e.give("bitwise")
        e.load(ARGS, 1)
        e.give("bitwise")
        for _ in range(3):
            e.take("bitwise")


def ranges(e, n):
    e.load(ARGS, 0)
    for _ in range(n):
        e.give("range_check")


def points(e, n):
    for i in range(5*n):
        e.load(ARGS, i)
        e.give("ec_op")
        if i % 5 == 4:
            e.take("ec_op")
            e.take("ec_op")


def compressions(e, n):
    out = e.segment()
    e.load(ARGS, 0)
    for i in range(24):
        e.store(out, i)
    base = e.depth
    e.pointer(out, 0)
    e.pointer(out, 8)
    e.load(ARGS, 0)
    for i in range(n):
        e.pointer(out, 24 + 8*i)
        at = e.depth - 1
        e.op(encode(0, -1, at, AP, FP, FROM_FP, 0, 0, 0, ASSERT))
        e.blake(base if not i else at - 2, base + 1, base + 2, 0)


# Ten hints whose inputs are numbers, with large ones. The others work on memory. They are
# counted only where the calls of research/costs.py happen to use them.
LONG = 0x3243f6a8885a308d313198a2e0370734               # the binary digits of pi, 126 of them
HINTS = {
    "TestLessThan": ({"lhs": LONG << 125, "rhs": LONG << 124}, ["dst"]),
    "LinearSplit": ({"value": LONG << 124, "scalar": LONG, "max_x": 2**128 - 1}, ["x", "y"]),
    "DivMod": ({"lhs": LONG << 125, "rhs": LONG >> 40}, ["quotient", "remainder"]),
    "WideMul128": ({"lhs": LONG, "rhs": LONG + 2}, ["high", "low"]),
    "Uint256DivMod": ({"dividend0": LONG, "dividend1": 2**128 - 1, "divisor0": LONG, "divisor1": LONG >> 60},
                      ["quotient0", "quotient1", "remainder0", "remainder1"]),
    "Uint512DivModByUint256": ({**{f"dividend{i}": LONG + i for i in range(4)}, "divisor0": LONG, "divisor1": LONG + 9},
                               [f"quotient{i}" for i in range(4)] + ["remainder0", "remainder1"]),
    "SquareRoot": ({"value": LONG << 125}, ["dst"]),
    "Uint256SquareRoot": ({"value_low": LONG, "value_high": 2**128 - 9},
                          ["sqrt0", "sqrt1", "remainder_low", "remainder_high", "sqrt_mul_2_minus_remainder_ge_u128"]),
    "FieldSqrt": ({"val": LONG << 125}, ["sqrt"]),
    "U256InvModN": ({"b0": LONG, "b1": LONG, "n0": LONG | 1, "n1": 2**128 - 1},
                    ["g0_or_no_inv", "g1_option", "s_or_r0", "s_or_r1", "t_or_k0", "t_or_k1"]),
}


# A worker remembers 64 roots. The number of a hint in this list differs each time.
REMEMBERED = {"FieldSqrt": "val"}


def hinted(name):
    def make(e, n):
        inputs, outputs = HINTS[name]
        for i in range(n):
            e.hint(name, {k: x + i * (k == REMEMBERED.get(name)) for k, x in inputs.items()}, outputs)
    return repeated("hint_" + name, 100, make), {}


LINES = [pedersen(8), poseidon(4), circuit(3), ec_op(), field(), *(blake(o, z) for o in (0, 1) for z in (0, 1))]
# (what a step repeats, instances of it)
DEAR = {
    "sum": (repeated("sums", 2000, sums), {}),
    "product": (repeated("products", 2000, products), {}),
    "deduced quotient": (repeated("quotients", 400, quotients), {}),
    "read through a pointer": (repeated("reads", 2000, reads), {}),
    "call and return": (repeated("calls", 1000, calls), {}),
    "conditional jump": (repeated("jumps", 2000, jumps), {}),
    "Pedersen": (repeated("hashes", 60, hashes, "pedersen"), {"pedersen": 60}),
    "Poseidon": (repeated("permutations", 60, permutations, "poseidon"), {"poseidon": 60}),
    "bitwise": (repeated("masks", 200, masks, "bitwise"), {"bitwise": 200}),
    "range check": (repeated("ranges", 1000, ranges, "range_check"), {"range_check": 1000}),
    "EC_OP": (repeated("points", 12, points, "ec_op"), {"ec_op": 12}),
    "Blake2s": (repeated("compressions", 60, compressions), {"blake": 60}),
    "gates of a circuit": (repeated("gates", 200, gates, "add_mod", "mul_mod"), {"add_mod": 200, "mul_mod": 200}),
    **{f"hint {name}": hinted(name) for name in HINTS},
}


def class_text():
    words, entries, hints = [], [], []
    for e in [*LINES, *(e for e, _ in DEAR.values())]:
        entries.append((cases.selector(e.name), len(words), [cases.BUILTINS[x] for x in e.ports]))
        hints += [cases.casm.translate(len(words) + at, hint) for at, hint in e.hints]
        words += [x % P for x in e.words]
    out = ["words", len(words), *map(hex, words), "hints", len(hints)]
    for hint in hints:
        out += cases.hint_text(hint)
    out += ["entries", len(entries)]
    for selector, pc, ports in entries:
        out += [hex(selector), pc, "builtins", len(ports), *ports]
    return "\n".join(map(str, out)) + "\n"


def case(name, args, rng):
    return cases.Case(name, name, 1, args, None, {}, 0, rng.randrange(1, P))


def run_driver(program, folder, rows, command):
    """Write the class and these calls, and let the driver answer one command."""
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "probe-class.txt").write_text(class_text())
    (folder / "probe.txt").write_text(cases.case_text(rows))
    run = subprocess.run([program, folder / "probe-class.txt", folder / "probe.txt"], input=command + "\n",
                         text=True, capture_output=True)
    if run.returncode:
        raise SystemExit(f"{program} stopped with exit code {run.returncode}: {run.stderr[-500:]}")
    return run.stdout.splitlines()


# ---- Stage 3: the answers of whole calls ----------------------------------------------

PAIRS = ["new pair", "pair seen before", "pair turned around", "left seen before", "right seen before", "zero",
         "runs of bits", "near p", "same number in the cache", "one bit of the left differs"]
WALKS = ["new base", "generator", "base seen before", "scalar 0", "equal x at the first bit", "equal x in the middle",
         "equal x at the last bit", "opposite point", "one step beside a refusal", "point off the curve",
         "base off the curve", "x of the generator, other y", "x of a base seen before, other y",
         "y of a base seen before, other x"]
MODULI = ["all bits", "any number", "small", "power of two", "a prime of 254 bits", "largest operands"]
OPERANDS = ["any numbers", "opposites", "divisor 0", "equal", "inverses"]
BLOCKS = ["new output", "word above 32 bits", "count above 32 bits", "output in place", "other output"]


def twin(a, b):
    """Another pair with the number that src/cache.c gives to (a, b): change a in its third
    word and mend it in b. Anyone who reads the code can do this, and random inputs never
    meet it. If the formula there changes, change this. For any formula at all, `make
    check-source-cache` proves that a remembered hash belongs to the whole pair."""
    size, k = 2**64, 0

    def turn(k):
        return (k << 19 | k >> 45) % size
    for i in range(2):
        k = (turn(k ^ a >> 64*i & size-1) + (b >> 64*i & size-1)) * 0x9e3779b97f4a7c15 % size
    x, y = a >> 128 & size-1, b >> 128 & size-1
    z = (turn(k ^ x) + y - turn(k ^ x ^ 1)) % size
    return a ^ 1 << 128, b + (z - y << 128)


def pedersen_calls(rng, n):
    """(kinds, call, requests to the oracle, expected answer from their replies)"""
    old = [(compare.numbers(rng), compare.numbers(rng)) for _ in range(2)]
    for _ in range(n):
        pairs, kinds = [], []
        for kind in rng.sample(PAIRS, 8):
            a, b = rng.choice(old)
            last = pairs[-1] if pairs else (a, b)
            other = twin(*last)
            if max(other) >= P:
                kind = "new pair"
            x, y = compare.numbers(rng), compare.numbers(rng)
            pair = {"new pair": (x, y), "pair seen before": (a, b), "pair turned around": (b, a),
                    "left seen before": (a, x), "right seen before": (x, b), "zero": rng.choice([(0, x), (x, 0)]),
                    "runs of bits": (compare.runs(rng), compare.runs(rng)), "near p": (P - 1 - rng.randrange(3), x), "same number in the cache": other,
                    "one bit of the left differs": (last[0] % 2**251 ^ 1 << rng.randrange(251), last[1])}[kind]
            old[rng.randrange(2)] = pair
            pairs.append(pair)
            kinds.append(kind)

        def expect(replies, pairs=pairs):
            return [0, 0, 0], [x for (a, b), r in zip(pairs, replies) for x in (a, b, int(r.split()[1], 16))]
        yield kinds, case("pedersen", [x for p in pairs for x in p], rng), [f"pedersen {a} {b}" for a, b in pairs], expect


# Starknet documentation, Cryptography: the Hades permutation with a state of three, 8 full
# rounds around 83 partial ones, x^3, and round keys from SHA-256 of "Hades0", "Hades1" ...
KEYS = [int.from_bytes(sha256(f"Hades{i}".encode()).digest(), "big") % P for i in range(273)]


def hades(state):
    for i in range(91):
        x, y, z = (s + k for s, k in zip(state, KEYS[3*i:3*i+3]))
        if i < 4 or i >= 87:
            x, y = x**3, y**3
        z = z**3
        state = (3*x + y + z) % P, (x - y + z) % P, (x + y - 2*z) % P
    return state


def poseidon_calls(rng, n):
    for i in range(n):
        states = [[compare.numbers(rng) for _ in range(3)] for _ in range(4)]

        def expect(_, states=states):
            return [0, 0, 0], [x for s in states for x in (*s, *hades(s))]
        yield ["four states"], case("poseidon", [x for s in states for x in s], rng), [], expect


def words96(x):
    return [x >> 96*i & 2**96 - 1 for i in range(4)]


def circuit_calls(rng, n):
    """Three gates of each kind. The operands are below the modulus."""
    for i in range(n):
        kind = MODULI[i % len(MODULI)]
        p = {"all bits": 2**384 - 1, "small": rng.randrange(2, 100), "power of two": 1 << rng.randrange(1, 384),
             "a prime of 254 bits": 0x30644e72e131a029b85045b68181585d97816a916871ca8d3c208c16d87cfd47
             }.get(kind) or rng.getrandbits(rng.randrange(97, 385)) | 2
        a, b = (p-1, p-1) if kind == "largest operands" else (rng.randrange(p), rng.randrange(p))

        def expect(_, p=p, a=a, b=b):
            out, x, y = [a, b], a, a
            for _ in range(3):
                x, y = (x + b) % p, y * b % p
                out += [x, y]
            return [0, 0, 0], [w for x in out for w in words96(x)]
        yield [kind], case("circuit", [w for x in (p, a, b) for w in words96(x)], rng), [], expect


def scalar(rng):
    return rng.choice([rng.randrange(P), compare.runs(rng), compare.runs(rng), 2**251 - 1, rng.getrandbits(40) + 2, P - 1])


def ec_calls(rng, n):
    known = []
    while len(known) < 2:
        q = times(rng.randrange(2, ORDER), G)
        if len(look_alikes(q)) == 2:
            known.append(q)
    for i in range(n):
        kind = WALKS[i % len(WALKS)]
        q = rng.choice(known)
        q = {"new base": times(rng.randrange(2, ORDER), G), "generator": G, "base seen before": q,
             "x of the generator, other y": look_alikes(G)[0], "x of a base seen before, other y": look_alikes(q)[0],
             "y of a base seen before, other x": look_alikes(q)[1]}.get(kind) or rng.choice([G, *known])
        m = 0 if kind == "scalar 0" else scalar(rng)
        top = max(m.bit_length() - 1, 0)
        p = times(rng.randrange(2, ORDER), G)
        at = {"equal x at the first bit": 0, "equal x at the last bit": top}.get(kind, rng.randrange(1, max(top, 2)))
        low = m % (1 << at)
        if kind.startswith("equal x"):
            p = times((1 << at) - low, q)
        elif kind == "opposite point":
            p = times(-(1 << at) - low, q)
        elif kind == "one step beside a refusal":
            p = times((1 << at) - low + 1, q)
        if not p:                                   # the point at infinity has no coordinates
            p = G
        if kind == "point off the curve":
            p = p[0], (p[1] + 1) % P
        if kind == "base off the curve":
            q = (q[0] + 1) % P, q[1]
        args = [*p, *q, m]

        def expect(replies, args=args):
            words = replies[0].split()
            if words[0] == "refused":
                return [ENDED, BY_VM, compare.ERRORS.index("builtin")], []
            return [0, 0, 0], [*args, *(int(x, 16) for x in words[1:])]
        yield [kind], case("ec_op", args, rng), ["ec_op " + " ".join(map(str, args))], expect


def one_step(word, stack, more, ap=2):
    """One instruction, asked as a run of the definition."""
    cells = ",".join(map(str, stack))
    return " ".join([f"run steps=1 pc=0:0 ap={ap} fp=0 seg=1/{word:#x} seg=9/{cells}", *more])


def outcome(reply):
    error = reply.split("error=")[1].split()[0]
    return [0, 0, 0] if error == "none" else [ENDED, BY_VM, compare.ERRORS.index(error)]


def field_calls(rng, n):
    for i in range(n):
        x, y = compare.numbers(rng), compare.numbers(rng) or 1
        kind = OPERANDS[i % len(OPERANDS)]
        y = {"opposites": (P - x) % P or 1, "divisor 0": 0, "equal": x or 1,
             "inverses": pow(x, -1, P) if x else 1}.get(kind, y)
        asks = [one_step(encode(0, -2, -1, AP, AP, FROM_AP, PLUS, 0, NEXT, ASSERT), [x, y], []),
                one_step(encode(0, -2, -1, AP, AP, FROM_AP, TIMES, 0, NEXT, ASSERT), [x, y], []),
                one_step(encode(-2, 0, -1, AP, AP, FROM_AP, PLUS, 0, NEXT, ASSERT), [x, y], []),
                one_step(encode(-2, 0, -1, AP, AP, FROM_AP, TIMES, 0, NEXT, ASSERT), [x, y], [])]

        def expect(replies):
            for r in replies:
                if "error=none" not in r:
                    return outcome(r), []
            return [0, 0, 0], [int(r.split()[-1].split(",")[2], 16) for r in replies]
        yield [kind], case("field", [x, y], rng), asks, expect


def blake_calls(rng, n):
    for i in range(n):
        words = [rng.choice([rng.getrandbits(32), 0, 2**32 - 1]) for _ in range(25)]
        last = rng.randrange(2)
        kind = BLOCKS[i % len(BLOCKS)]
        bad = rng.choice([2**32, 2**64, 2**128, P - 1])
        if kind == "word above 32 bits":
            words[rng.randrange(24)] = bad
        elif kind == "count above 32 bits":
            words[24] = bad
        over = kind in ("output in place", "other output")
        out = []
        if over:
            digest = compare.ask([f"compress {' '.join(map(str, words))} {last}"])[0]
            out = [int(x, 16) for x in digest.split()[1:]]
            if kind == "other output":
                out[rng.randrange(8)] ^= 1 << rng.randrange(32)
        segments = [f"seg=40/{','.join(map(str, words + out))}", "seg=8/"]
        ask = one_step(encode(2, 0, 1, FP, FP, FROM_FP, 0, 0, NEXT, 0, 1 + last),
                       ["2:0", "2:8", words[24], "2:25" if over else "3:0"], segments, ap=3)

        def expect(replies, over=over):
            result = outcome(replies[0])
            data, fresh = (x[4:] for x in replies[0].split()[-2:])
            cells = data.split(",")[25:] if over else fresh.split(",")
            return result, [] if result[0] else [int(x, 16) for x in cells]
        name = "blake" + "_over" * over + "_last" * last
        yield [kind], case(name, words + out, rng), [ask], expect


def check(program, folder, seed):
    """Whole calls against the definitions. One worker runs them all, so what one call
    leaves behind meets the next. Returns how many there were."""
    total = 0
    for name, make, n, want in [("Pedersen", pedersen_calls, 12, PAIRS), ("EC_OP", ec_calls, 84, WALKS),
                                ("Poseidon", poseidon_calls, 40, ["four states"]),
                                ("circuits", circuit_calls, 60, MODULI), ("field", field_calls, 100, OPERANDS), ("Blake2s", blake_calls, 100, BLOCKS)]:
        rng = Random(f"{seed}/calls/{name}")
        rows = list(make(rng, n))
        if name != "EC_OP":                         # its kinds also differ by what came before
            rng.shuffle(rows)
        answers = run_driver(program, folder, [r[1] for r in rows], "show * 1")
        asks = [x for r in rows for x in r[2]]          # Poseidon and circuits are defined here
        replies = iter(compare.ask(asks) if asks else [])
        seen = Counter()
        for (kinds, call, asks, expect), line in zip(rows, answers, strict=True):
            status, words = expect([next(replies) for _ in asks])
            got = line.split()
            if [*map(int, got[:3])] != status or [int(x, 16) for x in got[4:]] != words:
                raise SystemExit(f"{name}, in a whole call ({', '.join(kinds)}): the definition and the C library differ\n"
                                 f"  call        {call.name} {' '.join(map(hex, call.args))}\n"
                                 f"  definition  {status} {' '.join(map(hex, words))}\n  C           {line}")
            seen.update(kinds)
        print(f"{name} in whole calls: {len(rows)} calls equal")
        compare.reached(name, seen, want)
        total += len(rows)
    return total


# ---- Stage 5: the dearest instructions ------------------------------------------------

STEP = 100                          # gas, as for the range check: docs.starknet.io, fees


def prices():
    """Gas of one instance of each builtin. The first seven come from the example host."""
    text = (ROOT / "examples/starknet_0_14_4.h").read_text()
    names = ["pedersen", "bitwise", "ec_op", "poseidon", "add_mod", "mul_mod", "blake"]
    return dict({name: int(re.search(rf"(\d+)[,}}]+ +/\* {name}\b", text)[1]) for name in names}, range_check=70)


WINDOW = 8


def dear_calls(seed):
    """One call for each kind, with the inputs that cost most, and its gas."""
    rng = Random(f"{seed}/dear")
    price = prices()
    wide = [rng.randrange(P // 2, P) for _ in range(5)]
    # New bases with a scalar of ones: a doubling and an addition for each bit.
    curve = []
    for _ in range(12):
        curve += [*times(rng.randrange(2, ORDER), G), *times(rng.randrange(2, ORDER), G), 2**251 - 1]
    args = {"points": curve, "compressions": [rng.getrandbits(32)], "masks": [x >> 3 for x in wide[:2]],
            "ranges": [wide[0] >> 130],
            # Always the same large modulus, because the cost of a reduction depends on it.
            "gates": [2**96 - 3 - 2**i for i in (90, 80, 70, 60)] + [2**96 - 1 - 2**92] * 8}
    for kind, (entry, uses) in DEAR.items():
        gas = STEP * entry.steps + sum(price[b] * n for b, n in uses.items())
        yield kind, case(entry.name, args.get(entry.name, wide), rng), gas
    # A walk in windows may decline what the builtin accepts, and start again in a slower
    # way. With a scalar of ones and P = (2^(j+1) - 2) 2^i G + G the sum before bit i is
    # (2^j + 2^j - 1) 2^i G. Its x is one that a window compares, on the harmless side.
    # That is for windows of WINDOW bits in src/ec.c. If they change, change this.
    near = []
    for n in range(12):
        window = 5*n // 2 + rng.randrange(1, 3) # spread evenly, so that every seed costs the same
        near += [*times((2 ** (n % 6 + 2) - 2 << WINDOW * window) + 1, G), *G, 2**251 - 1]
    entry, uses = DEAR["EC_OP"]
    yield "EC_OP beside a refusal", case(entry.name, near, rng), \
        STEP * entry.steps + price["ec_op"] * uses["ec_op"]


if __name__ == "__main__":
    check(Path(sys.argv[1]), ROOT / "build/probe", sys.argv[2])
