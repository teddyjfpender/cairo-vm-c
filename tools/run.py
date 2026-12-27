#!/usr/bin/env python3
"""Run hint-free compiled CairoZero JSON and export Rust-compatible binary data."""
import argparse
import ctypes as c
import json
import struct
from pathlib import Path

from vm import Addr, Felt, P, Ptr, Regs, Word, bind, error, execute, free, new, program, read, release, size
from vm import natural, regs, assigned_only

BUILTINS = {
    'output': 1, 'range_check': 2, 'range_check96': 3, 'bitwise': 4,
    'pedersen': 5, 'poseidon': 6, 'ec_op': 7, 'keccak': 8, 'ecdsa': 10,
    'add_mod': 11, 'mul_mod': 12,
}
STWO = ('all_cairo_stwo', 'stwo_no_ecop')


class Config(c.Structure):
    _fields_ = [('layout', c.c_char_p), ('declared', c.POINTER(c.c_int)), ('count', Word),
                ('proof', c.c_int), ('modular', c.c_int), ('allow_missing', c.c_int),
                ('entry', Word), ('finish', Word)]


class Runner(c.Structure):
    _fields_ = [('initial', Regs), ('target', Addr), ('count', Word), ('active', Word),
                ('zero', Word), ('segments', Word), ('proof', c.c_int),
                ('kinds', c.c_int * 11), ('bindings', Word * 11)]


class Range(c.Structure):
    _fields_ = [('base', Word), ('width', Word)]


class Proof(c.Structure):
    _fields_ = [('steps', Word), ('padding', Word), ('holes', Word), ('return_base', Word),
                ('rc_min', c.c_uint), ('rc_max', c.c_uint), ('sizes', Word * 6)]


proof_run = bind('proof_run', c.c_int, Ptr, c.POINTER(Config), Word, c.POINTER(Regs),
                 Ptr, Word, c.POINTER(Proof), c.c_int)


class Unpadded(c.Structure):
    _fields_ = [('steps', Word), ('segments', Word), ('start', Word), ('return_base', Word),
                ('return_end', Word), ('output', Word), ('sizes', Word * 14)]


proof_unpadded = bind('proof_unpadded', c.c_int, Ptr, c.POINTER(Config), Word, c.POINTER(Regs),
                      c.POINTER(Unpadded), c.c_int)
proof_public = bind('proof_public', c.c_int, c.POINTER(Unpadded), c.POINTER(Addr), Word,
                    c.POINTER(Word))
Sink = c.CFUNCTYPE(c.c_int, Ptr, Ptr, Word)
plan = bind('prepare_runner', c.c_int, c.POINTER(Runner), c.POINTER(Config))
initialize = bind('initialize', c.c_int, Ptr, c.POINTER(Runner))
finish = bind('finish', c.c_int, Ptr, c.POINTER(Runner), c.POINTER(Word))
ranges = bind('ranges', c.c_int, Ptr, c.POINTER(Word), c.POINTER(Range), Word)
encode_trace = bind('encode_trace', c.c_int, c.POINTER(Range), Word, c.POINTER(Regs),
                    Word, Sink, Ptr)
encode_memory = bind('encode_memory', c.c_int, Ptr, c.POINTER(Range), Word, Sink, Ptr)


pie_memory = bind('encode_pie', c.c_int, Ptr, Sink, Ptr)
load_pie = bind('load_pie', c.c_int, Ptr, Ptr, Word)


def checked(code):
    if code:
        raise ValueError(error(code).decode())


def encode(fn, *args):
    output = bytearray()

    @Sink
    def append(_, data, n):
        try:
            output.extend(c.string_at(data, n))
        except (MemoryError, OverflowError):
            return 9
        return 0

    checked(fn(*args, append, None))
    return bytes(output)


def public_input(layout, q, proof, ranges_, trace, memory):
    """Project the C runner's relocated page-zero inputs into AIR JSON."""
    def bounds(start, end):
        return dict(begin_addr=start, stop_ptr=end)

    first, last = trace[0], trace[proof.steps-1]
    code, stack = ranges_[0].base, ranges_[1].base
    segments = dict(program=bounds(code+first.pc.off, code+last.pc.off),
                    execution=bounds(stack+first.ap, stack+last.ap))
    public = list(range(code, stack+2+q.count))
    public.extend(range(stack+proof.return_base, stack+last.ap))
    if layout == 'small':
        for i, name in enumerate(['output', 'pedersen', 'range_check', 'ecdsa'], 2):
            start = ranges_[i].base
            used = proof.sizes[i] if i == 2 else 0
            segments[name] = bounds(start, start+used)
            public.extend(range(start, start+used))
    values = {addr: hex(int.from_bytes(word, 'little'))
              for addr, word in struct.iter_unpack('<Q32s', memory)}
    return dict(layout=layout, rc_min=proof.rc_min, rc_max=proof.rc_max,
                n_steps=proof.steps, memory_segments=segments, dynamic_params=None,
                public_memory=[dict(address=k, value=values.get(k), page=0) for k in public])


def public_cells(layout, q, proof, ranges_, trace, used, memory):
    """The public input that cairo-vm writes, without the bounds of range checks.

    They count only for padding. The cells come from the library.
    """
    def bounds(start, end):
        return dict(begin_addr=start, stop_ptr=end)

    count = Word()
    checked(proof_public(proof, None, 0, count))
    cells = (Addr * count.value)()
    checked(proof_public(proof, cells, len(cells), count))
    first, last = trace[0], trace[proof.steps-1]
    segments = dict(program=bounds(ranges_[0].base+first.pc.off, ranges_[0].base+last.pc.off),
                    execution=bounds(ranges_[1].base+first.ap, ranges_[1].base+last.ap))
    names = {v: k for k, v in BUILTINS.items()}
    for i in range(q.active):
        start = ranges_[2+i].base
        segments[names[q.kinds[i]]] = bounds(start, start+used[2+i])
    values = {addr: hex(int.from_bytes(word, 'little'))
              for addr, word in struct.iter_unpack('<Q32s', memory)}
    keys = [ranges_[a.seg].base+a.off for a in cells]
    return ([[a.seg, a.off] for a in cells],
            dict(layout=layout, n_steps=proof.steps, memory_segments=segments, dynamic_params=None,
                 public_memory=[dict(address=k, value=values.get(k), page=0) for k in keys]))


def run(document, budget=100000, layout='all_cairo', fast=True, export=True,
        pie=False, assigned=None, proof=False, witness=False, padding=True):
    if int(document['prime'], 16) != P:
        raise ValueError('wrong Cairo prime')
    if document.get('hints') != {}:
        raise ValueError('this command only accepts an empty CairoZero hint table')
    if witness and assigned is not None:
        raise ValueError('Lean runner histories require a fresh start')
    natural(budget, 2_000_000)
    tags = [BUILTINS[x] for x in document['builtins']]
    if not padding and (not proof or witness):
        raise ValueError('only a proof run goes without padding, and Lean cannot check it yet')
    if proof and (pie or assigned is not None or layout not in (('plain', 'small') if padding else STWO)):
        raise ValueError('proof mode requires a fresh run without PIE, in the layout plain or small, '
                         'or without padding in all_cairo_stwo or stwo_no_ecop')
    entry = natural(document['identifiers']['__main__.__start__' if proof else '__main__.main']['pc'])
    stop = natural(document['identifiers']['__main__.__end__']['pc']) if proof else 0
    config = Config(layout.encode('ascii'), (c.c_int * len(tags))(*tags), len(tags),
                    int(proof), 1, 0, entry, stop)
    q = Runner()
    checked(plan(q, config))
    n = len(document['data'])
    caps = [n, 2*budget+16] + [max(16, budget+1)] * (q.segments-2)
    if assigned is not None:
        caps, payload = assigned
        if len(caps) != q.segments or caps[0] != n:
            raise ValueError('inconsistent PIE segment dimensions')
    if not 0 < n <= 1_000_000 or sum(caps) > 16_777_216:
        raise ValueError('program or requested capacity out of range')
    code = (Felt * n)(*(Felt.parse(str(int(x, 16))) for x in document['data']))
    p = program(code, n)
    if not p:
        raise MemoryError('program allocation')
    v = None
    try:
        v = new(p, (Word * len(caps))(*caps), len(caps), 7)
        if not v:
            raise MemoryError('VM allocation')
        trace = (Regs * budget)() if export or proof or witness else None
        steps, base = Word(), Word()
        if proof and not padding:
            padded = Unpadded()
            checked(proof_unpadded(v, config, budget, trace, padded, fast))
            steps.value, base.value = padded.steps, padded.return_base
        elif proof:
            padded = Proof()
            seen = (c.c_ubyte * sum(caps[1:3]))()
            checked(proof_run(v, config, budget, trace, seen, len(seen), padded, fast))
            steps.value, base.value = padded.steps, padded.return_base
        else:
            checked(initialize(v, q))
            if assigned is not None:
                checked(load_pie(v, payload, len(payload)))
                assigned_only(v, 1)
            checked(execute(v, budget, q.target, trace, steps, fast))
            if regs(v).row()[:2] != [q.target.seg, q.target.off]:
                raise ValueError('step budget exhausted before return')
            checked(finish(v, q, base))
        out = []
        for i in range(q.active):
            if q.kinds[i] == BUILTINS['output']:
                seg = 2+i
                out = [read(v, Addr(seg, j)).export() for j in range(size(v, seg))]
        result = dict(steps=steps.value, registers=regs(v).row(), return_base=base.value,
                      output=out)
        if proof:
            result.update(sizes=list(padded.sizes[:q.segments]))
            if padding:
                result.update(padding=padded.padding, holes=padded.holes)
            else:
                result.update(used=[size(v, i) for i in range(q.segments)])
        if witness:
            import history
            result['witness'] = history.encode(v, config, document, q.segments, trace,
                                               steps.value, base.value, result.get('padding', 0))
            if proof:
                result['witness'].update(holes=padded.holes, rc_min=padded.rc_min,
                                         rc_max=padded.rc_max, sizes=result['sizes'])
        if pie:
            result['raw'] = encode(pie_memory, v)
            result['sizes'] = [size(v, i) for i in range(q.segments)]
        if export or witness:
            r = (Range * q.segments)()
            checked(ranges(v, padded.sizes if proof else None, r, q.segments))
            result['memory'] = encode(encode_memory, v, r, q.segments)
            result['trace'] = encode(encode_trace, r, q.segments, trace, steps.value)
            if witness:
                result['witness']['records'] = [
                    [list(row) for row in struct.iter_unpack('<QQQ', result['trace'])],
                    [[key, str(int.from_bytes(x, 'little'))]
                     for key, x in struct.iter_unpack('<Q32s', result['memory'])]]
            if proof and not padding:
                result['data'] = [[read(v, Addr(i, j)).export() for j in range(n)]
                                  for i, n in enumerate(result['used'])]
                result['rows'] = [r.row() for r in trace[:padded.steps]]
                result['cells'], result['public'] = public_cells(
                    layout, q, padded, r, trace, result['used'], result['memory'])
            elif proof:
                air = public_input(layout, q, padded, r, trace, result['memory'])
                if witness:
                    result['witness']['air'] = air
                if export:
                    result['public'] = air
            if not export:
                del result['trace'], result['memory']
        return result
    finally:
        free(v)
        release(p)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('program', type=Path)
    p.add_argument('--steps', type=int, default=100000)
    p.add_argument('--layout')
    p.add_argument('--proof', action='store_true', help='a proof run, padded in the layout plain or small')
    p.add_argument('--no-padding', action='store_true',
                   help='with --proof: the rows as they ran, in a layout of STWO')
    p.add_argument('--air-public', type=Path, help='write proof-mode AIR public input JSON, '
                   'without padding only what does not depend on it')
    p.add_argument('--reference', action='store_true')
    p.add_argument('--check-lean', action='store_true', help='check the entire run before export')
    p.add_argument('--lean-bin', help='use the pinned compiler directly with LEAN_PATH set')
    p.add_argument('--lean-witness', type=Path, help='check and save a Lean runner JSONL witness')
    p.add_argument('--memory', type=Path)
    p.add_argument('--trace', type=Path)
    args = p.parse_args()
    if args.air_public and not args.proof:
        p.error('--air-public requires --proof')
    if args.no_padding and not args.proof:
        p.error('--no-padding requires --proof')
    verify = args.check_lean or args.lean_witness is not None
    if args.lean_bin and not verify:
        p.error('--lean-bin requires --check-lean or --lean-witness')
    paths = [x.resolve() for x in (args.program, args.memory, args.trace, args.air_public,
                                    args.lean_witness) if x]
    if len(paths) != len(set(paths)):
        p.error('input and output paths must be distinct')
    try:
        layout = args.layout or ('all_cairo_stwo' if args.no_padding else
                                 'plain' if args.proof else 'all_cairo')
        result = run(json.loads(args.program.read_bytes()), args.steps, layout,
                     not args.reference, bool(verify or args.memory or args.trace or args.air_public),
                     proof=args.proof, witness=verify, padding=not args.no_padding)
        if verify:
            import history
            claim = result.pop('witness')
            history.check(claim, result, args.lean_bin)
            result['lean_checked'] = True
            if args.lean_witness:
                args.lean_witness.write_text(json.dumps(claim, separators=(',', ':')) + '\n')
        public = result.pop('public', None)
        for name in ('rows', 'cells', 'data'):
            result.pop(name, None)
        if args.air_public:
            args.air_public.write_text(json.dumps(public, indent=2, sort_keys=True) + '\n')
        for name, dest in [('memory', args.memory), ('trace', args.trace)]:
            data = result.pop(name, None)
            if dest:
                dest.write_bytes(data)
    except (ValueError, KeyError, TypeError, OSError) as exc:
        p.error(str(exc))
    print(json.dumps(result))


if __name__ == '__main__':
    main()
