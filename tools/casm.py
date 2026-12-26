"""Decode CASM JSON into typed C operands once. No execution of source text."""
import ctypes as c
from typing import NamedTuple

from vm import Addr, Felt, P, Ptr, Regs, Word, bind, natural


class Ref(c.Structure):
    _fields_ = [('fp', c.c_int), ('offset', c.c_int)]


class Expr(c.Structure):
    _fields_ = [('kind', c.c_int), ('a', Ref), ('b', Ref), ('imm', Felt)]


class Hint(c.Structure):
    _fields_ = [('pc', Word), ('kind', c.c_int), ('args', Expr * 6), ('out', Ref * 6)]


class Info(c.Structure):
    _fields_ = [('name', c.c_char_p), ('inputs', c.c_char_p), ('outputs', c.c_char_p),
                ('kind', c.c_int), ('refused', c.c_char_p)]


class Host(c.Structure):
    _fields_ = [('next_segment', Word), ('syscall', Ptr), ('context', Ptr)]


hints = bind('hints', Ptr, Ptr, c.POINTER(Hint), Word)
release = bind('hints_free', None, Ptr)
hint = bind('hint', c.c_int, Ptr, c.POINTER(Hint), c.POINTER(Host))
dict_reserve = bind('dict_reserve', c.c_int, Ptr, Word, Word)
circuit_reserve = bind('circuit_reserve', c.c_int, Ptr, Word)
points = bind('hint_points', c.c_int, Ptr, c.POINTER(Felt), Word)
run = bind('run_hinted', c.c_int, Ptr, Ptr, c.POINTER(Host), Word, c.POINTER(Addr),
           c.POINTER(Regs), c.POINTER(Word), c.c_int)

info = bind('hint_info', c.POINTER(Info), Word)
refused = bind('hint_refused', c.c_char_p, c.POINTER(Hint))


class Row(NamedTuple):
    """One row of include/hint.def, as the library has it."""
    kind: int
    inputs: list
    outputs: list
    refused: str


def read_table():
    table = {}
    i = 0
    while row := info(i):
        row = row.contents
        table.setdefault(row.name.decode(), []).append(Row(
            row.kind, row.inputs.decode().split(), row.outputs.decode().split(),
            row.refused.decode() if row.refused else ''))
        i += 1
    return table


HINTS = read_table()
UNKNOWN = refused(Hint(kind=9)).decode()        # CVM_NO_HINT


def offset(n):
    if type(n) is not int or not -32768 <= n <= 32767:
        raise ValueError('invalid signed offset')
    return n


def ref(r):
    if set(r) != {'register', 'offset'}:
        raise ValueError('invalid reference')
    return Ref({'AP': 0, 'FP': 1}[r['register']], offset(r['offset']))


def imm(x):
    return Felt.parse(str(int(x, 16) % P))      # of any size and sign


def expression(expr):
    (kind, obj), = expr.items()
    if kind == 'Immediate':
        return Expr(0, imm=imm(obj))
    if kind == 'Deref':
        return Expr(1, ref(obj))
    if kind == 'DoubleDeref':
        a, off = obj
        return Expr(2, ref(a), Ref(0, offset(off)))
    if kind == 'BinOp' and set(obj) == {'a', 'b', 'op'}:
        tag = {'Add': 3, 'Mul': 4}[obj['op']]
        (operand, b), = obj['b'].items()
        if operand == 'Immediate':
            return Expr(tag, ref(obj['a']), imm=imm(b))
        if operand == 'Deref':
            return Expr(tag + 2, ref(obj['a']), ref(b))
    raise ValueError('unknown expression')


class HintError(ValueError):
    """A hint that no class can have. The text names it, its place and why."""

    def __init__(self, name, pc, why):
        super().__init__(f'hint {name} at {pc}: {why}')


def translate(pc, item):
    """One hint of a CASM file. One without arguments is a plain string."""
    if isinstance(item, str):
        item = {item: {}}
    if not isinstance(item, dict) or len(item) != 1:
        raise ValueError(f'hint at {pc}: neither a name nor a name with arguments')
    (name, args), = item.items()
    if name not in HINTS:
        raise HintError(name, pc, UNKNOWN)
    for row in HINTS[name]:
        if row.refused:
            raise HintError(name, pc, row.refused)
        if isinstance(args, dict) and set(args) == set(row.inputs + row.outputs):
            break
    else:
        raise HintError(name, pc, 'its arguments are not ' +
                        (' '.join(row.inputs + row.outputs) or 'empty'))
    out = Hint(natural(pc), row.kind)
    try:
        for i, key in enumerate(row.inputs):
            out.args[i] = expression(args[key])
        for i, key in enumerate(row.outputs):
            out.out[i] = ref(args[key])
    except (AttributeError, KeyError, TypeError, ValueError) as error:
        raise HintError(name, pc, f'argument {key} is malformed') from error
    if why := refused(out):
        raise HintError(name, pc, why.decode())
    return out


def compile_hints(program, table):
    rows = [translate(pc, item) for pc, items in table for item in items]
    result = hints(program, (Hint * len(rows))(*rows), len(rows))
    if not result:
        raise ValueError('a hint lies outside the program, or they are not in order of pc')
    return result
