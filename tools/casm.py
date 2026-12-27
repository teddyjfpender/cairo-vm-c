"""Decode CASM JSON into typed C operands once. No execution of source text."""
import ctypes as c
import re
from typing import NamedTuple

from vm import MAX_WORD, Addr, Felt, P, Ptr, Regs, Word, bind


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
hint_name = bind('hint_name', c.c_char_p, c.c_int)
rows_refused = bind('hints_refused', c.c_char_p, c.POINTER(Hint), Word, Word, c.POINTER(Word))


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
    # int() alone would take more than a compiler writes, such as '+0x_1'.
    if not re.fullmatch('-?0x[0-9a-fA-F]+', x):
        raise ValueError('invalid immediate')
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
    name, args = '(none)', None
    if isinstance(item, str):
        name, args = item, {}
    elif isinstance(item, dict) and len(item) == 1:
        (name, args), = item.items()
    if not isinstance(args, dict):
        raise HintError(name, pc, 'neither a name nor a name with arguments')
    if name not in HINTS:
        raise HintError(name, pc, UNKNOWN)
    for row in HINTS[name]:
        if row.refused:
            raise HintError(name, pc, row.refused)
        names = row.inputs + row.outputs
        if set(args) == set(names):
            break
    else:
        raise HintError(name, pc, f'its arguments must be {", ".join(names)}' if names
                        else 'it has no arguments')
    out = Hint(pc, row.kind)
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


def read_hints(table):
    """The field `hints` of a CASM file: a list of [pc, [hint, ...]]."""
    rows, several = [], (list, tuple)
    for row in table if isinstance(table, several) else [None]:
        pc = row[0] if isinstance(row, several) and row else None
        known = type(pc) is int and 0 <= pc <= MAX_WORD
        if not known or len(row) != 2 or not isinstance(row[1], several):
            raise HintError('(none)', pc if known else 0,
                            'the table of hints is no list of [pc, [hint, ...]]')
        rows += [translate(pc, item) for item in row[1]]
    return rows


def compile_hints(program, table):
    rows = read_hints(table)
    rows = (Hint * len(rows))(*rows)
    result = hints(program, rows, len(rows))
    if not result:
        if not rows:
            raise MemoryError('there is no memory for the hints')
        # If they are in order, the last one is what lies outside the program.
        i = Word()
        why = rows_refused(rows, len(rows), MAX_WORD, i) or b'it lies outside the code'
        raise HintError(hint_name(rows[i.value].kind).decode(), rows[i.value].pc, why.decode())
    return result
