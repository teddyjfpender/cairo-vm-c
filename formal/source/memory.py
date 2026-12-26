"""Check each memory partition independently to keep the SAT formulas small."""
from concurrent.futures import ThreadPoolExecutor
from itertools import product
import os
from verify_c import verify


def prove(spec):
    name, args = spec
    cmd = ['--64', '-DCVM_PORTABLE_CARRY', '-Iinclude', '-Isrc',
           '--unwind', '6', '--unwinding-assertions', '--slice-formula',
           '--drop-unused-functions', '--verbosity', '5', *args]
    verify(name, {'main': 8}, cmd)


def main():
    jobs = [('transfer %d,%d' % (a,b), [
        f'-DBASE_A={a}', f'-DBASE_B={b}', 'formal/source/transfer.c',
        'src/store.c', '--unwindset', 'main.0:9']) for a,b in product(range(3), repeat=2)]
    jobs.extend((f'store {seg}', [f'-DSTORE_SEGMENT={seg}', 'formal/source/store.c',
                                 'src/store.c', 'src/builtin.c', 'src/felt.c'])
                for seg in [-1,0,1,2,4])
    with ThreadPoolExecutor(int(os.environ.get('SOURCE_JOBS', '1'))) as pool:
        list(pool.map(prove, jobs))


if __name__ == '__main__':
    main()
