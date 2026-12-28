"""Questions about single instructions and about temporary segments."""
from question import *  # noqa: F403


def instruction(flags, dst=0, op0=0, op1=0, extension=0, after=(2,)):
    word = dst + 2**15 | (op0 + 2**15) << 16 | (op1 + 2**15) << 32 | flags << 48 | extension << 63
    return [(None, [word, *after])]


def cpu_cases():
    """Single instructions. The registers belong to the answer."""
    def ask(rule, name, item, stack, cells=()):
        return Case(f"cpu {rule}", name, item, stack, cells, end="regs")

    # What stands in the flags: the sources, the result, the jump, the step of ap, and the opcode.
    parts = {"op1": (2, 8), "res": (5, 4), "pc": (7, 8), "ap": (10, 4), "opcode": (12, 8), "dst": (0, 2), "op0": (1, 2)}
    array = [((DATA, i), 7 + i) for i in range(3)]
    top = [((1, AP - 1), 5), ((1, AP), 9), ((1, AP + 1), 6)]
    put = lambda **set_: sum(n << parts[k][0] for k, n in set_.items())
    # Each valid pair of all parts, from a stack where it can work.
    for op1 in (0, 1, 2, 4):
        for res in range(3):
            for pc in (0, 1, 2, 4):
                for ap in range(3):
                    for opcode in (0, 1, 2, 4):
                        flags = put(op1=op1, res=res, pc=pc, ap=ap, opcode=opcode, dst=opcode != 1, op0=opcode != 1)
                        at = {0: (0 if pc == 4 else -1, -1 if res == 0 else 0, 1), 1: (0, 1, 1), 2: (-2, 0, -1), 4: (0, -1 if res == 0 and op1 else 0, 1)}[opcode]
                        for a, b in ((Ptr(DATA), 2), (3, 2)):
                            if opcode == 2:
                                stack, cells = [(-2, 7), (-1, Ptr(0, 1)), (0, a)], array + top[1:2]
                            else:
                                stack = [(0, a), (1, b)]
                                cells = array + (top[:1] if opcode == 1 else top)
                            yield ask("FLAGS", f"{flags:#06x} {show(a)}", instruction(flags, *at), stack, cells)
    # Each value of one part of a good instruction, also those that have no meaning.
    good = {"jump": (0x0107, -1, -1, 1), "call": (0x1104, 0, 1, 1), "ret": (0x208B, -2, -1, -1), "add": (0x402A, 0, 0, 1), "add ap": (0x0407, -1, -1, 1),
            "jnz": (0x0207, 0, -1, 1), "copy": (0x480B, 0, -1, 1), "mul": (0x4847, 0, 0, 1)}
    frame = [(-2, 7), (-1, Ptr(0, 1)), (0, 3), (1, 2)]
    for name, (flags, *at) in good.items():
        for part, (shift, count) in parts.items():
            for n in range(count):
                changed = flags & ~(count - 1 << shift) | n << shift
                yield ask("FLAGS", f"{name} with {part} {n}", instruction(changed, *at), frame if name == "ret" else frame[2:])
        for extension in (0, 1, 2, 3, 4, 5, 8, 2**64, P >> 63):
            word = instruction(flags, *at, extension)[0][1][0]
            yield ask("FLAGS", f"{name} with extension {extension}", [(None, [word % P, 2])], frame if name == "ret" else frame[2:])
        for i, offsets in enumerate(((-1, 0, 0), (1, 0, 0), (0, -1, 0), (0, 1, 0), (0, 0, -1), (0, 0, 1))):
            yield ask("FLAGS", f"{name} with other offsets {i}", instruction(flags, *(a + b for a, b in zip(at, offsets))), [*frame, (2, 4)])
    # Offsets at the ends of the stack and of 16 bits.
    for off in (-2**15, -61, -60, -9, -8, 2**15 - 1):
        for reg in (0, 1):
            yield ask("FLAGS", f"copies from {'fp' if reg else 'ap'}{off:+d}", instruction(0x4800 | (8 if reg else 16) | 2, 0, -1, off), [])
    # Where a jump goes, and what is added to ap.
    for n in (0, 1, 2, 3, -1, -2, 2**15, 2**63, 2**64 - 1, 2**64, 2**128, HALF, HALF + 1):
        for name in ("jump", "call", "jnz", "add ap"):
            flags, *at = good[name]
            yield ask("JUMPS", f"{name} by {show(n % P)}", instruction(flags, *at, after=(n % P,)), [(0, 3)])
    for x in (Ptr(0), Ptr(0, 1), Ptr(0, 2), Ptr(0, 9), Ptr(1), Ptr(DATA), Ptr(0, 2**63), 5, None):
        for name, flags in (("absolute", 0x008B), ("relative", 0x010B), ("if", 0x020B)):
            yield ask("JUMPS", f"{name} to {show(x)}", instruction(flags, 1 if name == "if" else -1, -1, 0), [(0, x), (1, 1)])
        yield ask("JUMPS", f"adds {show(x)} to ap", instruction(0x040B, -1, -1, 0), [(0, x)])
        yield ask("JUMPS", f"returns to {show(x)}", instruction(0x208B, -2, -1, -1), [(-2, Ptr(1, 4)), (-1, x)])
        yield ask("JUMPS", f"returns with fp {show(x)}", instruction(0x208B, -2, -1, -1), [(-2, x), (-1, Ptr(0, 1))])
    m31 = 2**31 - 1
    pack = lambda *n: sum(x << 36 * i for i, x in enumerate(n))
    small = [0, 1, pack(1, 2, 3, 4), pack(m31 - 1, m31 - 1, m31 - 1, m31 - 1), pack(0, 1), pack(0, 0, 0, 1),
             *(x << 36 * i for i in range(4) for x in (m31, 2**31, 2**35)), 2**144 - 1, 2**144, 2**251, P - 1, Ptr(DATA), None]
    for a in small:
        for b in small:
            for name, op in (("+", 0x402A), ("-", 0x4029), ("*", 0x404A), ("/", 0x4049)):
                yield ask("QM31", f"{show(a)} {name} {show(b)}", instruction(op, 0, 0, 1, 3), [(0, a), (1, b)])
    message = lambda n: [((DATA, i), 2**i) for i in range(8)] + [((DATA, 8 + i), 3 * i) for i in range(16)]
    ways = {"state": 0, "message": 1, "counter": 2, "output": AP - FP}
    usual = {0: Ptr(DATA), 1: Ptr(DATA, 8), 2: 64, AP - FP: Ptr(DATA + 1, 3)}
    for end in (1, 2):
        blake = lambda name, stack=usual, cells=(): ask("BLAKE", f"{end}: {name}", instruction(0x080B, 2, 0, 1, end), list(stack.items()), message(0) + list(cells))
        yield blake("as usual")
        for what, at in ways.items():
            for x in (0, 1, 2**32 - 1, 2**32, 2**64, P - 1, Ptr(DATA), Ptr(DATA, 1), Ptr(DATA, 9), Ptr(1, 100), None):
                yield blake(f"{what} is {show(x)}", {**usual, at: x})
        for i in (0, 7, 8, 23):
            for x in (0, 2**32 - 1, 2**32, 2**64, 2**128, P - 1, Ptr(DATA), None):
                yield blake(f"word {i} is {show(x)}", cells=[((DATA, i), x)])
        for i in (0, 7):
            for x in (0, Ptr(DATA)):
                yield blake(f"output {i} is there as {show(x)}", cells=[((DATA + 1, 3 + i), x)])


def pointer_cases():
    """Pointers in sums, products and jumps."""
    # [ap] = [fp] + [fp+1], then [fp] = [ap] + [fp+1], which subtracts, a product, and a jump if not zero.
    three = lambda dst, a, b, flags: (None, [dst + 2**15 | (a + 2**15) << 16 | (b + 2**15) << 32 | flags << 48])
    felts = [0, 1, 5, 2**63, 2**64 - 1, 2**64, P - 6, P - 5, P - 1]
    for a in felts[:3] + [P - 1, Ptr(DATA), Ptr(DATA, 5), Ptr(DATA, 2**63), Ptr(1, 5), None]:
        for b in felts + [Ptr(DATA), Ptr(DATA, 5), Ptr(DATA, 6), Ptr(1, 5), None]:
            for name, op in (("+", three(0, 0, 1, 0x402A)), ("-", three(0, 0, 1, 0x4029)), ("*", three(0, 0, 1, 0x404A))):
                yield Case("cpu POINTERS", f"{show(a)} {name} {show(b)}", [op], [(0, a), (1, b)])
    for a in EDGES + ODD:
        yield Case("cpu POINTERS", f"jump if {show(a)}", [(None, [2**15 | (2**15 - 1) << 16 | (2**15 + 1) << 32 | 0x207 << 48, 2])], [(0, a)])


def temporary_cases():
    """Temporary segments that move behind each other or to where something is."""
    temp = lambda k, *values: [((-k, i), x) for i, x in enumerate(values)]
    there = lambda at, *values: [((DATA, at + i), x) for i, x in enumerate(values)]
    to = lambda *moves: [Ptr(*x) for x in moves]
    seen = [(0, Ptr(-1)), (1, Ptr(-1, 2))]
    one = temp(1, 7, 8, Ptr(-1, 1), None, 9)
    end = 2**64
    for name, moves, cells in (
            ("to the start", to((3, 0)), one), ("behind a hole", to((3, 5)), one), ("nothing", to((3, 5)), []),
            ("onto equal cells", to((3, 0)), one + there(0, 7, 8)), ("onto another number", to((3, 0)), one + there(0, 7, 9)),
            ("onto the hole of it", to((3, 0)), one + there(3, 6)), ("onto an equal pointer", to((3, 0)), one + there(2, Ptr(3, 1))),
            ("onto another pointer", to((3, 0)), one + there(2, Ptr(3, 2))), ("onto the pointer itself", to((3, 0)), one + there(2, Ptr(-1, 1))),
            ("behind another", to((-2, 3), (3, 1)), one + temp(2, 1, 2, 3)), ("before another", to((3, 1), (-1, 5)), one + temp(2, 1, 2, 3)),
            ("onto an equal one", to((-2, 0), (3, 1)), one + temp(2, 7, 8)), ("onto an unequal one", to((-2, 0), (3, 1)), one + temp(2, 7, 9)),
            ("three in a row", to((-2, 5), (-3, 1), (4, 2)), one + temp(2, Ptr(-3)) + temp(3, Ptr(-1))), ("a circle", to((-2, 1), (-1, 1)), one),
            ("onto itself", to((-1, 0)), one), ("a circle of three", to((-2, 0), (-3, 0), (-1, 0)), one), ("to a missing one", to((-2, 0)), one),
            ("into a circle", to((-2, 0), (-3, 0), (-2, 0)), one), ("onto the stack", to((1, 100)), one),
            *((f"pointers to {show(Ptr(3, end - k))}", to((3, end - k)), []) for k in (1, 2, 3)),
            *((f"behind another by {show(Ptr(-2, end - k))}", to((-2, end - k), (3, 1)), []) for k in (1, 2, 3, 4))):
        yield Case("memory TEMPORARY", name, None, seen, cells, moves=moves)
