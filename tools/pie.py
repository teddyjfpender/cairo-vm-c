"""Create or replay a dense CairoZero PIE v1.1 with a subset of four builtins.

This profile requires complete output, Pedersen, range-check and bitwise
instances. It has no extra segments, source hints, output attributes or
pages. Replay consumes assigned cells. Use --fresh to also require that
execution from the empty runner produces exactly the archive's contents.
"""
import argparse
import json
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile, BadZipFile
import run
from vm import natural, P

NAMES = ('version.json', 'metadata.json', 'memory.bin',
         'additional_data.json', 'execution_resources.json')
WIDTH = {'output': 1, 'pedersen': 3, 'range_check': 1, 'bitwise': 5}


def profile(names):
    if not isinstance(names, list) or names != [name for name in WIDTH if name in names]:
        raise ValueError('unsupported or out-of-order PIE builtins')
    return names


def members(program, result):
    names = profile(program['builtins'])
    sizes = result['sizes']
    if len(sizes) != len(names)+4 or sum(sizes)*40 != len(result['raw']) or any(sizes[-2:]):
        raise ValueError('expected dense segments and empty return segments')
    def segment(i):
        return dict(index=i, size=sizes[i])
    stripped = dict(data=[int(x, 16) for x in program['data']], builtins=names,
                    main=program['identifiers']['__main__.main']['pc'], prime=P)
    meta = dict(program=stripped, program_segment=segment(0),
                execution_segment=segment(1), ret_fp_segment=segment(2+len(names)),
                ret_pc_segment=segment(3+len(names)),
                builtin_segments={name: segment(i) for i, name in enumerate(names, 2)},
                extra_segments=[])
    extra, counts = {}, {}
    for i, name in enumerate(names, 2):
        key = name + '_builtin'
        counts[key], remainder = divmod(sizes[i], WIDTH[name])
        if remainder:
            raise ValueError(f'incomplete {name} instance')
        if name == 'output':
            extra[key] = dict(pages={}, attributes={})
        elif name == 'pedersen':
            # cvm_finish recomputed or checked every supplied output. Never
            # use an archive's verified-address list to bypass those checks.
            extra[key] = [[i, j] for j in range(2, sizes[i], 3)]
        else:
            extra[key] = None
    resources = dict(n_steps=result['steps'], n_memory_holes=0,
                     builtin_instance_counter=counts)
    return dict(zip(NAMES, [dict(cairo_pie='1.1'), meta, result['raw'], extra, resources]))


def unique(pairs):
    doc = dict(pairs)
    if len(doc) != len(pairs):
        raise ValueError('duplicate JSON key')
    return doc


def read(path):
    contents = {}
    with ZipFile(path) as z:
        if sorted(z.namelist()) != sorted(NAMES):
            raise ValueError('unexpected PIE entries')
        for name in NAMES:
            limit = 128*1024*1024 if name == 'memory.bin' else 16*1024*1024
            if z.getinfo(name).file_size > limit:
                raise ValueError('PIE member exceeds limit')
            data = z.read(name)
            contents[name] = data if name == 'memory.bin' else json.loads(
                data, object_pairs_hook=unique)
    return contents


def write(path, contents):
    with ZipFile(path, 'w', compression=ZIP_DEFLATED) as z:
        for name in NAMES:
            item = contents[name]
            data = item if isinstance(item, bytes) else json.dumps(
                item, separators=(',', ':')).encode()
            z.writestr(name, data)


def same(observed, expected):
    for key in NAMES:
        a, b = observed[key], expected[key]
        if key == 'memory.bin':
            ok = a == b
        else:
            ok = json.dumps(a, sort_keys=True) == json.dumps(b, sort_keys=True)
        if not ok:
            raise ValueError(f'PIE mismatch in {key}')


def replay(contents, fast=True, fresh=False):
    meta = contents['metadata.json']
    data = meta['program']
    names = profile(data['builtins'])
    if data['prime'] != P or not data['data']:
        raise ValueError('unsupported CairoZero PIE program')
    pc = natural(data['main'], len(data['data'])-1)
    document = dict(prime=hex(P), builtins=names, hints={},
                    data=[hex(natural(x, P-1)) for x in data['data']],
                    identifiers={'__main__.main': dict(pc=pc)})
    segments = [meta['program_segment'], meta['execution_segment']]
    segments.extend(meta['builtin_segments'][name] for name in names)
    segments.extend([meta['ret_fp_segment'], meta['ret_pc_segment']])
    sizes = [natural(s['size'], 16_777_216) for s in segments]
    raw = contents['memory.bin']
    if sum(sizes)*40 != len(raw) or any(sizes[-2:]):
        raise ValueError('inconsistent PIE dimensions')
    budget = natural(contents['execution_resources.json']['n_steps'], 2_000_000)
    result = run.run(document, budget, fast=fast, pie=True, assigned=(sizes, raw))
    same(contents, members(document, result))
    if fresh:
        independent = run.run(document, budget, fast=fast, pie=True)
        same(contents, members(document, independent))
        if result['trace'] != independent['trace']:
            raise ValueError('assigned and fresh traces disagree')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path)
    parser.add_argument('--create', type=Path, help='create a PIE from a compiled program')
    parser.add_argument('--fresh', action='store_true')
    parser.add_argument('--reference', action='store_true')
    args = parser.parse_args()
    try:
        if args.create:
            if args.input.resolve() == args.create.resolve():
                raise ValueError('distinct paths required')
            program = json.loads(args.input.read_bytes(), object_pairs_hook=unique)
            result = run.run(program, fast=not args.reference, pie=True)
            bundle = members(program, result)
            replay(bundle, fast=not args.reference)
            write(args.create, bundle)
        else:
            result = replay(read(args.input), fast=not args.reference, fresh=args.fresh)
    except (ValueError, KeyError, TypeError, OSError, BadZipFile) as exc:
        parser.error(str(exc))
    print(json.dumps({k: result[k] for k in ('steps', 'registers', 'sizes', 'output')}))


if __name__ == '__main__':
    main()
