"""Packets of syscalls at the limits of each argument, for the classes of writes.py.

An entry point builds one packet out of its calldata and returns the gas that is left and
whether the syscall failed. The calls then give it values at each limit. Nothing here says
what is right: writes.txt has what Starknet answers."""
import re
from pathlib import Path

PRIME = 2**251 + 17 * 2**192 + 1
HEADER = Path(__file__).resolve().parents[2]/"examples/starknet_0_14_4.h"
PRICES = {name: int(base) for base, name in re.findall(r"\{(\d+), \d+\},?\s+/\* (\w+) \*/", HEADER.read_text())}
K1, R1 = 2**256 - 2**32 - 977, 2**256 - 2**224 + 2**192 + 2**96 - 1

# Values at the limits of an argument.
KEY = [0, 1, 2**251 - 257, 2**251 - 256, 2**251 - 1, 2**251, PRIME - 1]
DOMAIN = [0, 1, 2**64, 2**128, PRIME - 1]
NUMBER = [0, 1, 1223, 1224, 1225, 1234, 1235, 2**64 - 1, 2**64, PRIME - 1]
HALF = [2**128 - 1, 2**128, PRIME - 1]
FLAG = [0, 1, 2, 2**64, PRIME - 1]
TO = [0, 1, 2**160 - 1, 2**160, 2**251, PRIME - 1]
GAS_LEFT = [0, 1, 2**64, 2**128, PRIME - 1]      # never more than the call has: compiled code cannot do that


# What an item of a packet is: a felt of the calldata, or a pointer to it. "<3" points to
# the fourth felt, ">1" to one cell behind the last one, "g" is the gas that the call has.
def shape(name):
    """The items of a span in the calldata after the first n felts, right and wrong."""
    first = {"span": ("<", ">"), "over": ("<", ">1"), "back": (">", "<"), "half": ("<", "c"), "tail": ("c", ">")}
    return first[name]


def words(x):
    return [x % 2**128, x >> 128]


def packets():
    """Name of the syscall, items after the gas, felts of its answer, calldata of each call."""
    yield "StorageRead", "c c", 1, [[d, 5] for d in DOMAIN] + [[0, k] for k in KEY]
    yield "StorageRead", "< c", 1, [[0, 5]]
    yield "StorageRead", "c <", 1, [[0, 5]]
    yield "StorageWrite", "c c c", 0, [[d, 5, 6] for d in DOMAIN] + [[0, k, 6] for k in KEY] + [[0, 5, v] for v in (0, PRIME - 1)]
    yield "StorageWrite", "c c <", 0, [[0, 5]]
    yield "GetBlockHash", "c", 1, [[n] for n in NUMBER]
    yield "GetBlockHash", "<", 1, [[0]]
    yield "GetClassHashAt", "c", 1, [[k] for k in KEY + [0x100]]
    yield "GetClassHashAt", "<", 1, [[0]]
    yield "ReplaceClass", "c", 0, [[k] for k in (0, 0x100, 0x200, 0x300, 0x500, 2**251, PRIME - 1)]
    yield "ReplaceClass", "<", 0, [[0]]
    yield "SendMessageToL1", "c < >", 0, [[to] for to in TO] + [[1, 2, 3]]
    yield "SendMessageToL1", "c c c", 0, [[1, *ends] for ends in ((0, 0), (5, 5), (0, 1), (PRIME - 1, PRIME - 1))]
    for name in ("over", "back", "half", "tail"):
        yield "SendMessageToL1", f"c {' '.join(shape(name))}", 0, [[1, 2, 3]]
        yield "EmitEvent", f"<0 <0 {' '.join(shape(name))}", 0, [[2, 3]]
        yield "Keccak", " ".join(shape(name)), 2, [[2, 3]]
    for keys in (0, 1, 50, 51):
        yield "EmitEvent", f"<0 <{keys} <{keys} >", 0, [[1] * (keys + data) for data in (0, 1, 300, 301)]
    yield "EmitEvent", "c c c c", 0, [[0, 0, 0, 0], [1, 1, 2, 2], [0, 1, 0, 0], [0, 0, 1, 2]]
    yield "Keccak", "< >", 2, [[1] * n for n in (0, 1, 16, 17, 18, 34)] + [[1] * 16 + [x] for x in (2**64 - 1, 2**64, PRIME - 1)]
    yield "Keccak", "c c", 2, [[0, 0], [1, 1]]
    for name, bits in (("Sha256ProcessBlock", 32), ("Sha512ProcessBlock", 64)):
        ones = [1] * 24
        # Only words that compiled code can hand over: their type is checked before.
        yield name, "<0 <8", 1, [ones, *([*ones[:i], x, *ones[i + 1:]] for i in (0, 7, 8, 23) for x in (0, 2**bits - 1))]
        yield name, "c <", 1, [ones]
        yield name, "< c", 1, [ones]
    for name, prime in (("Secp256k1", K1), ("Secp256r1", R1)):
        yield f"{name}New", "c c c c", 2, [
            [0] * 4, *(words(x) + [1, 0] for x in (prime, prime + 1, 2**256 - 1)), *([1, 0] + words(y) for y in (prime - 1, prime, 2**256 - 1)),
            *([h if j == i else 1 for j in range(4)] for i in range(4) for h in HALF[1:])]
        yield f"{name}New", "c c c <", 2, [[0] * 3]
        yield f"{name}GetPointFromX", "c c c", 2, [
            *([5, 0, odd] for odd in FLAG), *(words(x) + [0] for x in (prime, prime + 1, 2**256 - 1)),
            *([h if j == i else 5 for j in range(2)] + [0] for i in range(2) for h in HALF[1:])]
    call = 0x6563686F                       # "echo"
    yield "CallContract", "c c < >", 2, [[to, call, 7] for to in (0x100, 0x300, 0x500, *KEY)] + [[0x100, what] for what in (0, 1, 2**251)]
    yield "LibraryCall", "c c < >", 2, [[to, call, 7] for to in (0x100, 0x300, 0x500, *KEY)] + [[0x100, what] for what in (0, 1, 2**251)]
    yield "MetaTxV0", "c c <0 <0 <0 <0", 2, [[to, call] for to in KEY]
    for name in ("over", "back", "half", "tail"):
        yield "CallContract", f"c c {' '.join(shape(name))}", 2, [[0x100, call, 2, 3]]
    # The class has no constructor, so any calldata is one too many.
    yield "Deploy", "c c c c c", 3, [[c, 1, 0, 0, z] for c in (0, 0x100, 0x500) for z in FLAG] + [[0x100, s, 0, 0, 0] for s in KEY[-3:]]
    yield "Deploy", "c c <0 <1 c", 3, [[0x100, 1, 0]]
    # The gas in the packet, around what the syscall costs beyond what is paid before.
    for name, items, answers, data in (("StorageRead", "c c", 1, [0, 5]), ("GetBlockHash", "c", 1, [5]), ("StorageWrite", "c c c", 0, [0, 5, 6]),
                                       ("EmitEvent", "c c c c", 0, [0] * 4), ("SendMessageToL1", "c < >", 0, [1, 2, 3]), ("Keccak", "< >", 2, [1] * 17),
                                       ("Sha256ProcessBlock", "<0 <8", 1, [1] * 24), ("GetExecutionInfo", "", 1, []), ("Secp256k1New", "c c c c", 2, [0] * 4)):
        price = PRICES[name] - 10000
        near = {price + d for d in (-1, 0, 1)}
        near |= {price + 600 * 2 + d for d in (-1, 0)} if name == "SendMessageToL1" else set()
        near |= {price + 165137 + d for d in (-1, 0)} if name == "Keccak" else set()
        # The entry takes the gas from behind the other felts.
        yield name, f"{items} g{len(data)}".strip(), answers, [data + [g] for g in sorted({x for x in near if x >= 0} | set(GAS_LEFT))]
    yield "StorageRead", "c c g<", 1, [[0, 5]]


RET, JNZ = 0x208B7FFF7FFF7FFE, 0x020680017FFF7FFF
DEPTHS, EVENTS = [0, 1, 49, 50, 51], [1, 2999, 3000, 3001]


def word(flags, dst, op0, op1):
    return flags << 48 | op1 + 0x8000 << 32 | op0 + 0x8000 << 16 | dst + 0x8000


def add_deep(contract, text):
    """Calls the first contract of its arguments, with the others."""
    e = contract.entry("deep")
    e.copy(-4) if contract.old else e.op(0x4829, e.end, 0, e.start)     # how many are left
    e.code += [JNZ, 0]
    jump, top = len(e.code), e.top
    e.finish()
    e.code[jump-1], e.top = len(e.code)-jump+2, top
    first, more = (-3, e.add(-4, -1)) if contract.old else (e.start, e.end)
    cells = [e.number(text("CallContract")), *([] if contract.old else [e.gas()]), e.load(first, 0), e.number(text("deep"))]
    cells += [more, e.add(first, 1)] if contract.old else [e.add(first, 1), more]
    for k, cell in enumerate(cells):
        e.store(e.system, k, cell)
    e.syscall("call_contract")
    e.hints = {pc: name if contract.old else "" for pc, name in e.hints.items()}
    e.sent += 7 if contract.old else 10
    e.left = None if contract.old else 6
    e.finish()


def add_many(contract, text):
    """As many empty events as its argument says. The loop names its cells from ap."""
    e, old = contract.entry("many"), contract.old
    if not old:
        e.copy(-6)
    e.copy(e.system)
    e.load(-3 if old else e.start, 0)
    start = len(e.code)
    ap = lambda at, off: [word(0x4824, 0, at, 1), off % PRIME]
    e.code += [word(0x4806, 0, -1, 1), text("EmitEvent"), word(0x4806, 0, -1, 1), 0, word(0x4000, -2, -4, 0)]
    if old:
        e.code += [word(0x4000, -1, -4, 1), word(0x4001, -3, -4, 2), word(0x4000, -1, -4, 3), word(0x4001, -3, -4, 4)]
    else:
        e.code += [word(0x4000, -5, -4, 1)] + [word(0x4000, -1, -4, k) for k in range(2, 6)]
    e.code.append(word(0x4812, 0, -1, -4))
    e.hints[len(e.code)] = "emit_event" if old else ""
    e.code += ap(-5, 5) + ap(-5, -1) if old else [word(0x4800, 0, -5, 6), *ap(-6, 8), *ap(-6, -1)]
    e.code += [JNZ, start-len(e.code)]
    e.code[-1] %= PRIME
    e.code += [word(0x4812, 0, -1, -2)] if old else [word(0x4812, 0, -1, -3)] * 2
    e.number(0)
    e.copy(-3 if old else e.start)
    if not old:
        e.copy(e.start)
    e.code.append(RET)


def add_limits(contract, text):
    """The limits of a transaction: calls inside calls, and events."""
    add_deep(contract, text)
    add_many(contract, text)
    return [("deep", [to] * n) for to in (0x100, 0x200, 0x300) for n in DEPTHS] + [
        ("deep", [0x100] * (n-1) + [0x999]) for n in DEPTHS if n] + [("many", [n]) for n in EVENTS]


def add_new(contract, text):
    """One entry point for each kind of packet, and the arguments of its calls."""
    calls = add_limits(contract, text)
    for i, (syscall, items, answers, data) in enumerate(packets()):
        name = f"{syscall}_{i}"
        e = contract.entry(name)
        packet, at = [e.number(text(syscall)), -6], 0
        for item in items.split():
            if item == "c":
                packet.append(e.load(e.start, at))
                at += 1
            elif item[0] == "g":
                packet[1] = e.start if item == "g<" else e.load(e.start, int(item[1:]))
            elif item[0] == "<":
                packet.append(e.add(e.start, int(item[1:]) if item[1:] else at))
            else:
                # The gas is no part of the span.
                packet.append(e.add(e.end, int(item[1:] or 0) - (" g" in items)))
        for k, cell in enumerate(packet):
            e.store(e.system, k, cell)
        e.syscall("")
        size = len(packet)
        left, failed = e.load(e.system, size), e.load(e.system, size + 1)
        # A failure has two cells more, a success as many as it answers.
        more = e.op(0x4846, 0, failed, 1, (2 - answers) % PRIME)
        last = e.op(0x482A, 0, e.add(e.system, size + 2 + answers), more)
        zero, start = e.number(0), e.add(e.system, size)
        end = e.add(start, 2)
        for cell in (left, last, zero, start, end):
            e.copy(cell)
        e.code.append(RET)
        calls += [(name, x) for x in data]
    return calls


OLD = {
    "storage_read": ("StorageRead", "c", 1, [[k] for k in KEY]),
    "storage_write": ("StorageWrite", "c c", 0, [[k, 6] for k in KEY]),
    "replace_class": ("ReplaceClass", "c", 0, [[k] for k in (0, 0x300, 0x900, PRIME - 1)]),
    "send_message_to_l1": ("SendMessageToL1", "c c c", 0, [[to, 0, 0] for to in TO] + [[1, n, 0] for n in (1, 2**64, PRIME - 1)]),
    "deploy": ("Deploy", "c c c c c", 3, [[0x300, 1, 0, 0, z] for z in FLAG] + [[0x500, 1, 0, 0, 0]]),
    "library_call": ("LibraryCall", "c c c c", 2, [[to, 0x6563686F, 0, 0] for to in (0x300, 0, *KEY[-2:])]),
    "call_contract": ("CallContract", "c c c c", 2, [[to, 0x6563686F, 0, 0] for to in (0x300, 0x100, *KEY)] + [[0x100, 0x6563686F, 1, 0]]),
}
# The whole text of the revert is compared, not only its last line.
TOLD = {
    "call_contract": ("CallContract", "c c c c", 2, [[0x500, 0x6563686F, 0, 0], [0x500, 0x6661696C73, 0, 0]]),
    "delegate_call": ("DelegateCall", "c c c c", 2, [[0x500, 0x6563686F, 0, 0], [0x500, 0x6661696C73, 0, 0]]),
    "library_call": ("LibraryCall", "c c c c", 2, [[0x500, 0x6563686F, 0, 0], [0x500, 0x6661696C73, 0, 0]]),
}
SPANS = {   # the length and a pointer to the calldata
    "send_message_to_l1": ("SendMessageToL1", "c c <", 0, [[1, n, 7] for n in (0, 1, 2, 2**64 - 1, 2**64, PRIME - 1)]),
    "emit_event": ("EmitEvent", "c <2 c <2", 0, [[keys, n] + [1] * 301 for keys in (0, 1, 50, 51) for n in (0, 1, 300, 301)] + [[1, 2, 1], [2, 1, 1]]),
}


def add_old(contract, text):
    calls = add_limits(contract, text)
    for i, (syscall, (selector, items, answers, data)) in enumerate([*OLD.items(), *SPANS.items(), *TOLD.items()]):
        name = f"{'told_' * (i >= len(OLD) + len(SPANS))}{syscall}_{i}"
        e = contract.entry(name)
        packet, at = [e.number(text(selector))], 0
        for item in items.split():
            if item == "c":
                packet.append(e.load(-3, at))
                at += 1
            else:
                packet.append(e.add(-3, int(item[1:] or at)))
        for k, cell in enumerate(packet):
            e.store(e.system, k, cell)
        e.syscall(syscall)
        e.sent += len(packet) + answers
        e.finish()
        calls += [(name, x) for x in data]
    return calls
