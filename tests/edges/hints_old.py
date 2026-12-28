"""Questions about the hints of Cairo 0. A new one needs a row in OLD."""
from functools import cache

from question import *  # noqa: F403


# ---- Cairo 0. i: a felt in a cell, iN: N of them, p: a pointer to the array, r: to the
# range checks, o: outputs. Then felts to start from, limits of its own, and pairs to cross.
OLD = {
    "NOT_ZERO": ("i", [5]), "NOT_EQUAL": ("i i", [5, 6]), "NN": ("i", [5]), "IS_NN": ("i", [5]),
    "IS_NN_OUT": ("i", [5]), "IS_250": ("i o", [5]), "IS_SMALL": ("i o", [5], near(2**251 - 256) + [2**251 - 1 - 2**64, 2**251 - 1 - 2**128]),
    "SPLIT": ("i o o", [5]), "DIVREM": ("i i o o", [2**200 + 7, 11], near(P // 2**128, 11) + [P // 2**128 + 2**64, P // 2**127]),
    "SQRT": ("i o", [17], near(16, (2**125 - 1)**2)), "ARCS": ("r i i", [5, 2**140]),
    "CARRY": ("i2 i2 o o", [3, 4, 5, 6]), "MEMCPY": ("i", [5]),
    "POINT": ("i2 i i2 o2", [1, 2, 3, 4, 5]), "ASSERT_LE": ("i i", [5, 2**140]),
    "ASSERT_LE_08": ("i i o", [5, 2**140]), "ASSERT_LT": ("i i", [5, 2**140]), "IS_LE": ("i i", [5, 2**140]),
    "POSITIVE": ("i o", [5]), "IS_ZERO": ("i", [0]), "SPLIT_INT": ("i i i p", [77, 10, 8], near(7, 8, 77)),
    "SPLIT_64": ("i o o", [2**100 + 9]), "SPLIT_128": ("i o o", [2**200 + 9]), "SPLIT_FELT": ("i o o", [2**200 + 9]),
    "BITS": ("i o", [5]), "GE_10": ("i", [5], near(10)), "GE_2": ("i", [5]), "PARITY": ("i", [5]),
    "POW_BIT": ("i5 o", [1, 2, 3, 4, 5]), "CARRY_LOW": ("i2 i2 o", [3, 4, 5, 6]), "CARRY_128": ("i i o", [3, 4]),
    "SUB_256": ("i2 i2 o2", [9, 8, 5, 6]), "SQRT_256": ("i2 o2", [2**100 + 9, 5]),
    "SQRT_256_FELT": ("i2 o", [2**100 + 9, 5]), "NN_256": ("i2", [5, 6]), "NN_384": ("i3", [5, 6, 7]),
    "DIV_256": ("i2 i2 o2 o2", [2**100 + 9, 2**90 + 5, 7, 6]),
    "DIV_256_EXPANDED": ("i2 i5 o2 o2", [2**100 + 9, 2**90 + 5, 1, 7, 2, 6, 3]),
    "DIV_384": ("i3 i3 o3 o3", [9, 5, 2**90, 7, 6, 3]), "DIV_768": ("i6 i3 o6 o3", [9, 5, 4, 3, 2, 2**90, 7, 6, 3]),
    "BLAKE_LE": ("p i i", [2**100 + 9, 2**90 + 5]), "BLAKE_BE": ("p i i", [2**100 + 9, 2**90 + 5]),
    "KECCAK_WRITE": ("p i i", [2**100 + 9, 2**90 + 5]),
    "SHA_WORD": ("i o", [5], near(4)), "KECCAK_WORD": ("i o", [5], near(8)), "KECCAK_PARTIAL": ("i", [5], near(8)),
    "KECCAK_BYTES": ("i o o", [77], near(8, 16)), "KECCAK_OUTPUT": ("i o o o", [2**200 + 9], near(2**56, 2**184)),
    "SIGNED_DIVREM": ("i i i o2", [77, 10, 8], near(P // 2**128, 7)),
}
for n in range(1, 6):               # these read their felt at inputs+3n
    OLD[f"KECCAK_INPUT_{3 * n}"] = ("p o o", [], near(256**n))
NO_FELTS = "ALLOC SYSCALL ARC_FIRST ARC_SECOND ARC_LAST ECDSA ENTER EXIT CONTINUE BLAKE_SMALL".split()
FLAGS = [step("old", "CONTINUE", ref(OUT + i)) for i in range(3)]


@cache
def old_kinds():
    text = (ROOT / "include/engine.h").read_text()
    return re.findall(r"CVM_LEGACY_(\w+)", text[text.index("CVM_LEGACY_ALLOC"):text.index("} CvmLegacyKind")])


def places(shape):
    """The cells of the felts, and those of all operands."""
    felts, operands, at, out = [], [], 0, OUT
    for item in shape.split():
        n = int(item[1:] or 1)
        operands.append(out if item[0] == "o" else FP + at)
        if item[0] == "o":
            out += n
        else:
            felts += range(at, at + n) if item[0] == "i" else []
            at += n
    return felts, operands


def exact(kind):
    """Values that meet at a limit, which no single one shows."""
    if kind == "SIGNED_DIVREM":
        for d in (1, 3, P // 2**128):
            for bound in (0, 1, 3, 2**127 - 1, 2**127):
                for q in (-bound - 1, -bound, 1 - bound, 0, bound - 1, bound, bound + 1):
                    for r in {0, 1, d - 1}:
                        if abs(q * d + r) <= HALF:
                            yield [(q * d + r) % P, d, bound]
    if kind == "NOT_EQUAL":
        yield from ([Ptr(DATA, 5), Ptr(*b)] for b in ((DATA, 5), (DATA, 6), (1, 5), (1, 6)))
    if kind in ("SUB_256", "CARRY", "CARRY_LOW"):
        words = [[0, 2**128], [1, 2**128], [0, 2**128 + 1], [2**128, 2**128], [0, 2**192], [7, P - 1], [0, P - 1]]
        yield from (a + b for a in words + [[0, 0], [5, 6]] for b in words + [[0, 1]])
    if kind == "SPLIT_INT":
        yield from ([v, b, c] for b in (1, 10, 2**128) for c in (1, 9, 10, 11) for v in (b - 1, b, b + 1, P - 1))
    if "256" in kind and kind.startswith("DIV") or kind == "DIVREM":
        yield from ([x, *y] for x in (0, 6, 7, 8, P - 1) for y in ((7, 0, 0, 0, 0, 0)[:len(OLD[kind][1]) - 1],))
    if kind in ("CARRY", "CARRY_LOW", "SUB_256"):
        for a in FEW:
            yield from ([a, x, b, y] for b in (0, 1, 2**128 - 1, P - 1) for x, y in ((0, 0), (0, 1), (1, 0), (2**128 - 1, 0), (2**128 - 1, 2**128 - 1)))
    if kind.startswith("SQRT_256"):
        yield from ([n % 2**128, n >> 128] for r in (2**64, 2**127, 2**128 - 1) for n in near(r * r))
    if kind == "SQRT":
        yield from ([n] for r in (3, 2**32, 2**64, 2**125 - 1) for n in near(r * r))


def old_cases(kind):
    rule = f"old {kind}"
    shape, base, *limits = OLD[kind]
    limits = limits[0] if limits else []
    felts, operands = places(shape)
    more = FLAGS if kind == "MEMCPY" else [step("old", "ARC_FIRST")] if kind == "ARCS" else []
    refs = [ref(at) for at in operands]
    spare = [(at - FP, Ptr(DATA) if item[0] == "p" else Ptr(RANGE)) for at, item in zip(operands, shape.split()) if item[0] in "pr"]

    def ask(values, name="", refs=refs, stack=(), cells=(), builtins=("RANGE128",)):
        return Case(rule, " ".join([*map(show, values), name]).strip(), [step("old", kind, *refs)] + more,
                    [*zip(felts, values), *spare, *stack], cells, builtins)
    if kind.startswith("KECCAK_INPUT"):
        at = int(kind[13:])
        yield from (ask([], f"inputs+{at}={show(x)}", cells=[((DATA, at), x)]) for x in [2**200 + 9] + EDGES + limits + ODD)
    seen = set()
    for values in [*vary(base, limits), *exact(kind)] if base else []:
        c = ask(values)
        if c.name not in seen:
            seen.add(c.name)
            yield c
    memory = [((DATA, i), x) for i, x in enumerate(base)] or [((DATA, i), 77) for i in range(16)]
    yield ask(base, "no builtin", builtins=())
    # The operand of each reference elsewhere: before the stack, or behind a pointer.
    for i, item in enumerate(shape.split()):
        free = DATA + (item[0] == "o")
        for text, word in (("[fp-9]", None), ("[[fp+30]+0]", Ptr(free)), ("[[fp+30]-3]", Ptr(free, 2)), ("[[fp+30]-3]", Ptr(free, 3)), ("[[fp+30]+3]", Ptr(free, 2**64 - 3)),
                           ("[[fp+30]+0]", 7), ("[[fp+30]+0]", None)):
            changed = refs[:i] + [text] + refs[i + 1:]
            yield ask(base, f"operand {i} at {text} {show(word)}", changed, [(30, word)], memory)
        if item[0] == "o":
            for x in (0, 1, 7, Ptr(DATA)):
                yield ask(base, f"output {i} is {show(x)}", stack=[(operands[i] - FP, x)])
        elif item[0] in "pr":
            for x in (7, None, Ptr(DATA, 5), Ptr(RANGE, 5), Ptr(DATA, 2**63)):
                yield ask(base, f"pointer {i} is {show(x)}", stack=[(operands[i] - FP, x)])
    for off, x in ((0, 0), (0, 1), (0, Ptr(DATA)), (1, 7)):     # what [ap] or the array holds already
        yield ask(base, f"[ap+{off}] is {show(x)}", cells=[((1, AP + off), x)])
        if "p" in shape:
            yield ask(base, f"array+{off} is {show(x)}", cells=[((DATA, off), x)])


def scopes():
    """Hints of Cairo 0 that keep something for the next one."""
    old = lambda *h: step("old", *h)
    arcs, first, second, last = old("ARCS", *map(ref, (FP, FP + 1, FP + 2))), old("ARC_FIRST"), old("ARC_SECOND"), old("ARC_LAST")
    copy, enter, leave = old("MEMCPY", ref(FP + 1)), old("ENTER"), old("EXIT")
    for a, b in [(1, 2), (1, P - 1), (P - 2, P - 1), (0, 0), (0, P - 1), (P // 3, 2 * (P // 3)), (P // 3 + 1, 2 * (P // 3) + 1), (5, HALF)]:
        stack = [(0, Ptr(RANGE)), (1, a), (2, b)]
        for name, arc in (("ARC_FIRST", first), ("ARC_SECOND", second), ("ARC_LAST", last)):
            yield Case(f"old {name}", f"after {show(a)} <= {show(b)}", [arcs, arc], stack)
    stack = [(0, Ptr(RANGE)), (1, 2), (2, 5)]
    for name, items in {"ARC_FIRST": [first], "ARC_SECOND": [second], "ARC_LAST": [last], "EXIT": [leave], "CONTINUE": [FLAGS[0]]}.items():
        yield Case(f"old {name}", "without a scope", items, stack)
        yield Case(f"old {name}", "in an empty scope", [enter] + items, stack)
        yield Case(f"old {name}", "in a scope below", [arcs, copy, enter] + items, stack)
        yield Case(f"old {name}", "when that scope has ended", [arcs, copy, enter, leave] + items, stack)
        yield Case(f"old {name}", "when all scopes have ended", [arcs, copy, leave] + items, stack)
    for n in EDGES[:4] + [P - 1]:
        yield Case("old CONTINUE", f"n={show(n)}", [old("MEMCPY", ref(FP))] + FLAGS, [(0, n)])
        yield Case("old CONTINUE", f"n={show(n)} two scopes", [old("MEMCPY", ref(FP)), FLAGS[0], copy, FLAGS[1], leave, FLAGS[2]], [(0, n), (1, 1)])
    yield Case("old ENTER", "twice", [enter, enter, leave, leave])
    for x in (None, 0, Ptr(DATA), Ptr(DATA + 1), Ptr(DATA + 2)):
        yield Case("old ALLOC", f"[ap] is {show(x)}", [old("ALLOC")], cells=[((1, AP), x), ((DATA, 0), 1)])
    end = lambda a, b: Case("old BLAKE_SMALL", f"end {show(a)} values {show(b)}", [old("BLAKE_SMALL", ref(FP), ref(FP + 1))], [(0, a), (1, b)], [((DATA, 0), 5)])
    yield from (end(a, b) for a in (Ptr(DATA), Ptr(DATA, 1), 0, None) for b in (Ptr(DATA), Ptr(DATA, 1), Ptr(RANGE), 0, None))
    for x in EDGES + ODD:
        yield Case("old BLAKE_SMALL", f"value {show(x)}", [old("BLAKE_SMALL", ref(FP), ref(FP + 1))], [(0, Ptr(DATA, 9)), (1, Ptr(DATA))], [((DATA, 0), x)])
