"""Ask Lean for the transitive axiom dependencies of the VM bridge theorems."""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
from tempfile import TemporaryDirectory

TOOLS = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(TOOLS.parent / "tests"))
from lean_home import home
ALLOWED = {"propext", "Classical.choice", "Quot.sound"}
# Explicit list so removing a theorem cannot silently reduce coverage.
CHECKS = {
    "residue": ("CResidue", "row_bound dual_carry cancel_eq reduce sub_word subtract tidy cube product mix_bound "
                            "partial_mix partial_bound double_cube double_mix "
                            "add_word add_felt sub_felt divide_pow2 join_x square_terms"),
    "montgomery": ("CMontgomery", "adc_eq negB_eq mac_eq mulx_eq adc_idle borrow_bit terminal "
                   "adx_eq val_lt row_length row_value complete_value rows_spec c_product adx_product "
                   "add_spec neg3_eq c_stage c_finish adx_stage adx_finish trace_eq reduce_spec "
                   "both_products field felt_product cross_value diag_value square_value both_squares "
                   "double_digit diagonal_pair portable_adc sbb_eq sub_spec plusP_eq minusP_eq "
                   "felt_add felt_sub radix_literal kernel_ok unique fe_in fe_out canonical_product "
                   "both_canonical square_eq both_canonical_squares"),
    "natural": ("CNatural", "mac_bound drop_high_zeros row_length row_value rows_value full trial_bound correct_trial coefficient sub_digit borrow_test"),
    "chunks": ("CChunks", "Segment.append Segment.split Segment.lift scalar_prefix scalar_runner collect_valid Valid.lift hybrid_eq hybrid_runner hybrid_reaches"),
    "division": ("CDivision", "low_six invariant quotient refund_guard gross_accounting"),
    "fast": ("CFast", "index_ok no_carry one_add prefix_eq split_column split_correction fold_column finish_eq carry_ok short_eq"),
    "assigned": ("CAssigned", "accepted_frame unique_frame dispatch_edge dispatch_run"),
    "operands": ("COperands", "displacement_eq address_inverse segment_mismatch range128 "
                              "same_slot span_bounds fresh_prefix felt_difference "
                              "zero_words zero_left zero_quotient"),
    "quick": ("CQuick", "canonical signed_offset comparison cross_bits split123 split_words uncapped supply_pair "
                         "ref_guard divisors high_test tagged_eq"),
    "runner": ("CRunner", "accepted_execution replay_history History.first_stop accepted_history Usage.canonical_sound"),
    "trace": ("CTrace", "padding replay_sound included_sound same_memory finish_sound "
                        "accepts_sound checked_execution"),
}
# Compile imports in dependency order, in a fresh strict-v4 environment.
STRICT_CHECKS = {
    "control": ("CControl", "call_plan ret_plan jump_plan advance_plan branch_plan Plan.fetched "
                "relative_eq index_offset ret_step jump_step ap_offset advance_step isZero_iff "
                "branch_step call_assigned call_writes call_fresh"),
    "v4": ("CStrict", "dispatch_edge dispatch_run"),
    "chunks": CHECKS["chunks"],
    "assignments": ("CAssignments", "resolve_dst resolve_target linear_step resolve_right "
                    "resolve_left direct_sound direct_ready copy_at_ap indirect_copy recover_iff recover_sound inverse_sound "
                    "probe_dispatch probe_no_request probe_registered assign_dispatch registered_sound"),
    "plan": ("CPlan", "copy_plan encoded append_edge append_fresh branch_edge arithmetic_edge blocked_empty "
             "appends run_valid run_eq first_error"),
    "operands": CHECKS["operands"],
    "indirect": ("CIndirect", "valid inc_cases classified fetch_row adjacent_iff last_offset ap_width "
                              "stack_offset next_slot enter memory_owner range_owner no_candidate limb_guard "
                              "installed slot_segment preserve registered_edge validate_write reject_write "
                              "bad_source range_push range_valid before_hint group_sound resume cut failure "
                              "range_failure clip_stop clip_next unchanged source_eq scan_eq publish_eq "
                              "run_sound range_check"),
    "equations": ("CEquations", "bump_guard bump compute_ok inverse_eq ready no_immediate within resolved "
                                "direct_handler registered committed run_sound conflict append_hit"),
    "repeat": ("CRepeat", "feedback_address run_registered"),
    "repeat_source": ("CFill", "parsed source_fill"),
    "repeat_refinement": ("CRepeat", "written source_registered"),
    "chunks_v4": ("CStrictChunks", "before_length before_join checked_prefix checked_scalar "
                  "checked_hybrid bounded_valid fast_valid fast_hybrid checked_assignments "
                  "assigned_registered checked_fast checked_plan"),
    "slices": ("CSlices", "prepend_resume split joined plan_slices checked_slices"),
    "schedule": ("CSchedule", "transfer_ok scan_span clear_row indirect_ok equation_ok valid scalar_eq checked"),
}
ANSWER = re.compile(r"^'([^']+)' (?:does not depend on any axioms|depends on axioms: "
                    r"\[([^\]]*)\])$", re.MULTILINE)


# The Lean grammar accepts a very small C89 subset. Do not drop tokens that
# could be part of another operator or silently skip unrecognized characters.
C_TOKEN = re.compile(r'\s+|[A-Za-z_][A-Za-z_0-9]*|[0-9]+|\+\+|[{}()\[\],;*=<]')


def tokenize_c(text):
    tokens = []
    pos = 0
    while pos < len(text):
        match = C_TOKEN.match(text, pos)
        if not match:
            raise ValueError(f'unsupported C token near {text[pos:pos+32]!r}')
        if not match[0].isspace():
            tokens.append(match[0])
        pos = match.end()
    return ' '.join(tokens)


def prepare_copy(directory):
    cc = shlex.split(os.environ.get('CC', 'cc'))
    cppflags = shlex.split(os.environ.get('CPPFLAGS', '-Iinclude'))
    cflags = shlex.split(os.environ.get('CFLAGS', '-O3'))
    warn = shlex.split(os.environ.get('WARN', '-std=c89 -pedantic-errors -Wall -Wextra -Werror'))
    cmd = [*cc, *cppflags, *cflags, *warn, '-fPIC', 'src/repeat.c']
    subprocess.run([*cmd, '-fsyntax-only'], cwd=TOOLS.parent, check=True)
    body = subprocess.check_output([*cmd, '-E', '-P'], cwd=TOOLS.parent, text=True)
    # There is one definition, at EOF. A second declaration, extension or
    # unexpected trailing statement must also go through the parser.
    starts = list(re.finditer(r'\bvoid\s+cvm_repeat\s*\(', body))
    if len(starts) != 1:
        raise ValueError('expected one cvm_repeat')
    tokens = tokenize_c(body[starts[0].start():])
    (directory / 'repeat.tokens').write_text(tokens)


def verify(output, names):
    found = set()
    for name, axioms in ANSWER.findall(output):
        extra = {a.strip() for a in axioms.split(",") if a.strip()} - ALLOWED
        if name in found or extra:
            raise ValueError(f"{name}: duplicate result or unexpected axioms {sorted(extra)}")
        found.add(name)
    if found != set(names):
        raise ValueError(f"incomplete Lean audit: {found ^ set(names)}\n{output[-2000:]}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lean-bin", help="use a pinned compiler with LEAN_PATH already set")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--copy-only", action="store_true",
                      help="check the parsed C fill routine without the dispatcher dependencies")
    mode.add_argument("--v4-only", action="store_true",
                      help="audit the strict dispatcher bridge in the separate v4 Lean environment")
    args = parser.parse_args()
    checks_by_module = STRICT_CHECKS if args.v4_only else CHECKS
    if args.copy_only:
        checks_by_module = {"repeat_source": STRICT_CHECKS["repeat_source"]}
    command = [args.lean_bin] if args.lean_bin else ["lake", "env", "lean"]
    with TemporaryDirectory() as tmp:
        env = os.environ.copy()
        if args.v4_only:
            env["LEAN_PATH"] = os.pathsep.join(filter(None, [tmp, env.get("LEAN_PATH")]))
        for module, (namespace, short) in checks_by_module.items():
            if module == "repeat_source":
                prepare_copy(Path(tmp))
            source = (TOOLS / f"lean_{module}.lean").read_text()
            names = [f"{namespace}.{name}" for name in short.split()]
            checks = "".join(f"#print axioms {name}\n" for name in names)
            path = Path(tmp) / f"lean_{module}.lean"
            path.write_text(source + "\n" + checks)
            output = [f"--root={tmp}", "-o", path.with_suffix(".olean")] if args.v4_only else []
            # The parser of the C copy needs only Lean, not the private model.
            result = subprocess.run([*command, *output, path], text=True, env=env,
                                    cwd=TOOLS.parent if args.copy_only else home(),
                                    stdout=subprocess.PIPE)
            if result.returncode:
                raise RuntimeError(result.stdout[-2000:])
            verify(result.stdout, names)
            print(f"{namespace}: checked dependencies of {len(names)} theorems", flush=True)


if __name__ == "__main__":
    main()
