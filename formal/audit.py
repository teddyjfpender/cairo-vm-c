"""Audit the named theorems and their axioms, and export the inputs of the C tests.

Without an argument: the files that need nothing but Lean. With --spec: only those
of formal/spec. With --store: the two files about the memory model of cairo-vm-lean,
which CAIRO_VM_LEAN has to name.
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
    'Guards': ('CGuards', 'frame frame_index resolved distance barriers select calc_tag calc_index calc_range calc_prefix calc_marks class_pointer indirect_marks range_pointer range_three push_index push_width witness_products'),
}
STORE = {
    'Memory': ('CMemory', 'chain walk_exact walk_row span_covers skip_rescan graph conflicting_alias compatible_iff repeat_guard reorder snapshot suffix'),
    'Move': ('CMove', 'undo_install all_resolved simulate atomic_failure relocate_all'),
}
# The definitions of formal/spec and what is proven about them, in the order in which
# they import each other. Known holds published answers, Oracle is the program.
SPEC = {
    'spec/Field': ('Spec.Field', 'powMod_eq prime mul_inverse product_zero divide_iff share_eq share_zero '
                                 'divideAll_eq'),
    'spec/Group': ('Spec.Group', 'windows digits_exact digits_small digits_sum hit_shift walk_some other_walk '
                                 'window_check'),
    'spec/Curve': ('Spec.Curve', 'constants add_on add_comm neg_add sign times_eq pedersen_windows ecOp_iff'),
    'spec/Reduce': ('Spec.Reduce', 'lower_exact reduce_exact reduce_unique formula unique_eq out_eq zero_iff '
                                   'partial_mix partial_bound double_cube double_mix'),
    'spec/Formulas': ('Spec.Formulas', 'join_bounds twice_bounds join_point twice_point join_words twice_words xyzz_bounds xyzz_point xyzz_words xyzz_inverse '
                                       'clear_bounds set_bounds shared_words shared_fourth clear_point set_point shared_collision '
                                       'signed_digit signed_limb correction_schedule '
                                       'group_bounds group_words prefixes_nonzero inverse_step reverse_inverses '
                                       'normalize_eq normalize_divide xyzz_quotient xyzz_many'),
    'spec/Blake': ('Spec.Blake', 'mix_comm half_any_order rows_rounds lanes_rounds iv_exact sigma_permutes'),
    'spec/Block': ('Spec.Block', 'run_split mixed_eq Sound.either Sound.only Sound.one Sound.andThen loop_sound traced_run loop_eq'),
    'spec/Trace': ('Spec.Trace', 'stale early execute_same chain_log loop_rows loop_inside Inside.either Inside.andThen '
                                 'chain_slots noted_sound rows_eq rows_prefix row_at'),
    'spec/Step': ('Spec.Step', 'refused'),
    'spec/Shortcuts': ('Spec.Shortcuts', 'assert_step append_exact indirect_exact append_sound indirect_sound engine_eq'),
    'spec/Groups': ('Spec.Groups', 'write_reads memory_keeps equation_exact solve_exact group_exact '
                                   'prepared_bounds move_interval move_chunk prepared_exact load_exact '
                                   'copy_append word_sum sum_append jump_exact branch_exact advance_exact ret_exact call_exact '
                                   'compare_branch_exact compare_branch_run'),
    'spec/Class': ('Spec.Class', 'append_rows indirect_rows group_rows load_rows copy_rows copy_slots sum_rows '
                                 'single_rows one_exact chain_rows least_rows class_rows class_inside class_rows_eq plan_good grouped_eq'),
    'spec/Finish': ('Spec.Finish', 'end_step padded_run unpadded_prefix padded_get double_least places_later step_later '
                                   'cells_final padding_holes apart in_range proof_rows'),
    'spec/Known': ('Spec.Known', ''),
    'spec/Oracle': ('Spec.Oracle', ''),
}
TARGETS = {'Memory': 'memory.tsv', 'Hints': 'hint_image.h'}


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    group = parser.add_mutually_exclusive_group()
    group.add_argument('--spec', action='store_true')
    group.add_argument('--store', action='store_true')
    args = parser.parse_args()
    exports = STORE if args.store else SPEC if args.spec else {**PUBLIC, **SPEC}
    need('lean')
    compiler = os.environ.get('LEAN', 'lean')
    output = ROOT / 'build' / 'formal-lean'
    (output / 'CairoVM/Memory').mkdir(parents=True, exist_ok=True)
    (output / 'formal/spec').mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, LEAN_PATH=str(output))
    if exports is STORE:
        for module in ['Contracts', 'Memory/Types', 'Memory/Store']:
            path = 'CairoVM/' + module
            subprocess.run([compiler, '-o', output / (path+'.olean'), path+'.lean'],
                           cwd=home(), env=env, check=True)
    for module, (prefix, names) in exports.items():
        cmd = [compiler, '-DwarningAsError=true', '-o', output / 'formal' / (module + '.olean')]
        source = 'formal/' + module + '.lean'
        if module in SPEC:
            # The oracle is compiled from these.
            cmd += ['-c', output / 'formal' / (module + '.c')]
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
