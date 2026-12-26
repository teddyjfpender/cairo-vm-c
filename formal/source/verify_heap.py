"""Check and link the production kernels with VeriFast.

A successful exit on an empty wrapper is insufficient. Require the prover
to check each expected definition in its production file and finish linking.
"""
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
# Per kernel: the entry, the include folders, and the functions of each file.
KERNELS = {
    'copy': ('src/repeat.c', 'formal/source/opaque', {'src/repeat.c': 'cvm_repeat'}),
    'dict': ('formal/source/dict_verifast.c', 'include src', {
        'src/dict_bins.h': 'dict_prefix dict_slot dict_count dict_put dict_scatter '
                           'dict_distribute dict_minimum dict_prepare'}),
    'calls': ('formal/source/calls_verifast.c', 'include src', {
        'src/journal.h': 'copy_value record_before restore_row undo_rows checkpoint '
                         'restore_effects journal_store close_call reserve_item',
        'src/gas.h': 'charge valid_counter syscall_debit'}),
}


def main(kernel):
    entry, dirs, files = KERNELS[kernel]
    cmd = [os.environ.get('VERIFAST', 'verifast'), '-target', 'Linux64', '-shared',
           '-verbose', '1']
    for path in dirs.split():
        cmd.extend(['-I', path])
    cmd.append(str(ROOT / entry))
    run = subprocess.run(cmd, cwd=ROOT, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True)
    missing = set()
    for file, expected in files.items():
        pattern = re.escape(str(ROOT / file)) + r"\(\d+,\d+-\d+\): Verifying function '([^']+)'"
        missing |= set(expected.split()) - set(re.findall(pattern, run.stdout))
    summary = re.search(r'0 errors found \([1-9]\d* statements verified\)', run.stdout)
    if run.returncode or missing or not summary or 'Program linked successfully.' not in run.stdout:
        # The first error is followed by the statement and the function.
        text = run.stdout.replace(str(ROOT) + '/', '')
        at = re.search(r'^.*\berror: ', text, re.MULTILINE)
        reason = text[at.start():][:1600] if at else text[-1600:]
        raise SystemExit(f'{kernel}: not proven, VeriFast exit {run.returncode}\n{reason}\n'
                         f'not checked: {" ".join(sorted(missing)) or "none"}\n{" ".join(cmd)}')
    print(*files, summary.group(), 'linked')


if __name__ == '__main__':
    main(sys.argv[1])
