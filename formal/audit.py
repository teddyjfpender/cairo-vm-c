"""Compile the real Store, audit the proof files, generate native inputs."""
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests'))
from lean_axioms import verify
from lean_home import home

EXPORTS = {
    'Product': ('CProduct', 'column_bound exact_columns reconstruction digit_bound pair_exact small_exact combine_exact high_fits pair32_spec portable_exact'),
    'Memory': ('CMemory', 'chain walk_exact walk_row span_covers skip_rescan graph conflicting_alias compatible_iff repeat_guard reorder snapshot suffix'),
    'Move': ('CMove', 'undo_install all_resolved simulate atomic_failure relocate_all'),
    'Dict': ('CDict', 'squash_iff_execution closed_once sealed_sound unique_order cursor_complete '
                       'key_span skip_sort per_key partition scatter_bound count_sort stable_scatter'),
    'DictScatter': ('CDictScatter', 'histogram_count rank exact_output chronological squash_iff_execution'),
    'Calls': ('CCalls', 'rollback_suffix child_exit undo_projection journal_refines'),
    'Journal': ('CJournal', 'trace_refines nested_replay parent_failure nested_exit'),
    'Hints': ('CvmHint', 'image_exact divmod_unique sound complete word_iff guard_iff'),
    'CheckedDiv': ('CCheckedDiv', 'kernel_eq accept_iff unique_proposal'),
}


def main():
    compiler = os.environ.get('LEAN', 'lean')
    pinned = (ROOT / 'lean-toolchain').read_text().strip().split(':v')[-1]
    version = subprocess.check_output([compiler, '--version'], text=True)
    if f'version {pinned},' not in version:
        raise RuntimeError(f'expected Lean {pinned}, got {version}')
    output = ROOT / 'build' / 'formal-lean'
    (output / 'CairoVM/Memory').mkdir(parents=True, exist_ok=True)
    (output / "formal").mkdir(exist_ok=True)
    env = dict(os.environ, LEAN_PATH=str(output))
    for module in ['Contracts', 'Memory/Types', 'Memory/Store']:
        path = 'CairoVM/' + module
        subprocess.run([compiler, '-o', output / (path+'.olean'), path+'.lean'],
                       cwd=home(), env=env, check=True)
    targets = {'Memory': 'memory.tsv', 'Hints': 'hint_image.h'}
    for module, (prefix, exports) in EXPORTS.items():
        cmd = [compiler, '-DwarningAsError=true']
        source = 'formal/' + module + '.lean'
        if module in ('Product', 'Hints', 'Dict', 'Calls', 'Memory'):
            cmd.extend(['-o', output / 'formal' / (module + '.olean')])
        if module in targets:
            cmd.extend(['--run', source, 'build/' + targets[module]])
        else:
            cmd.append(source)
        result = subprocess.run(cmd, cwd=ROOT, env=env, stdout=subprocess.PIPE, text=True)
        print(result.stdout, end='', flush=True)
        result.check_returncode()
        verify(result.stdout, [prefix+'.'+name for name in exports.split()])


if __name__ == '__main__':
    main()
