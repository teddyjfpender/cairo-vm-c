"""Load compiled classes (CASM JSON) through the public interface of cairo-vm-c.

    casm.py FILE.casm.json[.gz]     write the class as numbers for read_class.c

The library itself says which hints it knows and what their arguments are."""
import ctypes as c
import gzip
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

LIBRARY = Path(__file__).resolve().parent / "build/libblockifier.so"
PRIME = 2**251 + 17 * 2**192 + 1
KINDS = {"EXTERNAL": 1, "CONSTRUCTOR": 2, "L1_HANDLER": 3}
PORTS = dict(range_check=2, range_check96=3, bitwise=4, pedersen=5, poseidon=6,
             ec_op=7, keccak=8, segment_arena=9, add_mod=11, mul_mod=12)
Word, Ptr = c.c_ulong, c.c_void_p


class Felt(c.Structure):
    _fields_ = [("limb", Word * 4)]


class Ref(c.Structure):
    _fields_ = [("fp", c.c_int), ("offset", c.c_int)]


class Expr(c.Structure):
    _fields_ = [("kind", c.c_int), ("a", Ref), ("b", Ref), ("imm", Felt)]


class Hint(c.Structure):
    _fields_ = [("pc", Word), ("kind", c.c_int), ("args", Expr * 6), ("out", Ref * 6)]


class Info(c.Structure):
    _fields_ = [("name", c.c_char_p), ("inputs", c.c_char_p), ("outputs", c.c_char_p),
                ("kind", c.c_int), ("refused", c.c_char_p)]


class Entry(c.Structure):
    _fields_ = [("selector", Felt), ("kind", Word), ("pc", Word), ("count", Word),
                ("builtins", c.c_int * 12)]


class Wrong(c.Structure):
    _fields_ = [("what", c.c_char_p), ("index", Word), ("pc", Word), ("name", c.c_char_p),
                ("reason", c.c_char_p)]


def felt(n):
    if not 0 <= n < PRIME:
        raise ValueError(f"{n:#x} is no field element")
    return Felt((Word * 4)(*(n >> 64*i & 2**64 - 1 for i in range(4))))


def integer(x):
    return sum(limb << 64*i for i, limb in enumerate(x.limb))


def words(numbers):
    return (Felt * len(numbers))(*map(felt, numbers))


def ref(r):
    return Ref({"AP": 0, "FP": 1}[r["register"]], r["offset"])


def immediate(x):
    if not re.fullmatch("-?0x[0-9a-fA-F]+", x):
        raise ValueError(f"invalid immediate {x}")
    return felt(int(x, 16) % PRIME)


def expression(e):
    (kind, x), = e.items()
    if kind == "Immediate":
        return Expr(0, imm=immediate(x))
    if kind == "Deref":
        return Expr(1, ref(x))
    if kind == "DoubleDeref":
        return Expr(2, ref(x[0]), Ref(0, x[1]))
    (operand, b), = x["b"].items()
    tag = {"BinOp": {"Add": 3, "Mul": 4}}[kind][x["op"]]
    if operand == "Immediate":
        return Expr(tag, ref(x["a"]), imm=immediate(b))
    return Expr(tag + 2, ref(x["a"]), {"Deref": ref}[operand](b))


class Library:
    """One shared object with cairo-vm-c in it, and an engine of it."""

    def __init__(self, path=LIBRARY):
        self.lib = lib = c.CDLL(str(path))
        lib.cvm_abi_version.argtypes = []
        lib.cvm_abi_version.restype = Word
        self.abi = lib.cvm_abi_version()
        if self.abi >> 16 != 3:
            raise RuntimeError(f"unsupported cairo-vm-c interface {self.abi:#x}")
        lib.cvm_hint_info.restype = c.POINTER(Info)
        lib.cvm_hint_info.argtypes = [Word]
        lib.cvm_hint_refused.restype = c.c_char_p
        lib.cvm_hint_refused.argtypes = [c.POINTER(Hint)]
        lib.cvm_engine_create.argtypes = [Word, Word, c.POINTER(Ptr)]
        lib.cvm_engine_destroy.argtypes = [Ptr]
        lib.cvm_class_compile.argtypes = [Ptr, c.POINTER(Felt), Word, c.POINTER(Hint), Word,
                                          c.POINTER(Entry), Word, c.POINTER(Ptr), c.POINTER(Wrong)]
        lib.cvm_class_destroy.argtypes = [Ptr]
        self.rows, i = [], 0
        while row := lib.cvm_hint_info(i):
            self.rows.append(row.contents)
            i += 1
        self.engine, self.classes = Ptr(), []

    def __enter__(self):
        error = self.lib.cvm_engine_create(self.abi, 1, self.engine)
        if error:
            raise RuntimeError(f"cvm_engine_create failed (interface {self.abi:#x}, error {error})")
        return self

    def __exit__(self, *_):
        for image in self.classes:
            self.lib.cvm_class_destroy(image)
        self.lib.cvm_engine_destroy(self.engine)

    def hint(self, pc, item):
        name, args = (item, {}) if isinstance(item, str) else next(iter(item.items()))
        for row in self.rows:
            if row.name.decode() != name:
                continue
            inputs, outputs = row.inputs.decode().split(), row.outputs.decode().split()
            if row.refused or set(args) == set(inputs + outputs):
                break
        else:
            raise ValueError(f"hint {name} at {pc}: not in the table of the library")
        out = Hint(pc, row.kind)
        if not row.refused:
            for i, key in enumerate(inputs):
                out.args[i] = expression(args[key])
            for i, key in enumerate(outputs):
                out.out[i] = ref(args[key])
        if why := self.lib.cvm_hint_refused(out):
            raise ValueError(f"hint {name} at {pc}: {why.decode()}")
        return out

    def parts(self, raw):
        """Code, hints and entry points of a CASM file."""
        hints = [self.hint(pc, item) for pc, group in raw["hints"] for item in group]
        entries = []
        for kind, rows in raw["entry_points_by_type"].items():
            for row in rows:
                ports = [PORTS[b] for b in row["builtins"]]
                entries.append(Entry(felt(int(row["selector"], 0)), KINDS[kind], row["offset"],
                                     len(ports), (c.c_int * 12)(*ports)))
        code = words([int(x, 0) for x in raw["bytecode"]])
        return code, (Hint * len(hints))(*hints), (Entry * len(entries))(*entries)

    def image(self, raw):
        code, hints, entries = self.parts(raw)
        image, wrong = Ptr(), Wrong()
        if self.lib.cvm_class_compile(self.engine, code, len(code), hints, len(hints), entries,
                                      len(entries), image, wrong):
            raise ValueError(f"the class does not load: {wrong.reason} at {wrong.pc}")
        self.classes.append(image)
        return image


def crypto(option):
    """The flags for OpenSSL: --cflags or --libs. The Makefile hands on its own."""
    given = os.environ.get({"--cflags": "CRYPTO_CFLAGS", "--libs": "CRYPTO_LIBS"}[option])
    return shlex.split(given or subprocess.check_output(["pkg-config", option, "libcrypto"], text=True))


def read(path):
    data = Path(path).read_bytes()
    return json.loads(gzip.decompress(data) if str(path).endswith(".gz") else data)


def text(code, hints, entries):
    """What read_class.c reads."""
    def operand(x):
        return f"{x.kind} {x.a.fp} {x.a.offset} {x.b.fp} {x.b.offset} {integer(x.imm):#x}"

    yield f"code {len(code)}"
    yield from (hex(integer(x)) for x in code)
    yield f"hints {len(hints)}"
    for h in hints:
        yield " ".join([str(h.pc), str(h.kind), *map(operand, h.args),
                        *(f"{x.fp} {x.offset}" for x in h.out)])
    yield f"entries {len(entries)}"
    for e in entries:
        yield " ".join(map(str, [e.kind, hex(integer(e.selector)), e.pc, e.count,
                                 *e.builtins[:e.count]]))


if __name__ == "__main__":
    print("\n".join(text(*Library().parts(read(sys.argv[1])))))
