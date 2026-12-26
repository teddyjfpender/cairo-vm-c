"""Decode CASM JSON into typed C operands once. No execution of source text."""
import ctypes as c

from vm import Addr, Felt, P, Ptr, Regs, Word, bind, natural


class Ref(c.Structure):
    _fields_ = [('fp', c.c_int), ('offset', c.c_int)]


class Expr(c.Structure):
    _fields_ = [('kind', c.c_int), ('a', Ref), ('b', Ref), ('imm', Felt)]


class Hint(c.Structure):
    _fields_ = [('pc', Word), ('kind', c.c_int), ('args', Expr * 6), ('out', Ref * 6)]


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

KINDS = {
    'AllocSegment': (0, '', 'dst'),
    'TestLessThan': (1, 'lhs rhs', 'dst'),
    'TestLessThanOrEqual': (2, 'lhs rhs', 'dst'),
    'LinearSplit': (3, 'value scalar max_x', 'x y'),
    'DivMod': (4, 'lhs rhs', 'quotient remainder'),
    'WideMul128': (5, 'lhs rhs', 'low high'),
    'Uint256DivMod': (6, 'dividend0 dividend1 divisor0 divisor1',
                      'quotient0 quotient1 remainder0 remainder1'),
    'Uint512DivModByUint256': (7, 'dividend0 dividend1 dividend2 dividend3 divisor0 divisor1',
                              'quotient0 quotient1 quotient2 quotient3 remainder0 remainder1'),
    'SystemCall': (8, 'system', ''),
    # Tag 9 marks a deferred unknown hint.
    'SquareRoot': (10, 'value', 'dst'),
    'Uint256SquareRoot': (11, 'value_low value_high',
                          'sqrt0 sqrt1 remainder_low remainder_high sqrt_mul_2_minus_remainder_ge_u128'),
    'TestLessThanOrEqualAddress': (12, 'lhs rhs', 'dst'),
    'FieldSqrt': (13, 'val', 'sqrt'),
    'AssertLeFindSmallArcs': (14, 'range_check_ptr a b', ''),
    'AssertLeIsFirstArcExcluded': (15, '', 'skip_exclude_a_flag'),
    'AssertLeIsSecondArcExcluded': (16, '', 'skip_exclude_b_minus_a'),
    'AllocConstantSize': (17, 'size', 'dst'),
    'AllocFelt252Dict': (18, 'segment_arena_ptr', ''),
    'Felt252DictEntryInit': (19, 'dict_ptr key', ''),
    'Felt252DictEntryUpdate': (20, 'dict_ptr value', ''),
    'GetSegmentArenaIndex': (21, 'dict_end_ptr', 'dict_index'),
    'InitSquashData': (22, 'dict_accesses ptr_diff n_accesses', 'big_keys first_key'),
    'GetCurrentAccessIndex': (23, 'range_check_ptr', ''),
    'ShouldSkipSquashLoop': (24, '', 'should_skip_loop'),
    'GetCurrentAccessDelta': (25, '', 'index_delta_minus1'),
    'ShouldContinueSquashLoop': (26, '', 'should_continue'),
    'GetNextDictKey': (27, '', 'next_key'),
    'U256InvModN': (28, 'b0 b1 n0 n1', 'g0_or_no_inv g1_option s_or_r0 s_or_r1 t_or_k0 t_or_k1'),
    'EvalCircuit': (29, 'n_add_mods add_mod_builtin n_mul_mods mul_mod_builtin', ''),
    'RandomEcPoint': (30, '', 'x y'),
}


def offset(n):
    if type(n) is not int or not -32768 <= n <= 32767:
        raise ValueError('invalid signed offset')
    return n


def ref(r):
    if set(r) != {'register', 'offset'}:
        raise ValueError('invalid reference')
    return Ref({'AP': 0, 'FP': 1}[r['register']], offset(r['offset']))


def imm(x):
    n = int(x, 16)
    return Felt.parse(str(n + P if n < 0 else n))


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


def translate(pc, item, defer_unknown=False):
    (name, args), = item.items()
    if defer_unknown and name not in KINDS:
        # Preserve the PC. Reaching this hint will reject execution in C.
        return Hint(natural(pc), 9)
    tag, inputs, outputs = KINDS[name]
    if set(args) != set(inputs.split() + outputs.split()):
        raise ValueError('bad arguments for ' + name)
    row = Hint(natural(pc), tag)
    for i, key in enumerate(inputs.split()):
        row.args[i] = expression(args[key])
    for i, key in enumerate(outputs.split()):
        row.out[i] = ref(args[key])
    return row


def compile_hints(program, table, defer_unknown=False):
    rows = [translate(pc, item, defer_unknown) for pc, items in table for item in items]
    result = hints(program, (Hint * len(rows))(*rows), len(rows))
    if not result:
        raise ValueError('invalid hint index')
    return result
