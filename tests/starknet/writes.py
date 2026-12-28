"""Classes that no compiler makes: they write behind the arrays that they are given.

    writes.py DIR [COUNT SEED]

It writes hand.casm.json and hand.json, a Cairo 1 and a Cairo 0 class, and writes.cases,
the calls of them and of the public ../legacy/fixtures/security.json. packets.py adds
syscalls with arguments at their limits. COUNT more calls are drawn. The reference answers all of them, and ../writes.py compares."""
import json
from math import isqrt
from pathlib import Path
from random import Random
import sys

from packets import add_new, add_old

PRIME = 2**251 + 17 * 2**192 + 1
# Contracts: the Cairo 1 class metered by gas and by steps, then the three of Cairo 0.
GAS, STEPS, HAND, SECURITY = 0x100, 0x200, 0x300, 0x400
MANY = 1_000_000
RET = 0x208B7FFF7FFF7FFE
HINTS = json.loads((Path(__file__).parents[1]/"legacy/hints.json").read_text())
CONSTANTS = json.loads((Path(__file__).parents[1]/"legacy/constants.json").read_text())
SPLIT_INT = ("memory[ids.output] = res = (int(ids.value) % PRIME) % ids.base\n"
             "assert res < ids.bound, f'split_int(): Limb {res} is out of range.'")
SPLIT, SQRT = (next(text for text, (kind, *_) in HINTS.items() if kind == name) for name in ("SPLIT", "SQRT"))


def text(s):
    return int.from_bytes(s.encode(), "big")


def word(flags, dst, op0, op1):
    return flags << 48 | op1 + 0x8000 << 32 | op0 + 0x8000 << 16 | dst + 0x8000


class Entry:
    """The code of one entry point. top is ap-fp, so that a cell can be named from fp."""

    def __init__(self, contract, name, builtins=()):
        self.c, self.name, self.builtins = contract, name, list(builtins)
        self.code, self.hints, self.fixes, self.top, self.sent, self.words = [], {}, [], 0, 0, []

    def op(self, flags, dst, op0, op1, *more):
        self.code += [word(flags, dst, op0, op1), *more]
        self.top += flags >> 11 & 1
        return self.top-1

    def number(self, n):
        return self.op(0x4806, 0, -1, 1, n % PRIME)

    def copy(self, cell):
        return self.op(0x480A, 0, -1, cell)

    def add(self, cell, n):
        return self.op(0x4826, 0, cell, 1, n % PRIME)

    def load(self, cell, off):
        """[ap] = [[fp+cell]+off]"""
        return self.op(0x4802, 0, cell, off)

    def store(self, cell, off, value):
        """[[fp+cell]+off] = [fp+value], which also compares."""
        self.op(0x4003, value, cell, off)

    def same(self, cell, n):
        self.op(0x4007, cell, -1, 1, n % PRIME)

    def fail(self):
        self.same(self.number(1), 2)

    def program(self, off=0):
        """A pointer to the first free cell behind the program, plus off."""
        self.code += [0x1104800180018000, 4]            # call a function that gives
        at = len(self.code)                             # the address behind the call
        self.code += [0x10780017FFF7FFF, 4, word(0x480A, 0, -1, -1), RET]
        self.top += 3
        cell = self.add(self.top-1, 0)
        self.fixes.append((len(self.code)-1, at, off))
        return cell

    def call(self, contract, selector, start, end):
        """Call with the arguments between two cells that point. Gives where the result is."""
        sys = self.system
        if self.c.old:
            for i, x in enumerate([self.number(text("CallContract")), self.number(contract),
                                   self.number(selector), end, start]):
                self.store(sys, self.sent+i, x)
            self.syscall("call_contract")
            size = self.load(sys, self.sent+5)
            start = self.load(sys, self.sent+6)
            self.sent += 7
            return start, self.op(0x482A, 0, start, size)
        else:
            for i, x in enumerate([self.number(text("CallContract")), self.gas(), self.number(contract),
                                   self.number(selector), start, end]):
                self.store(sys, self.sent+i, x)
            self.syscall("")
            self.sent += 10
            self.left = self.sent-4
            return self.load(sys, self.sent-2), self.load(sys, self.sent-1)

    def syscall(self, name):
        """The next instruction runs it. Cairo 0 names a cell at a distance from ap."""
        cell = self.add(self.system, self.sent)
        self.hints[len(self.code)] = name
        self.copy(cell)


class New(Entry):
    """Cairo 1: builtins, gas, syscalls, arguments, then the frame."""
    system, start, end = -5, -4, -3
    left = None                             # where the last syscall says how much gas is left

    def gas(self):
        return -6 if self.left is None else self.load(self.system, self.left)

    def info(self):
        self.store(self.system, 0, self.number(text("GetExecutionInfo")))
        self.store(self.system, 1, self.gas())
        self.syscall("")
        self.sent, self.left = 5, 2
        return self.load(self.system, 4)

    def arcs(self, cell):
        """A hint that writes four cells itself, at the address in cell."""
        self.copy(cell)
        self.hints[len(self.code)] = {"AssertLeFindSmallArcs": {
            "range_check_ptr": {"Deref": {"register": "AP", "offset": -1}},
            "a": {"Immediate": "0x1"}, "b": {"Immediate": "0x5"}}}
        self.number(0)

    def arguments(self):
        return self.start, self.end

    def finish(self, start=None, end=None, moved=0):
        start = self.start if start is None else start
        end = start if end is None else end
        gas, n = self.gas(), len(self.builtins)
        zero = self.number(0)
        for i in range(n):
            self.add(-6-n+i, moved)
        self.copy(gas)
        self.add(self.system, self.sent)
        self.copy(zero)
        self.copy(start)
        self.copy(end)
        self.code.append(RET)


class Old(Entry):
    """Cairo 0: selector, implicit arguments, size and arguments, then the frame."""
    system = None

    def begin(self):
        self.system = self.load(-5, 0)

    def arguments(self):
        return -3, self.op(0x482A, 0, -3, -4)

    def split_int(self, cell):
        """A hint that writes 12 % 5 itself, at the address in cell."""
        for n in [12, 5, 5]:
            self.number(n)
        self.copy(cell)
        self.hints[len(self.code)] = SPLIT_INT
        self.number(0)

    def limit(self, hint, outputs):
        """A hint with arguments of the call, and what it has to write next to ap."""
        self.load(-3, 0)
        self.load(-3, 1)
        self.load(-3, 2)
        self.add(self.system, self.sent)
        self.hints[len(self.code)] = hint
        for i in range(outputs):
            self.load(-3, 1+i)
        self.number(0)

    def finish(self, start=None, size=0, moved=0):
        n = self.number(size)
        self.add(self.system, self.sent+moved)
        self.copy(n)
        self.copy(-3 if start is None else start)
        self.code.append(RET)


class Contract:
    def __init__(self, old):
        self.old, self.entries, self.constructor = old, [], None

    def entry(self, name, builtins=()):
        e = (Old if self.old else New)(self, name, builtins)
        self.entries.append(e)
        if self.old:
            e.begin()
        return e

    def link(self):
        """One program. Behind Cairo 1 code Starknet puts a word and a pointer."""
        code, hints, at = [], {}, {}
        size = sum(len(e.code) for e in self.entries)
        for e in self.entries:
            at[e.name] = len(code)
            for i, here, off in e.fixes:
                e.code[i] = size+(0 if self.old else 2)-len(code)-here+off
            for pc, name in e.hints.items():
                hints[len(code)+pc] = name
            code += e.code
        return code, hints, at

    def json(self):
        code, hints, at = self.link()
        told = [{"name": "error_message", "start_pc": at[e.name]+a, "end_pc": at[e.name]+b, "value": "words of the class",
                 "flow_tracking_data": None} for e in self.entries for a, b in e.words]
        entries = [{"selector": hex(text(e.name)), "offset": at[e.name],
                    **({} if self.old else {"builtins": e.builtins})} for e in self.entries]
        entries.sort(key=lambda e: int(e["selector"], 16))
        named = [x for x in entries if self.constructor and x["selector"] == hex(text(self.constructor))]
        table = {"EXTERNAL": [x for x in entries if x not in named], "L1_HANDLER": [], "CONSTRUCTOR": named}
        if not self.old:
            last = {"SystemCall": {"system": {"Deref": {"register": "AP", "offset": -1}}}}
            return {"prime": hex(PRIME), "compiler_version": "2.19.0", "bytecode": [hex(x) for x in code],
                    "bytecode_segment_lengths": len(code), "hints": [[pc, [name or last]] for pc, name in hints.items()],
                    "entry_points_by_type": table}
        flow = {"ap_tracking": {"group": 0, "offset": 0}, "reference_ids": {
            f"hand.{name}": i for i, name in enumerate(["syscall_ptr", "output", "bound", "base", "value", "root", "high", "low"])}}
        return {"entry_points_by_type": table, "program": {
            "attributes": told, "builtins": [], "compiler_version": "0.14.0.1", "data": [hex(x) for x in code],
            "hints": {str(pc): [{"accessible_scopes": ["hand"], "flow_tracking_data": flow, "code":
                      name if "\n" in name else
                      f"syscall_handler.{name}(segments=segments, syscall_ptr=ids.syscall_ptr)"}]
                      for pc, name in hints.items()},
            "identifiers": {name: {"type": "const", "value": int(n)} for name, n in CONSTANTS["SPLIT"].items()}, "main_scope": "hand", "prime": hex(PRIME), "reference_manager": {"references": [
                {"ap_tracking_data": flow["ap_tracking"], "pc": 0, "value": f"[cast(ap + ({i}), felt{stars})]"}
                for i, stars in [(-1, "**"), (-1, "**"), (-2, "*"), (-3, "*"), (-4, "*"), (0, "*"), (0, "*"), (1, "*")]]}}}


def back(e):
    """A pair that points at the arguments and one cell behind them, for finish."""
    if e.c.old:
        return -3, 3                # all calls have two arguments
    return e.start, e.add(e.end, 1)


def both(c):
    """What the two kinds of class have in common."""
    def behind(e, what):
        """A cell that points behind the end of a segment."""
        if what == "args":
            return e.arguments()[1]
        if what == "program":
            return e.program()
        if what == "end":
            return -1
        start, end = e.arguments()
        return e.call(GAS, text("echo"), start, -4 if c.old else end)[1]

    e = c.entry("echo")
    e.finish(-3, 2) if c.old else e.finish(e.start, e.end)
    e = c.entry("fails")
    e.fail()
    e.finish()
    for what in ["args", "program", "end", "result"]:
        e = c.entry(f"{what}_end")
        e.store(behind(e, what), 0, e.number(7))
        e.finish()
        e = c.entry(f"{what}_gap")
        e.store(behind(e, what), 5, e.number(7))
        e.finish()
        e = c.entry(f"{what}_far")          # more than there is room for by default
        e.store(e.add(behind(e, what), 30000), 0, e.number(7))
        e.finish()
        e = c.entry(f"{what}_back")
        at = behind(e, what)
        e.store(at, 0, e.number(7))
        e.store(at, 1, e.number(8))
        e.same(e.load(at, 0), 7)
        e.same(e.load(at, 1), 8)
        e.finish()
        e = c.entry(f"{what}_peek")         # what the call before this one wrote
        e.load(behind(e, what), 0)
        e.finish()
        e = c.entry(f"{what}_twice")
        at = behind(e, what)
        e.store(at, 0, e.number(7))
        e.store(at, 0, e.number(7))
        e.store(at, 0, e.number(8))
        e.finish()
        e = c.entry(f"{what}_hole")         # reads a cell that it left out
        at = behind(e, what)
        e.store(at, 5, e.number(7))
        e.load(at, 3)
        e.finish()
        e = c.entry(f"{what}_fail")
        e.store(behind(e, what), 0, e.number(7))
        e.fail()
        e.finish()
        e = c.entry(f"{what}_pointer")
        at = behind(e, what)
        e.store(at, 0, at)
        e.finish()
        e = c.entry(f"{what}_call")         # what follows is as without the write
        at = behind(e, what)
        e.store(at, 0, e.number(7))
        start, end = e.arguments()
        e.call(HAND, text("echo"), start, -4 if c.old else end)
        e.finish()
        e = c.entry(f"{what}_call_fails")
        at = behind(e, what)
        e.store(at, 0, e.number(7))
        start, end = e.arguments()
        e.call(HAND, text("fails"), start, -4 if c.old else end)
        e.finish()
        e = c.entry(f"{what}_shape")        # returns a wrong pointer to the syscalls
        e.store(behind(e, what), 0, e.number(7))
        e.sent += 1
        e.finish()
    # A call with a list that has one cell more than was given.
    e = c.entry("args_send")
    start, end = e.arguments()
    e.store(end, 0, e.number(7))
    start, end = e.call(GAS, text("echo"), start, e.number(3) if c.old else e.add(end, 1))
    e.finish(start, 3) if c.old else e.finish(start, end)
    e = c.entry("args_return")
    e.store(e.arguments()[1], 0, e.number(7))
    e.finish(*back(e))
    # One that lies behind the program. In Cairo 0 also one that begins inside.
    for name, first, size in [("program_send", 0, 2), ("program_send_hole", 1, 2), ("program_send_over", -1, 2)]:
        e = c.entry(name)
        at = e.program()
        e.store(at, 0, e.number(7))
        if first < 1:
            e.store(at, 1, e.number(8))
        start = e.add(at, first)
        e.call(GAS, text("echo"), start, e.number(size) if c.old else e.add(start, size))
        e.finish()
    # Code behind the program: ret, and an instruction that is none.
    for name, code in [("program_run", RET), ("program_run_bad", 1 << 63)]:
        e = c.entry(name)
        at = e.program()
        e.store(at, 0, e.number(code))
        e.copy(at)
        e.op(0x1090, 0, 1, -1)              # call abs [ap-1]
        e.top += 2
        e.finish()
    e = c.entry("program_and_args")
    e.store(e.arguments()[1], 0, e.number(7))
    e.store(e.program(), 0, e.number(7))
    e.finish()
    # Others do it, in a call.
    for to, whose in [(GAS, "new"), (HAND, "old")]:
        for name in ["args_end", "program_end", "args_fail"]:
            e = c.entry(f"{whose}_{name}")
            start, end = e.arguments()
            e.call(to, text(name), start, -4 if c.old else end)
            e.finish()
    # The frame of whoever called is a number, not a segment.
    e = c.entry("frame")
    e.store(-2, 0, e.number(7))
    e.finish()
    # An instruction that no compiler writes: nothing but ap++.
    e = c.entry("odd_instruction")
    e.op(0x080B, -1, -1, -3)
    e.finish()
    # Not locked, for comparison: the stack, and what no array holds.
    e = c.entry("stack")
    e.op(0x4006, 9, -1, 1, 7)
    e.finish()


def cairo1(c):
    both(c)
    # A hint writes there. It cannot be done twice like an instruction.
    for what in ["args", "program", "result"]:
        e = c.entry(f"{what}_arcs")
        start, end = e.arguments()
        at = end if what == "args" else e.program() if what == "program" else e.call(GAS, text("echo"), start, end)[1]
        e.arcs(at)
        e.load(at, 3)
        e.finish()
    # The words of a failed call are not locked either.
    e = c.entry("failure_end")
    start, end = e.arguments()
    e.store(e.call(GAS, text("nothing"), start, end)[1], 2, e.number(7))
    e.finish()
    # These two are one segment here and others there, see docs/host.md.
    e = c.entry("info_end")
    info = e.info()
    e.store(info, 20, e.number(7))
    e.finish()
    e = c.entry("info_inside")
    e.store(e.load(e.info(), 0), 3, e.number(7))
    e.finish()
    e = c.entry("prices_end")
    e.store(e.load(e.program(-1), 0), 7, e.number(7))
    e.finish()
    for name, builtin in [("range", "range_check"), ("range96", "range_check96")]:
        for what in ["end", "gap", "unread"]:
            e = c.entry(f"{name}_{what}", [builtin])
            e.store(-7, 2 if what == "gap" else 0, e.number(7))
            e.finish(moved={"end": 1, "gap": 3, "unread": 0}[what])
        e = c.entry(f"{name}_program", [builtin])
        e.store(-7, 0, e.number(7))
        e.store(e.program(), 0, e.number(7))
        e.finish(moved=1)


def cairo0(c):
    both(c)
    e = c.entry("implicit")
    e.store(-5, 1, e.number(7))
    e.finish()
    e = c.entry("implicit_gap")
    e.store(-5, 4, e.number(7))
    e.finish()
    for what in ["args", "program"]:        # a hint writes there
        e = c.entry(f"{what}_split")
        at = e.arguments()[1] if what == "args" else e.program()
        e.split_int(at)
        e.same(e.load(at, 0), 2)
        e.finish()
    # Limits of three hints. The first hint writes to the syscalls.
    for name, hint, outputs in [("split_int", SPLIT_INT, 0), ("sqrt", SQRT, 1), ("split_250", SPLIT, 2)]:
        e = c.entry(f"{name}_limit")
        e.limit(hint, outputs)
        e.sent += not outputs
        e.finish()
    # Nothing is returned, and it is said to be where nothing is.
    e = c.entry("empty_result")
    e.finish(e.add(e.system, 1000))
    e = c.entry("syscall_unread")
    e.store(e.system, 0, e.number(7))
    e.finish()


def told(c):
    """Some code has an error message. Each fails next to it, or in a function that it calls."""
    for name, first, end in [("at", 0, 1), ("before", -2, 0), ("behind", 1, 2), ("around", -2, 2)]:
        e = c.entry(f"told_{name}")
        e.number(1)
        at = len(e.code)
        e.words.append((at+first, at+end))
        e.same(e.top-1, 2)
        e.finish()
    for name, first, end in [("call", 0, 1), ("before_call", -2, 0), ("behind_call", 2, 4)]:
        e = c.entry(f"told_{name}")
        e.number(1)
        at = len(e.code)
        e.words.append((at+first, at+end))
        e.code += [0x1104800180018000, 4, 0x10780017FFF7FFF, 7, word(0x4806, 0, -1, 1), 1, word(0x4007, 0, -1, 1), 2, RET]
        e.top += 2
        e.finish()


def named():
    """A class with a constructor of another name, which no compiler makes."""
    c = Contract(True)
    for name in ("other", "echo"):
        c.entry(name).finish()
    e = c.entry("fails")
    e.fail()
    e.finish()
    c.constructor = "other"
    return c.json()


def drawn(c, i, dice):
    """Some writes, reads and calls in any order."""
    e = c.entry(f"random{i}")
    places = [-1, e.arguments()[1], e.program()]
    if dice.random() < .8:
        places.pop()                        # few calls survive that one
    known = {}
    for _ in range(dice.randint(1, 7)):
        what = dice.randrange(12)
        at, off = dice.randrange(len(places)), dice.choice([0, 0, 1, 1, 2, 3, 9])
        if what < 6:
            n = known.setdefault((at, off), dice.randrange(5))
            e.store(places[at], off, e.number(n if dice.random() < .95 else 9))
        elif what < 9:
            if (at, off) in known or dice.random() < .1:
                e.load(places[at], off)
        elif what < 11:
            start, end = e.arguments()
            to, name = dice.choice([(GAS, "echo"), (STEPS, "echo"), (HAND, "echo"), (GAS, "args_gap"),
                                    (STEPS, "args_gap"), (HAND, "args_gap")] if dice.random() < .8 else
                                   [(GAS, "fails"), (HAND, "fails"), (STEPS, "program_end")])
            places.append(e.call(to, text(name), start, -4 if c.old else end)[1])
        elif dice.random() < .3:
            e.fail()
    e.finish()


def cases(count, seed):
    dice = Random(seed)
    new, old = Contract(False), Contract(True)
    cairo1(new)
    cairo0(old)
    told(old)
    fixed = [([GAS, STEPS], [e.name for e in new.entries]), ([HAND], [e.name for e in old.entries])]
    lines = []

    def case(name, contract, selector, args, steps=MANY):
        lines.append(" ".join(map(str, ["case", name, hex(contract), hex(selector), steps, len(args), *args])))

    for contracts, names in fixed:
        for contract in contracts:
            for name in names:
                case(name, contract, text(name), [5, 6])
            for what in ["args", "program", "end", "result"]:
                for steps in [6, 7, 8, 9, 10, 11, 12, 14, 16, 18, 20, 25, 30, 35, 40, 45]:
                    case(f"{what}_back", contract, text(f"{what}_back"), [5, 6], steps)
            case("args_end", contract, text("args_end"), [])
            case("args_gap", contract, text("args_gap"), [])
    fixture = json.loads((Path(__file__).parents[1]/"legacy/fixtures/security.json").read_text())
    names = {str(x["pc"]): name.split(".")[1] for name, x in fixture["program"]["identifiers"].items()
             if name.startswith("__wrappers__.") and x["type"] == "function"}
    arguments = {"test_out_of_bounds_write_to_calldata_segment": [2, 5, 6]}
    for e in fixture["entry_points_by_type"]["EXTERNAL"]:
        name = names[str(e["offset"])]
        if "write_to" not in name:
            continue
        for steps in [MANY, 4, 8, 12, 15, 20, 23, 25, 26, 40, 51, 52]:
            case(name, SECURITY, int(e["selector"], 16), arguments.get(name, []), steps)
    for value in (2**250-1, 2**250, 2**250+1):
        at = "equal" if value == 2**250 else "near"
        case(f"sqrt_{at}", HAND, text("sqrt_limit"), [value, isqrt(value), 0])
        case(f"split_250_{at}", HAND, text("split_250_limit"), [value, value >> 128, value % 2**128])
    for bound in (1, 2, 3):
        case(f"split_int_{'equal' if bound == 12 % 5 else 'near'}", HAND, text("split_int_limit"), [12, 5, bound])
    for c, contracts, add in [(new, [GAS, STEPS], add_new), (old, [HAND], add_old)]:
        calls = add(c, text)
        for contract in contracts:
            for name, args in calls:
                case(name, contract, text(name), args)
    for i in range(count):
        for c, contracts in [(new, [GAS, STEPS]), (old, [HAND])]:
            drawn(c, i, dice)
            for contract in contracts:
                case(f"random{i}", contract, text(f"random{i}"), [5, 6],
                     dice.randint(5, 90) if dice.random() < .3 else MANY)
    return new.json(), old.json(), lines


def main():
    where = Path(sys.argv[1])
    count, seed = map(int, sys.argv[2:] or [100, 1])
    new, old, lines = cases(count, seed)
    (where/"hand.casm.json").write_text(json.dumps(new))
    (where/"hand.json").write_text(json.dumps(old))
    (where/"named.json").write_text(json.dumps(named()))
    (where/"writes.cases").write_text("\n".join(lines)+"\n")


if __name__ == "__main__":
    main()
