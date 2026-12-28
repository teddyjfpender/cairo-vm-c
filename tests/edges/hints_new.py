"""Questions about the hints of Cairo 1. Most follow from their row in include/hint.def."""
from question import *  # noqa: F403


# ---- Cairo 1, from include/hint.def ---------------------------------------------------
NEW = {}
for number, kind, inputs, outputs in re.findall(r"^CVM_ROW\((\d+), CVM_(\w+), \w+,\s*IN\d(.*?),\s*OUT\d(?:\((.*?)\))?\)",
                                                (ROOT / "include/hint.def").read_text(), re.M | re.S):
    NEW[kind] = (int(number), re.findall(r"(FELT|CELL|POINTER|IGNORED)", inputs), len(outputs.split(",")) if outputs else 0)
START = {"SPLIT": [77, 10, 9], "DIVMOD": [2**200 + 9, 11], "DIV256": [2**100 + 9, 2**90 + 5, 7, 6],
         "DIV512": [9, 5, 4, 2**90, 7, 6], "U256_INV": [5, 0, 7, 0], "SQRT256": [2**100 + 9, 5], "FIELD_SQRT": [4]}
STATEFUL = {"ALLOC", "SYSCALL", "POINT", "ARC_FIRST", "ARC_SECOND", "ALLOC_CONST", "CIRCUIT", "PRINT", "OLD_ALL_ACCESSES"}
BIG = [2**128 - 1, 2**128 - 1]


def pairs_of_words(kind):
    """Numbers of two words at which a division, a root or an inverse changes."""
    if kind == "DIV256":
        for a in ([0, 0], [6, 0], [7, 0], [8, 0], [5, 1], [6, 1], [7, 1], BIG):
            yield from (a + b for b in ([0, 0], [1, 0], [7, 0], [0, 1], [6, 1], BIG))
    if kind == "DIV512":
        for a in ([0] * 4, [6, 1, 0, 0], [5, 1, 0, 0], [0, 0, 1, 0], [0, 0, 0, 1], BIG + BIG, BIG + [0, 0]):
            yield from (a + b for b in ([0, 0], [1, 0], [0, 1], [6, 1], BIG, [0, 2**127]))
    if kind == "U256_INV":
        for n in ([0, 0], [1, 0], [2, 0], [7, 0], [6, 0], [9, 0], [0, 1], [1, 1], BIG):
            yield from (b + n for b in ([0, 0], [1, 0], [2, 0], [3, 0], [6, 0], [7, 0], [8, 0], [0, 1], [1, 1], BIG))
    if kind == "SQRT256":
        yield from ([n % 2**128, n >> 128] for r in (1, 2**64, 2**64 + 1, 2**127, 2**128 - 1) for n in near(r * r) + [r * r + 2 * r])
        yield BIG
    if kind == "SPLIT":
        yield from ([v, s, m] for s in (1, 2, 2**127, 2**128) for m in (0, 1, 9, 2**128 - 1) for v in (0, s * m - 1 if s * m else 0, s * m, s * m + s - 1, s * m + s, P - 1))
    if kind == "FIELD_SQRT":
        yield from ([x] for x in (3, 5, 6, 7, 9, 12, P - 4, P - 9))


def new(kind, inputs, outputs=None):
    number, _, n = NEW[kind]
    return step("new", str(number), *inputs, "/", *(outputs or [ref(OUT + i) for i in range(n)]))


def new_cases(kind):
    number, roles, n = NEW[kind]
    rule, refs = f"new {kind}", [ref(FP + i) for i in range(len(roles))]
    more = [new("ARC_FIRST", [], [ref(OUT)]), new("ARC_SECOND", [], [ref(OUT + 1)])] if kind == "ARCS" else []
    pointers = [(i, Ptr(RANGE)) for i, r in enumerate(roles) if r == "POINTER"]
    felts = [i for i, r in enumerate(roles) if r != "POINTER"]

    def ask(values, name="", inputs=refs, outputs=None, stack=()):
        return Case(rule, " ".join([*map(show, values), name]).strip(), [new(kind, inputs, outputs)] + more,
                    [*pointers, *zip(felts, values), *stack])
    base = START.get(kind, [5, 2**140, 7][:len(felts)])
    seen = set()
    for values in [*vary(base, [], 2 if len(felts) < 4 else 1), *pairs_of_words(kind)]:
        c = ask([x % P if isinstance(x, int) else x for x in values])
        if c.name not in seen:
            seen.add(c.name)
            yield c
    if kind in ("LT", "LE", "LE_ADDR", "SPLIT", "DIVMOD", "WIDE"):      # a constant takes a shorter way
        for x in FEW + [2**192, 2**192 - 1] + ODD:
            for y in (1, 2, 11, 2**64, 2**128, 2**128 + 1, 2**192, P - 1):
                yield ask([x] + base[1:], f"constant {show(y)}", [refs[0], f"#{y:x}"] + refs[2:])
    for i in range(len(roles)):
        for form, stack in {"[fp-9]": 0, "[[fp+30]+0]": Ptr(1, FP), "[[fp+30]-9]": Ptr(1, FP), "[[fp+30]+0] ": 7, "#5": 0,
                            "[fp+30]+#1": 4, "[fp+30]*#2": 4, "[fp+30]+#1 ": Ptr(RANGE), "[fp+30]*#1": Ptr(RANGE), "[fp+30]+[fp+31]": 4,
                            f"[fp+30]+#{P - 1:x}": Ptr(RANGE, 1), f"[fp+30]+#{P - 2:x}": Ptr(RANGE, 1), "[fp+30]*[fp+31]": 4,
                            "[fp+31]+[fp+30]": Ptr(RANGE)}.items():
            if roles[i] != "POINTER" or form[0] == "[" and form[1] == "f" and "*" not in form and "+[" not in form:
                yield ask(base, f"operand {i} is {form.strip()} {show(stack)}", refs[:i] + [form.strip()] + refs[i + 1:], stack=[(30, stack), (31, 1)])
        if roles[i] == "POINTER":
            yield from (ask(base, f"pointer {i} is {show(x)}", stack=[(i, x)]) for x in (7, None, Ptr(RANGE, 5), Ptr(DATA), Ptr(RANGE, 2**64 - 2)))
    for i in range(n):
        outs = [ref(OUT + j) for j in range(n)]
        yield ask(base, f"output {i} before the stack", outputs=outs[:i] + ["[fp-9]"] + outs[i + 1:])
        yield from (ask(base, f"output {i} is {show(x)}", stack=[(OUT - FP + i, x)]) for x in (0, 1, 7, Ptr(DATA)))
        if i:
            yield ask(base, f"output {i} is output 0", outputs=outs[:i] + outs[:1] + outs[i + 1:])


# ---- Dictionaries of Cairo 1 ----------------------------------------------------------
ARENA = ("RANGE128", "NONE", "ARENA")
DICT = 7                            # the segment of the first dictionary


def dict_cases():
    arena = lambda count=0, info=Ptr(3): [((4, 0), info), ((4, 1), count), ((4, 2), 0)]
    make = new("DICT_ALLOC", [ref(FP)])
    at = lambda n: f"[fp+1]+#{n % P:x}"
    first = [(0, Ptr(4, 3)), (1, Ptr(DICT))]

    def ask(kind, name, items, stack=(), cells=(), builtins=ARENA):
        return Case(f"new {kind}", name, items, [*first, *stack], [*arena(), *cells], builtins)
    for n in (0, 1, 2, 2**64 - 1, 2**64, P - 1, Ptr(3), None):
        yield ask("DICT_ALLOC", f"count is {show(n)}", [make], cells=arena(n, Ptr(3)) if n == 0 else [((3, 9), 1)] + [((5, 0), Ptr(3)), ((5, 1), n)],
                  stack=[] if n == 0 else [(0, Ptr(5, 3))])
    for x in (Ptr(5, 2), Ptr(5, 0), Ptr(5, 4), 7, None):
        yield ask("DICT_ALLOC", f"arena at {show(x)}", [make], [(0, x)], [((5, 0), Ptr(3)), ((5, 1), 0)])
    yield ask("DICT_ALLOC", "info is a felt", [make], [(0, Ptr(5, 3))], [((5, 0), 7), ((5, 1), 0)])
    yield ask("DICT_ALLOC", "twice", [make, make])
    entry = lambda i, key: [new("DICT_INIT", [at(3 * i), ref(FP + key)]), put(1, 3 * i, key), new("DICT_UPDATE", [at(3 * i + 3), ref(FP + key + 1)])]
    out = lambda i: [ref(OUT + 12 + i)]
    for key in EDGES[:3] + [2**128 - 1, 2**128, P - 1] + ODD:
        for value in (0, 5, P - 1, Ptr(DATA), None):
            for kind, items in {"DICT_INIT": [new("DICT_INIT", [at(3), ref(FP + 4)])], "DICT_READ": [new("DICT_READ", [at(3), ref(FP + 4)], out(0))],
                                "DICT_WRITE": [new("DICT_WRITE", [at(3), ref(FP + 4), ref(FP + 5)]), new("DICT_READ", [at(6), ref(FP + 4)], out(0))],
                                "DICT_UPDATE": [new("DICT_READ", [at(3), ref(FP + 2)], out(1))]}.items():
                yield ask(kind, f"key {show(key)} value {show(value)}", [make] + (entry(0, 2) if value is not None else entry(0, 2)[:1]) + items, [(2, key), (3, value), (4, key), (5, 9)])
            yield ask("DICT_INIT", f"key {show(key)} beside 1 value {show(value)}", [make, *entry(0, 2), new("DICT_INIT", [at(3), ref(FP + 4)])], [(2, 1), (3, value), (4, key)])
    for x in (Ptr(DICT), Ptr(DICT, 1), Ptr(DICT, 2), Ptr(DICT, 3), Ptr(DICT, 2**64 - 1), Ptr(1), Ptr(RANGE), 7, None):
        for kind, items in {"DICT_INIT": [new("DICT_INIT", [ref(FP + 6), ref(FP + 4)])], "DICT_READ": [new("DICT_READ", [ref(FP + 6), ref(FP + 4)], out(0))],
                            "DICT_WRITE": [new("DICT_WRITE", [ref(FP + 6), ref(FP + 4), ref(FP + 5)])],
                            "DICT_UPDATE": [put(1, 0, 4), new("DICT_UPDATE", [ref(FP + 6), ref(FP + 5)])],
                            "DICT_INDEX": [new("DICT_INDEX", [ref(FP + 6)], out(0))]}.items():
            for before in ([make], []):
                yield ask(kind, f"at {show(x)}{'' if before else ' without a dictionary'}", before + items[0 if before else -1:], [(4, 5), (5, 9), (6, x)])
    second = arena() + [((4, 3), Ptr(3)), ((4, 4), 1), ((4, 5), 0)]
    for name, key in (("DICT_INDEX", None), ("DICT_INIT", 5), ("DICT_INIT", 37)):    # each dictionary has its own keys
        last = new(name, ["[fp+6]"] if key is None else ["[fp+6]", ref(FP + 5)], None if key else out(0))
        yield ask(name, f"of the second {show(key)}", [make, *entry(0, 2), new("DICT_ALLOC", [ref(FP + 7)]), last], [(2, 5), (3, 9), (5, key), (6, Ptr(DICT + 1, 3)), (7, Ptr(4, 6))], second)
    # Squash: the counts, then every hint of the loop in and out of turn.
    start = lambda n: new("DICT_SQUASH", [ref(FP), ref(FP), n])
    access, skip, delta, more, following = (new("DICT_ACCESS", [ref(FP + 1)]), *(new(k, [], out(i)) for i, k in enumerate(("DICT_SKIP", "DICT_DELTA", "DICT_CONTINUE", "DICT_NEXT"))))
    lists = {"one": [5], "same": [5, 5], "two": [5, 6], "back": [6, 5], "mixed": [9, 5, 9, 5, 9], "small": [1, 2**128 - 1], "big": [2**128, 1],
             "field": [P - 1, 0, 2**128 - 1], "pointer": [5, Ptr(1)], "many": [i * 7 % 5 for i in range(130)], "wide": [300 - i % 2 for i in range(130)]}
    for name, keys in lists.items():
        cells = [((5, 3 * i), x) for i, x in enumerate(keys)]
        stack = [(0, Ptr(5)), (1, Ptr(RANGE)), (2, len(keys))]
        for n in (0, 1, len(keys) - 1, len(keys), len(keys) + 1, 2**64 - 1, 2**64, P - 1, Ptr(1), None):
            yield ask("DICT_SQUASH", f"{name} count {show(n)}", [start(ref(FP + 2))], stack + [(2, n)], cells)
        for kind, hint in (("DICT_ACCESS", access), ("DICT_SKIP", skip), ("DICT_DELTA", delta), ("DICT_CONTINUE", more), ("DICT_NEXT", following)):
            for before in ([], [delta], [following], [delta, following], [following, delta], [delta] * 3):
                turn = " ".join("next" if h is following else "delta" for h in before)
                # Outputs of the steps before go to other cells than the last one.
                moved = [new("DICT_NEXT" if h is following else "DICT_DELTA", [], [ref(OUT + i)]) for i, h in enumerate(before, 2)]
                yield ask(kind, f"{name} after {turn or 'the start'}", [start(ref(FP + 2))] + moved + [hint], stack, cells)
    for kind, hint in (("DICT_ACCESS", access), ("DICT_SKIP", skip), ("DICT_DELTA", delta), ("DICT_CONTINUE", more), ("DICT_NEXT", following)):
        yield ask(kind, "without a list", [hint], [(1, Ptr(RANGE))])
    yield from (ask("DICT_SQUASH", f"accesses at {show(x)}", [start("#1")], [(0, x)], [((5, 0), 7)]) for x in (Ptr(5), Ptr(5, 1), Ptr(9), 7, None))


def rest():
    """Hints that keep something, and pointers in instructions."""
    for x in EDGES + ODD:
        size = lambda i, n: new("ALLOC_CONST", [n], [ref(OUT + i)])
        yield Case("new ALLOC_CONST", show(x), [size(0, ref(FP)), size(1, "#2"), size(2, "#0")], [(0, x)])
    yield Case("new ALLOC_CONST", "between others", [new("ALLOC", []), new("ALLOC_CONST", ["#5"], [ref(OUT + 1)]), new("ALLOC", [], [ref(OUT + 2)]), new("ALLOC_CONST", ["#5"], [ref(OUT + 3)])])
    for x in (None, 0, Ptr(DATA), Ptr(DATA + 1), Ptr(DATA + 2)):
        yield Case("new ALLOC", f"output is {show(x)}", [new("ALLOC", [])], [(20, x)])
    for kind in ("ARC_FIRST", "ARC_SECOND"):
        yield Case(f"new {kind}", "without arcs", [new(kind, [])])
        for a, b in ((1, 2), (2, 1), (1, P - 1), (P - 2, P - 1), (0, 0), (0, P - 1), (P // 3, 2 * (P // 3)), (P // 3 + 1, 2 * (P // 3) + 1), (HALF, 5)):
            yield Case(f"new {kind}", f"after {show(a)} {show(b)}", [new("ARCS", [ref(FP), ref(FP + 1), ref(FP + 2)]), new(kind, [])], [(0, Ptr(RANGE)), (1, a), (2, b)])
    for a in (Ptr(DATA), Ptr(DATA, 1), Ptr(DATA, 5), Ptr(DATA + 1), 7, None):
        for b in (Ptr(DATA), Ptr(DATA, 2), Ptr(DATA, 3), Ptr(DATA, 4), Ptr(DATA, 5)):
            yield Case("new PRINT", f"{show(a)} to {show(b)}", [new("PRINT", [ref(FP), ref(FP + 1)])], [(0, a), (1, b)], [((DATA, 0), 1), ((DATA, 1), P - 1), ((DATA, 2), Ptr(1)), ((DATA, 4), 1)])
    for i in "OLD_ALL_ACCESSES".split():
        yield Case(f"new {i}", "writes nothing", [new(i, [])])
