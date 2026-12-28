"""Questions about builtins. A new one needs a row in BUILTINS."""
from question import *  # noqa: F403
from hints_new import new


G = (0x1EF15C18599971B7BECED415A40F0C7DEACFD9B0D1819E03D723D8BC943CFCA, 0x5668060AA49730B7BE4801DF46EC62DE53ECD11ABE43A32873000C36E8DC1F)
Q = (0x49EE3EBA8C1600700EE1B87EB599F16716B0B1022947733551FDE4050CA6804, 0x3CA0CFE4B3BC6DDF346D49D06EA0ED34E621062C0E056C1D0405D266E10268A)
KEY, MESSAGE = G[0], 2               # tests/vectors/Ecdsa.lean
SIGNATURE = [0x411494B501A98ABD8262B0DA1351E17899A0C4EF23DD2F96FEC5BA847310B20, 0x405C3191AB3883EF2B763AF35BC5F5D15B3B4E99461D70E84C654A351A7C81B]
ORDER = 0x800000000000010FFFFFFFFFFFFFFFFB781126DCAE7B2321E66A241ADC64D2F
# How many cells a program writes and how many it can read, inputs to start from, limits.
BUILTINS = {
    "RANGE128": (1, 0, [5]), "RANGE96": (1, 0, [5]), "BITWISE": (2, 3, [12, 10]), "PEDERSEN": (2, 1, [1, 2]),
    "POSEIDON": (3, 3, [1, 2, 3]), "EC_OP": (5, 2, [*G, *Q, 34]), "KECCAK": (8, 8, [1, 2, 3, 4, 5, 6, 7, 8]),
    "OUTPUT": (1, 0, [5]), "ECDSA": (2, 0, [KEY, MESSAGE]),
}


def builtin_cases(kind):
    rule, (count, outs, base) = f"builtin {kind}", BUILTINS[kind]
    sign = [step("old", "ECDSA", ref(FP), ref(FP + 20), ref(FP + 21))] if kind == "ECDSA" else []

    plain = sign

    def ask(values, name="", order=None, stack=(), after=(), signature=SIGNATURE, sign=sign, at=0):
        items = sign + [put(0, at + i, 1 + i) for i in order or range(len(values)) if values[i] is not None] + [get(0, at + i) for i in after]
        asked = "old ECDSA" if signature != SIGNATURE or kind == "ECDSA" and sign != plain else rule
        return Case(asked, " ".join([*map(show, values), name]).strip(), items, [(0, Ptr(RANGE)), *((1 + i, x) for i, x in enumerate(values)),
                    *zip((20, 21), signature), *stack], builtins=(kind,), check=True)
    after = range(count, count + min(outs, 3))
    seen = set()
    wide = near(2**200, 2**248) if kind == "KECCAK" else []
    varied = vary(base, wide) if count < 6 else (base[:i] + [x] + base[i + 1:] for i in (0, 7) for x in [5] + EDGES + wide + ODD)
    exact = []
    if kind == "EC_OP":
        minus = lambda p: (p[0], -p[1] % P)
        exact = [[*p, *q, m] for p in (G, Q, minus(Q), (0, 0), (0, 1)) for q in (Q, (0, 0)) for m in (0, 1, 2, 3, 2**251 - 1, P - 1)]
    for values in [*varied, *exact]:
        c = ask(values, after=after)
        if c.name not in seen:
            seen.add(c.name)
            yield c
        if outs and values in [base[:i] + [x] + base[i + 1:] for i in (0, count - 1) for x in EDGES + wide + ODD]:
            yield ask(values, "and no output is read")
    yield ask(base, "written backwards", range(count)[::-1], after=after)
    yield ask(base, "in the second row", after=[count + outs + i for i in after], at=count + outs)
    for i in range(count + outs):
        yield ask(base, f"read cell {i} at once", [], after=[i])
    for i in after:
        yield from (Case(rule, f"cell {i} is {show(x)}", [put(0, j, 1 + j) for j in range(count)] + [put(0, i, 15), get(0, i)],
                         [(0, Ptr(RANGE)), *((1 + j, y) for j, y in enumerate(base)), (15, x)], builtins=(kind,), check=True) for x in (0, 8, Ptr(1)))
    for x in (8, 9) if outs else ():
        yield Case(rule, f"an output of {x} before the inputs", [put(0, count, 15), *(put(0, j, 1 + j) for j in range(count))],
                   [(0, Ptr(RANGE)), *((1 + j, y) for j, y in enumerate(base)), (15, x)], builtins=(kind,), check=True)
    if kind in ("BITWISE", "PEDERSEN"):
        for x in (Ptr(DATA, 5), 7):
            for y in (8, None):
                yield Case(rule, f"{show(x)} {show(y)} and an output of 9", [put(0, 0, 1), *([] if y is None else [put(0, 1, 2)]), put(0, 2, 15)],
                           [(0, Ptr(RANGE)), (1, x), (2, y), (15, 9)], builtins=(kind,), check=True)
    if kind == "ECDSA":
        for i in (0, 1):
            for x in EDGES + near(ORDER) + [ORDER - SIGNATURE[1]] + ODD:
                yield ask(base, f"signature {i} is {show(x)}", signature=SIGNATURE[:i] + [x] + SIGNATURE[i + 1:])
        yield ask(base, "without a signature", sign=[])
        yield ask(base, "signed again", sign=[step("old", "ECDSA", ref(FP), ref(FP + 21), ref(FP + 20))] + sign)
        for x in (Ptr(RANGE, 1), Ptr(RANGE, 2), Ptr(DATA), Ptr(1, 90), 7, None):
            yield ask(base, f"signature for {show(x)}", sign=[step("old", "ECDSA", ref(FP + 22), ref(FP + 20), ref(FP + 21))], stack=[(22, x)])
            yield ask([None, None], f"only a signature for {show(x)}", sign=[step("old", "ECDSA", ref(FP + 22), ref(FP + 20), ref(FP + 21))], stack=[(22, x)])
        yield ask([KEY, None], "message missing")
        yield ask([None, MESSAGE], "key missing")


def modulo_cases(kind):
    """One gate that is already filled in, and what EvalCircuit fills in for the same one."""
    mul = kind == "MUL_MOD"
    words = lambda n: [n >> 96 * i & 2**96 - 1 for i in range(4)]
    cells = lambda seg, off, xs: [((seg, off + i), x) for i, x in enumerate(xs)]
    top = 2**384 - 1

    def gate(name, p, a, b, c, n=1, at=(0, 4, 8), values=Ptr(5), offsets=Ptr(6), change=()):
        known = [x for at_, y in zip((0, 4, 8), (a, b, c)) if y is not None for x in cells(5, at_, words(y) if isinstance(y, int) else y)]
        head = cells(3 + mul, 0, [*words(p), values, offsets, n]) + cells(6, 0, at)
        every = {**dict(head + known), **dict(change)}
        return name, list(every.items())
    numbers = {"p": lambda p: p, "p-1": lambda p: p - 1, "p+1": lambda p: p + 1, "0": lambda p: 0, "1": lambda p: 1, "2^384-1": lambda p: top}
    checks, fills = [], []
    for name, p in {"0": 0, "1": 1, "2": 2, "7": 7, "15": 15, "2^96": 2**96, "2^384-1": top, "2^383": 2**383}.items():
        for x, a in numbers.items():
            for y, b in numbers.items():
                a_, b_ = max(a(p), 0) & top, max(b(p), 0) & top
                right = (a_ * b_ if mul else a_ + b_) % p if p else 0
                fills.append(gate(f"p={name} {x} {y}", p, a_, b_, None))
                fills.append(gate(f"p={name} ? {y} = {x}", p, None, b_, 1 if mul else a_))
                for d in (0, 1, p, -1):
                    if 0 <= right + d <= top and len(checks) < 900 and (d in (0, p) or x == y):
                        checks.append(gate(f"p={name} {x} {y} = right{d:+d}" if d != p else f"p={name} {x} {y} = right+p", p, a_, b_, right + d))
    five = (7, 5, 4, 6) if mul else (7, 5, 4, 2)
    for x in (0, 1, 2, 2**64 - 1, 2**64, 2**64 + 1, 2**128 + 1, P - 1, Ptr(DATA), None):
        for what, at in (("n", (3 + mul, 6)), ("offset", (6, 1)), ("values", (3 + mul, 4)), ("offsets", (3 + mul, 5))):
            checks.append(gate(f"{what} is {show(x)}", *five, change=[(at, x)]))
            if what != "n":
                fills.append(gate(f"{what} is {show(x)}", *five[:3], None, change=[(at, x)]))
    for x in (2**96 - 1, 2**96, 2**128, P - 1, Ptr(DATA), None):
        for what, seg, at in (("p", 3 + mul, 0), ("a", 5, 0), ("b", 5, 4), ("c", 5, 8)):
            for i in range(4):
                for list_ in (checks, fills):
                    list_.append(gate(f"word {i} of {what} is {show(x)}", *five, change=[((seg, at + i), x)]))
    # A second instance has to go on where the first one stops.
    row = lambda i, n, p=7, values=Ptr(5), offsets=None: cells(3 + mul, 7 * i, [*words(p), values, offsets or Ptr(6, 3 * i), n])
    more = cells(6, 3, (0, 4, 8)) + cells(6, 6, (0, 4, 8))
    for name, rows in {"2 1": row(0, 2) + row(1, 1), "2 2": row(0, 2) + row(1, 2), "1 1": row(0, 1) + row(1, 1), "1 2": row(0, 1) + row(1, 2),
                       "3 2 1": row(0, 3) + row(1, 2) + row(2, 1), "3 2": row(0, 3) + row(1, 2), "1 2 1": row(0, 1) + row(1, 2) + row(2, 1),
                       "3 1": row(0, 3) + row(1, 1), "2 1 with values elsewhere": row(0, 2) + row(1, 1, values=Ptr(5, 0 if mul else 12)),
                       "2 1 with other values": row(0, 2) + row(1, 1, values=Ptr(5, 4)), "2 1 with the same offsets": row(0, 2) + row(1, 1, offsets=Ptr(6)),
                       "2 1 with offsets after a gap": row(0, 2) + row(1, 1, offsets=Ptr(6, 6)), "2 1 with offsets of another segment": row(0, 2) + row(1, 1, offsets=Ptr(5, 3)),
                       "1 1 with other values": row(0, 1) + row(1, 1, offsets=Ptr(6)), "1 1 with the modulus 1": row(0, 1) + row(1, 1, p=1),
                       **{f"2 1 with word {i} of p changed": row(0, 2) + row(1, 1, p=7 + (1 << 96 * i)) for i in range(4)},
                       **{f"2 1 without cell {i}": (row(0, 2) + row(1, 1))[:7 + i] + (row(0, 2) + row(1, 1))[8 + i:] for i in range(7)}}.items():
        checks.append((name, list(dict(gate("", *five)[1] + more + rows).items())))
    three = ("RANGE128", "ADD_MOD", "MUL_MOD")
    for name, memory in checks:
        yield Case(f"builtin {kind}", name, [(None, JMP)], cells=memory, builtins=three, check=True)
    counts = ["#0", "[fp+0]", "#1", "[fp+1]"] if mul else ["#1", "[fp+0]", "#0", "[fp+1]"]
    for name, memory in fills:
        memory += [] if mul else [((4, i), x) for (seg, i), x in memory if seg == 3 and i < 5] + [((4, 5), Ptr(6, 3)), ((4, 6), 0)]
        yield Case("new CIRCUIT", f"{'mul' if mul else 'add'} {name}", [new("CIRCUIT", counts)], [(0, Ptr(3)), (1, Ptr(4))], memory, three)


def circuit_cases():
    """Gates that wait for each other, and inverses that do not exist."""
    words = lambda n: [n >> 96 * i & 2**96 - 1 for i in range(4)]
    for name, adds, muls, known in (
            ("a chain of sums", "013 324 435", "", {0: 5, 1: 6, 2: 4}), ("a chain of products", "", "013 324 435", {0: 5, 1: 6, 2: 4}),
            ("a sum waits", "324 455", "013 026", {0: 5, 1: 6, 2: 4}), ("a sum waits for ever", "324", "", {0: 5, 1: 6, 2: 4}),
            ("a sum waits for a later one", "324 013", "", {0: 5, 1: 6, 2: 4}), ("a product waits", "", "324 013", {0: 5, 1: 6, 2: 4}),
            ("a difference", "013 413", "", {0: 5, 1: 6}), ("a difference without result", "413", "", {1: 6}),
            ("an inverse", "", "312", {1: 3, 2: 1}), ("an inverse, then its use", "345", "312 036", {0: 5, 1: 3, 2: 1, 4: 2}),
            ("an inverse of a product", "", "013 432", {0: 5, 1: 6, 2: 1}), ("two inverses", "", "312 402", {0: 5, 1: 3, 2: 1}),
            ("an inverse of a sum", "013", "432 045", {0: 5, 1: 9, 2: 1}), ("a result that is there", "013", "124", {0: 5, 1: 6, 2: 4, 3: 11}),
            ("a wrong result", "013", "", {0: 5, 1: 6, 3: 12}), ("a wrong product", "", "013", {0: 5, 1: 6, 3: 12}), ("nothing", "", "", {0: 1})):
        for modulus in (7, 14, 15, 30, 2**96, 2**255 - 19, 2**384 - 1):
            memory = {(5, 4 * slot + i): x for slot, value in known.items() for i, x in enumerate(words(value))}
            slots = "".join((adds + " " + muls).split())
            memory.update({(6, i): 4 * int(slot) for i, slot in enumerate(slots)})
            adds_, muls_ = len(adds.split()), len(muls.split())
            memory.update({(4, i): x for i, x in enumerate([*words(modulus), Ptr(5), Ptr(6, 3 * adds_)])})
            memory.update({(3, i): x for i, x in enumerate([*words(modulus), Ptr(5), Ptr(6)])} if adds_ else {})
            yield Case("new CIRCUIT", f"{name} modulo {show(modulus)}", [new("CIRCUIT", [f"#{adds_:x}", "[fp+0]", f"#{muls_:x}", "[fp+1]"])],
                       [(0, Ptr(3)), (1, Ptr(4))], list(memory.items()), ("RANGE128", "ADD_MOD", "MUL_MOD"))
