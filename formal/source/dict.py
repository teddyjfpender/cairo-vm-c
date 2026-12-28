"""Run LP64 dictionary source checks independently to limit SAT memory. Then plant faults in
what lookup remembers."""
from verify_c import ROOT, everything, plant, reach, verify

COUNTS = {'compare': 2, 'order': 3, 'cursor': 7, 'entry': 7, 'old_hints': 8,
          'remembered': 3, 'remembered_write': 5, 'remembered_reset': 5}
COVERS = {'remembered': 5, 'write, 2 keys, then dictionary 2': 3}
# A write is proven for each tree that the dictionary can have before, and for a look into
# the same dictionary and into the other one. All in one took more than 5 GB.
TREES = [(0, 0), (1, 0), (2, 0), (2, 1)]
WRITES = {f'write, {keys} keys{" to the left" if left else ""}, then dictionary {look}':
          [f'-DKEYS={keys}', f'-DLEFT={left}', f'-DLOOK={look}'] for keys, left in TREES for look in (2, 3)}
TURNED = 'write, 2 keys, then dictionary 2'
FAULTS = {
    'a remembered key is that of another dictionary': ('remembered', [
        ('src/dict.c', 'if (d->recent[i].owner == t) {', 'if (d->recent[i].owner) {')]),
    'a remembered key is one with the same low word': ('remembered', [
        ('src/dict.c', '        if (!compare(key,&n->key)) return n;\n', '        return n;\n')]),
    'a key is remembered for the first dictionary': ('remembered', [
        ('src/dict.c', 'd->recent[i].owner = t;', 'd->recent[i].owner = d->trackers+2;')]),
    'a turned tree loses a key': (TURNED, [
        ('src/dict.c', '    n->right = r->left;\n', '    n->right = NULL;\n    r->right = NULL;\n')]),
    'a reset leaves the remembered keys': ('remembered_reset', [
        ('src/dict.c', '    if (d->used) memset(d->recent,0,sizeof d->recent);\n', '')]),
}


def check(name):
    return 'check_' + ('remembered_write' if name in WRITES else name)


def command(name, root=ROOT):
    return [
        '--64', '--c89', '-DCVM_PORTABLE_CARRY', f'-I{root}/include', f'-I{root}/src',
        f'{root}/formal/source/dict_cbmc.c', *(f'{root}/src/{s}.c' for s in ('store', 'temporary', 'hints', 'felt')),
        '--function', check(name), *WRITES.get(name, []),
        '--unwind', '34' if 'remembered' in check(name) else '5', '--unwindset', 'insert:3', '--unwinding-assertions',
        '--bounds-check', '--pointer-check', '--unsigned-overflow-check',
        '--signed-overflow-check', '--div-by-zero-check', '--pointer-overflow-check',
        '--slice-formula', '--drop-unused-functions', '--verbosity', '6'
    ]


def prove(name):
    verify('dict ' + name, {check(name): COUNTS[check(name)[6:]]}, command(name))


def cover(name):
    reach('dict ' + name, COVERS[name], [x for x in command(name) if not x.endswith(('-check', '-assertions'))])


def reject(what):
    name, edits = FAULTS[what]
    plant(what, edits, ['dict_cbmc.c'], lambda root: command(name, root), check(name) + '.assertion.')


if __name__ == '__main__':
    everything('dict', [(prove, name) for name in [*COUNTS, *WRITES] if name != 'remembered_write'] + [(cover, name) for name in COVERS] +
               [(reject, what) for what in FAULTS])
