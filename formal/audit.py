"""Audit the named theorems and their axioms, and export the inputs of the C tests.

Without an argument: the files that need nothing but Lean. With --store: the two
files about the memory model of cairo-vm-lean, which CAIRO_VM_LEAN has to name.
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests'))
from lean_axioms import verify
from lean_home import home
from toolchain import need

PUBLIC = {
    'Product': ('CProduct', 'column_bound exact_columns reconstruction digit_bound pair_exact small_exact combine_exact high_fits pair32_spec portable_exact'),
    'Dict': ('CDict', 'squash_iff_execution closed_once sealed_sound unique_order cursor_complete '
                       'key_span skip_sort per_key partition scatter_bound count_sort stable_scatter'),
    'DictScatter': ('CDictScatter', 'histogram_count rank exact_output chronological squash_iff_execution'),
    'Calls': ('CCalls', 'rollback_suffix child_exit undo_projection journal_refines'),
    'Journal': ('CJournal', 'trace_refines nested_replay parent_failure nested_exit'),
    'Hints': ('CvmHint', 'image_exact divmod_unique sound complete word_iff guard_iff'),
    'CheckedDiv': ('CCheckedDiv', 'kernel_eq accept_iff unique_proposal'),
    'Guards': ('CGuards', 'frame frame_index resolved distance barriers select'),
}
STORE = {
    'Memory': ('CMemory', 'chain walk_exact walk_row span_covers skip_rescan graph conflicting_alias compatible_iff repeat_guard reorder snapshot suffix'),
    'Move': ('CMove', 'undo_install all_resolved simulate atomic_failure relocate_all'),
}
TARGETS = {'Memory': 'memory.tsv', 'Hints': 'hint_image.h'}


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--store', action='store_true')
    exports = STORE if parser.parse_args().store else PUBLIC
    need('lean')
    compiler = os.environ.get('LEAN', 'lean')
    output = ROOT / 'build' / 'formal-lean'
    (output / 'CairoVM/Memory').mkdir(parents=True, exist_ok=True)
    (output / 'formal').mkdir(exist_ok=True)
    env = dict(os.environ, LEAN_PATH=str(output))
    if exports is STORE:
        for module in ['Contracts', 'Memory/Types', 'Memory/Store']:
            path = 'CairoVM/' + module
            subprocess.run([compiler, '-o', output / (path+'.olean'), path+'.lean'],
                           cwd=home(), env=env, check=True)
    for module, (prefix, names) in exports.items():
        cmd = [compiler, '-DwarningAsError=true', '-o', output / 'formal' / (module + '.olean')]
        source = 'formal/' + module + '.lean'
        if module in TARGETS:
            cmd.extend(['--run', source, 'build/' + TARGETS[module]])
        else:
            cmd.append(source)
        result = subprocess.run(cmd, cwd=ROOT, env=env, stdout=subprocess.PIPE, text=True)
        print(result.stdout, end='', flush=True)
        if result.returncode:
            raise SystemExit(f'{source}: not proven, Lean exit {result.returncode}')
        verify(result.stdout, [prefix+'.'+name for name in names.split()])
    total = sum(len(names.split()) for _, names in exports.values())
    print(f'{total} named theorems checked in {len(exports)} files')


if __name__ == '__main__':
    main()
