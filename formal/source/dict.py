"""Run LP64 dictionary source checks independently to limit SAT memory."""
from verify_c import verify


def prove(name, count):
    command = [
        '--64', '--c89', '-DCVM_PORTABLE_CARRY', '-Iinclude', '-Isrc',
        'formal/source/dict_cbmc.c', 'src/store.c', 'src/temporary.c',
        'src/hints.c', 'src/felt.c', '--function', 'check_' + name,
        '--unwind', '5', '--unwindset', 'insert:3', '--unwinding-assertions',
        '--bounds-check', '--pointer-check', '--unsigned-overflow-check',
        '--signed-overflow-check', '--div-by-zero-check', '--pointer-overflow-check',
        '--slice-formula', '--drop-unused-functions', '--verbosity', '6'
    ]
    verify('dict ' + name, {'check_' + name: count}, command)


if __name__ == '__main__':
    for case, count in [('compare', 2), ('order', 3), ('cursor', 7), ('entry', 7), ('old_hints', 8)]:
        prove(case, count)
