"""One question of cases.py: code with hints, a stack, some memory and a number of steps.

With the values that stand next to a limit, and the words of a question."""
from pathlib import Path
import re
from functools import cache

ROOT = Path(__file__).resolve().parents[2]
P = 2**251 + 17 * 2**192 + 1
FP, AP, OUT = 8, 60, 28             # inputs begin at [fp], outputs at [fp+20]
RANGE, DATA = 2, 3                  # the segments of the range checks and of an array
JMP = [0x10780017FFF7FFF, 2]        # jmp rel 2: a step that does nothing


class Ptr:
    def __init__(self, seg, off=0):
        self.seg, self.off = seg, off


def near(*limits):
    return [x + d for x in limits for d in (-1, 0, 1)]


HALF = P // 2
FEW = [0, 1, 2, 2**64, 2**128 - 1, 2**128, HALF, HALF + 1, P - 1]
EDGES = sorted({x % P for x in [0, 1, 2, 3, HALF - 1, HALF + 2, P // 3, P // 3 + 1, 2 * (P // 3), P - 1, P - 2, P - 3]
                + near(2**63, 2**64, 2**96, 2**127, 2**128, 2**192, 2**250, 2**251, HALF)
                + [-x for x in near(2**64, 2**127, 2**128)]})
ODD = [Ptr(DATA, 5), Ptr(1, 3), None]       # a pointer to an array, one to the stack, and no value


def show(x, seg=":"):
    """A number as the nearest round one. read() is the inverse."""
    if x is None:
        return "-"
    if isinstance(x, Ptr):
        return f"{x.seg}{seg}{x.off}"
    return named(x)


@cache
def named(x):
    if x < 10000:
        return str(x)
    for name, y in ROUND:
        if abs(x - y) < 1000:
            return name + (f"{x - y:+d}" if x != y else "")
    return hex(x)


ROUND = [("p", P), ("p/2", HALF)] + [(f"2^{i}", 2**i) for i in range(20, 252)] + [
    (f"p-2^{i}", P - 2**i) for i in range(20, 251)]


class Case:
    """rule and name say what is asked. items are (hints, words) for one step each."""
    def __init__(self, rule, name, items, stack=(), cells=(), builtins=("RANGE128",), check=False, end=None, moves=()):
        self.rule, self.name, self.items, self.builtins = rule, name, items or [(None, JMP)], builtins
        self.moves = moves              # where each temporary segment goes
        self.end = end or ("check" if check else "run")
        self.cells = {(1, FP - 1): 0, **{(1, FP + i): x for i, x in stack}, **dict(cells)}      # a later one replaces

    def lines(self):
        code, hints = [], []
        for hint, words in self.items:
            if hint:
                hints.append(f"{hint[0]} {len(code)} {' '.join(hint[1:])}")
            code += words
        yield f"case {' '.join(self.builtins) or 'NONE'}"
        yield f"code {' '.join(map(hex, code))}"
        yield from hints
        for to in self.moves:
            yield f"move {show(to)}"
        for (seg, off), x in self.cells.items():
            if x is not None:
                yield f"cell {seg}:{off} {show(x) if isinstance(x, Ptr) else hex(x)}"
        yield f"{self.end} {len(self.items)} {AP} {FP}"


def ref(at):
    return f"[fp{at - FP:+d}]"


def step(*hint):
    return (hint, JMP)


def vary(base, limits, cross=2):
    """base with one value changed, then pairs of neighbours, then equal ones."""
    yield base
    for i in range(len(base)):
        for x in EDGES + [y % P for y in limits] + ODD:
            yield base[:i] + [x] + base[i + 1:]
    for i in range(min(cross, len(base) - 1)):
        for x in FEW + ODD[:1] + [y % P for y in limits]:
            for y in FEW + ODD[:1]:
                yield base[:i] + [x, y] + base[i + 2:]


# ---- Instructions that write one cell behind a pointer and read one -------------------
def put(pointer, offset, value):
    """assert [[fp+pointer]+offset] = [fp+value]"""
    return (None, [value + 2**15 | (pointer + 2**15) << 16 | (offset + 2**15) << 32 | 0x4003 << 48])


def get(pointer, offset):
    """[ap] = [[fp+pointer]+offset]; ap++"""
    return (None, [2**15 | (pointer + 2**15) << 16 | (offset + 2**15) << 32 | 0x4802 << 48])
