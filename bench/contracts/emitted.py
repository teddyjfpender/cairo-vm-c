"""Offline compile selected contract PCs, then run from the normal raw ABI.

A single profiling call chooses PCs. The generated C contains the full class
image, never a storage value, calldata, result, branch outcome or witness.
Unsupported PCs fall back to the checked execution engine.
"""
import argparse
from collections import Counter
import ctypes as c
import os
from pathlib import Path
import shlex
import statistics
import subprocess
import tempfile

from frames import Frame, ROOT, vm, check, checked, workloads
from native import Native, free_table, new_table, measure

attach = vm.bind('attach', c.c_int, vm.Ptr, vm.Ptr)


def compile_image(frame, directory, count):
    binary = directory / 'specialized.so'
    code = directory / 'specialized.c'
    profile = directory / 'profile.pcs'
    hist = Counter(r[1] for r in frame.rows[:-1] if r[0] == 0)
    hot = [pc for pc, _ in hist.most_common(count)]
    profile.write_text(''.join(f'{pc}\n' for pc in hot))
    with code.open('w') as out:
        subprocess.run([ROOT / 'build/emit', 'cvm_entry', profile], stdout=out,
                       input=''.join(f'{x}\n' for x in frame.words), text=True, check=True)
    cc = shlex.split(os.environ.get('CC', 'cc'))
    flags = shlex.split(os.environ.get('CFLAGS', '-O3'))
    subprocess.run([*cc, *flags, '-std=c89', '-pedantic-errors', '-Wall', '-Wextra', '-Werror',
                    '-Iinclude', '-Isrc', '-fPIC', '-shared', code, ROOT / 'build/libcvm.a',
                    '-o', binary], check=True, cwd=ROOT)
    mod = c.CDLL(str(binary))
    return mod, c.addressof(c.c_char.in_dll(mod, 'cvm_entry_module'))


def test(name, contract, call, storage, table, args):
    frame = Frame(contract, call, storage).run()
    v = Native(contract, call, storage, frame, table)
    try:
        with tempfile.TemporaryDirectory() as tmp:
            mod, handle = compile_image(frame, Path(tmp), args.pcs)
            check(mod, 'generated module did not load')
            checked(attach(v.v, handle))
            v.test(frame)
            print(f'{name} matched {frame.steps} steps, including the short-budget rejection', flush=True)
            if args.samples:
                v.enable_cache()
                for label, h in [('fast', None), ('emitted', handle)]:
                    checked(attach(v.v, h))
                    v.run()
                    times = measure(v, args.samples, args.repeats)
                    v.verify(frame)
                    print(label, 'warm public operands, median us',
                          {k: statistics.median(xs)/1000 for k, xs in times.items()})
            checked(attach(v.v, None))
    finally:
        v.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('fixtures', type=Path)
    parser.add_argument('--pcs', type=int, default=128)
    parser.add_argument('--samples', type=int, default=0)
    parser.add_argument('--repeats', type=int, default=20)
    parser.add_argument('--only', nargs='+')
    args = parser.parse_args()
    if args.pcs <= 0 or args.repeats <= 0 or args.samples < 0:
        parser.error('invalid budget')
    table = new_table()
    check(table, 'table allocation')
    seen = set()
    try:
        for name, contract, call, storage, _ in workloads(args.fixtures):
            if not args.only or name in args.only:
                test(name, contract, call, storage, table, args)
                seen.add(name)
    finally:
        free_table(table)
    check(seen and (not args.only or seen == set(args.only)), 'unknown workload')


if __name__ == '__main__':
    main()
