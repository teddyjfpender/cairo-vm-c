"""Lower CASM JSON to Blood input words. No host execution or receipts."""
import re
import sys
from pathlib import Path

SIGNED = Path(__file__).resolve().parents[2] / "blockifier" / "signed"

PRIME = (1 << 251) + (17 << 192) + 1
HINTS = {
    "AllocSegment": ["dst"],
    "TestLessThan": ["lhs", "rhs", "dst"],
    "TestLessThanOrEqual": ["lhs", "rhs", "dst"],
    "LinearSplit": ["value", "scalar", "max_x", "x", "y"],
    "DivMod": ["lhs", "rhs", "quotient", "remainder"],
    "SystemCall": ["system"],
    "RandomEcPoint": ["x", "y"],
    "FieldSqrt": ["val", "sqrt"],
    "AllocConstantSize": ["size", "dst"],
    "WideMul128": ["lhs", "rhs", "low", "high"],
    "Uint256DivMod": ["dividend0", "dividend1", "divisor0", "divisor1",
                      "quotient0", "quotient1", "remainder0", "remainder1"],
}
# Segment kind 5 is reserved for read-only arrays.
BUILTINS = {"range_check": 1, "pedersen": 2, "poseidon": 3, "ec_op": 4, "bitwise": 6}


def ref(obj):
    if not -32768 <= obj["offset"] < 32768:
        raise ValueError(obj)
    return ["AP", "FP"].index(obj["register"]) * 65536 + 32768 + obj["offset"]


def immediate(x):
    if not re.fullmatch("-?0x[0-9a-fA-F]+", x):
        raise ValueError(f"invalid immediate {x}")
    return int(x, 16) % PRIME


def operand(obj):
    if "register" in obj:
        return ref(obj), 0
    if "Immediate" in obj:
        return 2 << 16, immediate(obj["Immediate"])
    if "Deref" in obj:
        return (4 << 16) | ref(obj["Deref"]), 0
    op = obj["BinOp"]
    if op["op"] != "Add":
        raise ValueError(obj)
    if "Deref" in op["b"]:
        return (8 << 16) | ref(op["a"]), ref(op["b"]["Deref"])
    return (6 << 16) | ref(op["a"]), immediate(op["b"]["Immediate"])


def image(name):
    if str(SIGNED) not in sys.path:
        sys.path.insert(0, str(SIGNED))
    from run import fixture
    yield from class_words(fixture(name))  # verifies SHA-256 before decoding


def class_words(cls):
    """Yield one modern contract image accepted by Blood's load_contract."""

    yield len(cls["bytecode"])
    yield from (int(x, 0) for x in cls["bytecode"])
    yield sum(len(h) for _, h in cls["hints"])
    for pc, hints in cls["hints"]:
        for hint in hints:
            (kind, args), = hint.items()
            if set(args) != set(HINTS[kind]):
                raise ValueError(hint)
            yield pc
            yield list(HINTS).index(kind)
            for key in HINTS[kind]:
                yield from operand(args[key])
    entries = cls["entry_points_by_type"]
    yield sum(map(len, entries.values()))
    for category, group in entries.items():
        for item in group:
            yield ["CONSTRUCTOR", "EXTERNAL", "L1_HANDLER"].index(category)
            yield int(item["selector"], 0)
            yield item["offset"]
            yield len(item["builtins"])
            yield from (BUILTINS[b] for b in item["builtins"])


def words():
    yield from image("account")
    yield from image("token")
    data = dict(re.findall(r'#define (\w+) "(0x[\da-f]+)"', (SIGNED / "vectors.h").read_text()))
    for key in ("ACCOUNT_HASH", "TOKEN_HASH", "PUBLIC_KEY", "SENDER", "CHAIN",
                "DEPLOY_R", "DEPLOY_S", "PAY_R", "PAY_S", "REVERT_R", "REVERT_S"):
        yield int(data[key], 0)


if __name__ == "__main__":
    Path(sys.argv[1]).write_text("".join(f"{word:#x}\n" for word in words()))
