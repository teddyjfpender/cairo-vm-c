"""Lower a Cairo 0 JSON class to the borrowed inputs of cvm_legacy_compile.

The Rust loader shares hints.json. The optional historical replay also
recognizes one signed division hint. No hint source is executed.
"""
import base64
import ctypes as C
import gzip
import json
from pathlib import Path
import re

HERE = Path(__file__).resolve().parent
PRIME = 2**251 + 17 * 2**192 + 1
HINTS = json.loads((HERE / "hints.json").read_text())
CONSTANTS = json.loads((HERE / "constants.json").read_text())
KINDS = """ALLOC SYSCALL NOT_ZERO NOT_EQUAL NN IS_NN IS_NN_OUT IS_250 IS_SMALL
SPLIT DIVREM SQRT ARCS ARC_FIRST ARC_SECOND ARC_LAST CARRY ECDSA ENTER EXIT
MEMCPY CONTINUE POINT
ASSERT_LE ASSERT_LE_08 ASSERT_LT IS_LE POSITIVE IS_ZERO SPLIT_INT SPLIT_64
SPLIT_128 SPLIT_FELT BITS GE_10 GE_2 PARITY POW_BIT
CARRY_LOW CARRY_128 SUB_256 SQRT_256 SQRT_256_FELT NN_256 NN_384
DIV_256 DIV_256_EXPANDED DIV_384 DIV_768
BLAKE_LE BLAKE_BE BLAKE_SMALL KECCAK_WRITE SHA_WORD KECCAK_WORD
KECCAK_PARTIAL KECCAK_BYTES KECCAK_OUTPUT KECCAK_INPUT_3 KECCAK_INPUT_6
KECCAK_INPUT_9 KECCAK_INPUT_12 KECCAK_INPUT_15 SIGNED_DIVREM""".split()

# The extended replay uses one more typed hint than the shared Rust catalogue.
# Match the complete program text without evaluating it.
SIGNED_DIVREM = r"""from starkware.cairo.common.math_utils import as_int, assert_integer

assert_integer(ids.div)
assert 0 < ids.div <= PRIME // range_check_builtin.bound, \
    f'div={hex(ids.div)} is out of the valid range.'

assert_integer(ids.bound)
assert ids.bound <= range_check_builtin.bound // 2, \
    f'bound={hex(ids.bound)} is out of the valid range.'

int_value = as_int(ids.value, PRIME)
q, ids.r = divmod(int_value, ids.div)

assert -ids.bound <= q < ids.bound, \
    f'{int_value} / {ids.div} = {q} is out of the range [{-ids.bound}, {ids.bound}).'

ids.biased_q = q + ids.bound"""
BUILTINS = dict(pedersen=5, range_check=2, ecdsa=10, bitwise=4, ec_op=7, poseidon=6)
ENTRIES = dict(EXTERNAL=1, CONSTRUCTOR=2, L1_HANDLER=3)
OFFSET = r"(?: \+ (\(-?\d+\)|-?\d+))?"
DIRECT = re.compile(r"(ap|fp)" + OFFSET)
DOUBLE = re.compile(r"\[(ap|fp)" + OFFSET + r"\]" + OFFSET)


def number(x):
    if isinstance(x, str) and re.fullmatch(r"0[xX][a-fA-F0-9]+|[0-9]+", x):
        return int(x, 16 if x.lower().startswith("0x") else 10)
    if type(x) is int and x >= 0:
        return x
    raise ValueError("expected a nonnegative integer")


def offset(x):
    return int(x.strip("()")) if x else 0


def reference(program, flow, name):
    ids = [i for k, i in flow["reference_ids"].items() if k.split(".")[-1] == name]
    if len(ids) != 1:
        raise ValueError(f"missing or ambiguous {name} reference")
    ref = program["reference_manager"]["references"][number(ids[0])]
    syntax = re.fullmatch(r"\[cast\(([^,]+), [\w.*]+\)\]", ref["value"])
    if not syntax:
        raise ValueError("expected cast in Cairo 0 reference")
    match = DIRECT.fullmatch(syntax[1]) or DOUBLE.fullmatch(syntax[1])
    if not match:
        raise ValueError(f"unsupported Cairo 0 reference {syntax[1]}")
    base = offset(match[2])
    if match[1] == "ap":
        origin, dest = ref["ap_tracking_data"], flow["ap_tracking"]
        if number(origin["group"]) != number(dest["group"]):
            raise ValueError("AP tracking group changed")
        base += number(origin["offset"]) - number(dest["offset"])
    extra = offset(match[3]) if match.re is DOUBLE else 0
    if not all(-32768 <= x < 32768 for x in [base, extra]):
        raise ValueError("reference too far from register")
    return (2 if match.re is DOUBLE else 1, int(match[1] == "fp"), base, extra)


def program_of(contract, *, object_pairs_hook=None):
    program = contract["program"]
    if isinstance(program, str):
        program = json.loads(gzip.decompress(base64.b64decode(program, validate=True)),
                             object_pairs_hook=object_pairs_hook)
    return program


def lower(contract):
    program = program_of(contract)
    if number(program["prime"]) != PRIME:
        raise ValueError("wrong prime")
    words = list(map(number, program["data"]))
    builtins = [BUILTINS[x] for x in program["builtins"]]
    entries = [(ENTRIES[k], number(e["offset"]), number(e["selector"]))
               for k, rows in contract["entry_points_by_type"].items() for e in rows]
    if len(builtins) > 6 or any(x >= PRIME for x in words) or any(
            pc >= len(words) or selector >= PRIME for _, pc, selector in entries):
        raise ValueError("invalid word, builtin count, or entry point")
    hints = []
    for key, group in sorted(program["hints"].items(), key=lambda item: number(item[0])):
        pc = number(key)
        if pc >= len(words):
            raise ValueError("hint outside program")
        for h in group:
            if h["code"] == SIGNED_DIVREM:
                kind, names = "SIGNED_DIVREM", ("value", "div", "bound", "r")
            elif h["code"] in HINTS:
                kind, *names = HINTS[h["code"]]
            else:
                raise ValueError(f"unknown Cairo 0 hint at pc {pc}")
            for ident, expected in CONSTANTS.get(kind, {}).items():
                if str(program["identifiers"][ident]["value"]) != expected:
                    raise ValueError(f"unexpected Cairo 0 constant {ident}")
            refs = [reference(program, h["flow_tracking_data"], n) for n in names]
            if kind == "SIGNED_DIVREM":
                # The VM writes r and biased_q into consecutive range-check cells.
                q = reference(program, h["flow_tracking_data"], "biased_q")
                mode, fp, base, offset = refs[3]
                if mode != 2 or q != (mode, fp, base, offset + 1):
                    raise ValueError("nonadjacent signed division outputs")
            hints.append((pc, kind, refs))
    return words, builtins, entries, hints


Word = C.c_uint64
Felt = Word * 4


class Ref(C.Structure):
    _fields_ = [("fp", C.c_int), ("offset", C.c_int)]


class Expr(C.Structure):
    _fields_ = [("kind", C.c_int), ("a", Ref), ("b", Ref), ("imm", Felt)]


class Hint(C.Structure):
    _fields_ = [("pc", Word), ("kind", C.c_int), ("refs", Expr * 4)]


class Entry(C.Structure):
    _fields_ = [("selector", Felt), ("kind", Word), ("pc", Word),
                ("count", Word), ("builtins", C.c_int * 12)]


class Message(C.Structure):
    _fields_ = [("start", C.c_size_t), ("end", C.c_size_t)]


class Wrong(C.Structure):
    _fields_ = [("what", C.c_char_p), ("index", Word), ("pc", Word),
                ("name", C.c_char_p), ("reason", C.c_char_p)]


def limbs(n):
    return [(n >> (64 * i)) % 2**64 for i in range(4)]


def message_ranges(attributes, size, major):
    if attributes is None:
        return []
    if not isinstance(attributes, list):
        raise ValueError("invalid Cairo 0 attributes")
    ranges = []
    for attr in attributes:
        if not isinstance(attr, dict) or not isinstance(attr.get("name"), str):
            raise ValueError("invalid Cairo 0 attribute")
        if attr["name"] != "error_message":
            continue
        if major != 3:
            raise ValueError("Cairo 0 error messages require VM ABI 3")
        start, end = attr.get("start_pc"), attr.get("end_pc")
        if type(start) is not int or type(end) is not int or not 0 <= start < end <= size:
            raise ValueError("invalid Cairo 0 error message range")
        ranges.append((start, end))
    return ranges


def compile_class(lib, engine, contract):
    """Return the owned class pointer. Destroy with cvm_class_destroy."""
    program = program_of(contract)
    words, builtins, entries, hints = lower(dict(contract, program=program))
    code = (Felt * len(words))(*(Felt(*limbs(x)) for x in words))
    table = (Entry * len(entries))()
    for row, (kind, pc, selector) in zip(table, entries):
        row.selector = Felt(*limbs(selector))
        row.kind, row.pc, row.count = kind, pc, len(builtins)
        row.builtins[:len(builtins)] = builtins
    ops = (Hint * len(hints))()
    for row, (pc, kind, refs) in zip(ops, hints):
        row.pc, row.kind = pc, KINDS.index(kind)
        for dst, (k, fp, base, extra) in zip(row.refs, refs):
            dst.kind, dst.a, dst.b = k, Ref(fp, base), Ref(0, extra)
    compile_fn = lib.cvm_legacy_compile
    lib.cvm_abi_version.restype = Word
    major = lib.cvm_abi_version() >> 16
    types = [C.c_void_p, C.POINTER(Felt), Word, C.POINTER(Hint), Word, C.POINTER(Entry), Word]
    extra = []
    ranges = message_ranges(program.get("attributes"), len(words), major)
    if major == 3:
        extra = [(Message * len(ranges))(*(Message(*r) for r in ranges)), len(ranges)]
        types += [C.POINTER(Message), C.c_size_t]
    elif major != 2:
        raise ValueError(f"unsupported cairo-vm-c ABI {major}")
    compile_fn.argtypes = types + [C.POINTER(C.c_void_p), C.POINTER(Wrong)]
    image, wrong = C.c_void_p(), Wrong()
    if compile_fn(engine, code, len(code), ops, len(ops), table, len(table), *extra,
                  C.byref(image), C.byref(wrong)):
        raise ValueError(f"Cairo 0 pc {wrong.pc}: {wrong.reason.decode()}")
    return image.value


def emit_felt(n):
    return "{{" + ",".join(f"0x{x:x}UL" for x in limbs(n)) + "}}"


def emit_fixture(path):
    contract = json.loads(path.read_text())
    name = path.stem
    words, builtins, entries, hints = lower(contract)
    names = {r["pc"]: k.split(".")[-1] for k, r in contract["program"]["identifiers"].items()
             if k.startswith("__wrappers__.") and r["type"] == "function"}
    print(f"static const Felt {name}_words[] = {{")
    for x in words:
        print("    " + emit_felt(x) + ",")
    print("};")
    print(f"static const CvmEntry {name}_entries[] = {{")
    bs = "{" + ",".join(str(i) for i in builtins) + "}"
    for i, (kind, pc, selector) in enumerate(entries):
        print(f"    {{{emit_felt(selector)},{kind},{pc},{len(builtins)},{bs}}},")
        if pc in names:
            print(f"#define {name}_{names[pc]} {name}_entries[{i}].selector")
    print("};")
    print(f"static const CvmLegacyHint {name}_hints[] = {{")
    for pc, kind, refs in hints:
        print(f"    {{{pc},CVM_LEGACY_{kind},{{")
        for op, fp, base, extra in refs or [(0, 0, 0, 0)]:
            print(f"        {{{op},{{{fp},{base}}},{{0,{extra}}},{{{{0,0,0,0}}}}}},")
        print("    }},")
    print("};")


def emit_divisions():
    """Check the native handlers against Python integer arithmetic."""
    from random import Random

    rng = Random(0x0130)
    base = 1 << 128

    def digits(x, count):
        # Uint256's high output is a felt. The wider types mask every limb.
        if count == 2:
            return [x % base, (x // base) % PRIME]
        return [x >> (128*i) & (base-1) for i in range(count)]

    def pack(xs):
        return sum(x << (128*i) for i, x in enumerate(xs))

    def row(xs):
        return "{" + ",".join(map(emit_felt, xs)) + "}"

    print("static const struct { CvmLegacyKind kind; int n; Felt in[9], out[9]; } divisions[] = {")
    for kind, n, m in [("DIV_256", 2, 2), ("DIV_256_EXPANDED", 2, 2),
                       ("DIV_384", 3, 3), ("DIV_768", 6, 3)]:
        pairs = [
            ([0]*n, [1]*m),
            ([base-1]*n, [0]*(m-1)+[1]),
            ([PRIME-1]*n, [1]+[0]*(m-1)),
            ([PRIME-1]*n, [PRIME-1]*m),
        ]
        for limit in [base, PRIME]:
            for _ in range(8):
                pairs.append(([rng.randrange(limit) for _ in range(n)],
                              [rng.randrange(limit) for _ in range(m)]))
        for a, b in pairs:
            q, r = divmod(pack(a), pack(b))
            want = digits(q, n) + digits(r, m)
            if kind == "DIV_256_EXPANDED":
                b = [13, b[0], 29, b[1]]
            print(f"    {{CVM_LEGACY_{kind}, {n}, {row(a+b)}, {row(want)}}},")
    print("};")


if __name__ == "__main__":
    emit_divisions()
    for fixture in sorted((HERE / "fixtures").glob("*.json")):
        emit_fixture(fixture)
