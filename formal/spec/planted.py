"""Plant mistakes and see each one refused. A guard that cannot go red is no guard.

  make check-spec-planted

Each entry is a wrong but tempting shortcut. The Lean ones have to break the
theorem that is named, not just any line. The ones in C have to make
compare.py find a difference. All of it happens in a temporary copy.
"""
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
BUILT = ROOT / 'build/formal-lean'

LEAN = [
    ('append to a cell without looking whether it is empty', 'Shortcuts',
     'x.out.read x.ap = none ∧ x.ap + 1', 'x.ap + 1', 'append_exact'),
    ('run over the exit inside a block', 'Shortcuts',
     '!p.hinted x.pc && stop ≠ some (0, x.pc)', '!p.hinted x.pc', 'go_clear'),
    ('run over a hint inside a block', 'Shortcuts',
     '!p.hinted x.pc && stop', 'stop', 'go_clear'),
    ('believe the pointer without checking where it is read', 'Shortcuts',
     'k = slot ∧ x.out.read to = none', 'x.out.read to = none', 'indirect_exact'),
    ('doubling: skip a reduction', 'Formulas', '.sub 0 7 8 3, .tidy 0 0,', '.sub 0 7 8 3,', 'twice_bounds'),
    ('addition: add 3 P instead of 5 P before a difference', 'Formulas',
     '.sub 0 11 0 5', '.sub 0 11 0 3', 'join_bounds'),
    ('doubling: forget the term of the curve in the slope', 'Formulas',
     '.mul 7 3 3, .add 6 6 7,', '', 'twice_point'),
    ('EC_OP in windows: leave out the last comparison of a window', 'Group',
     '∀ j, j < w →', '∀ j, j + 1 < w →', 'window_check'),
    ('signed digits: drop the carry at the end', 'Group',
     '(digits w borrow n m).1) + ((digits w borrow n m).2 : Int) * 2^(at_ + w*n)', '(digits w borrow n m).1)',
     'digits_exact'),
    ('one inversion for many divisions, without looking for a zero', 'Field',
     'if b = 0 then none else some (a * i)', 'some (a * i)', 'divideAll_eq'),
    ('Blake2s: two message words change places in round 8', 'Blake', '#[13, 11,  7, 14,', '#[11, 13,  7, 14,', 'Known'),
    ('rows: the interior row has the ap of the start of the group', 'Class',
     '(x.start.pcSegment, x.pc, x.ap, x.start.fp)\n\nabbrev', '(x.start.pcSegment, x.pc, x.start.ap, x.start.fp)\n\nabbrev',
     'append_rows'),
    ('rows: write the row after the instruction', 'Trace',
     '  | 0, x, at_, b => (one x).map fun y => (1, y, put b at_ (row x))',
     '  | 0, x, at_, b => (one x).map fun y => (1, y, put b at_ (row y))', 'chain_log'),
    ('rows: count the row of a refused instruction', 'Trace',
     '.error (e, ⟨t, b, x.count⟩)', '.error (e, ⟨t, b, x.count+1⟩)', 'execute_same'),
    ('two blocks in a row: forget the steps of the first one', 'Block', '| some r => r.add o.done', '| some r => r',
     'Sound.andThen'),
    ('two blocks in a row: the second one gets the whole limit', 'Trace', 'theorem Inside.andThen {a b : Block (Kept γ ρ) ε}',
     'def andThen (a b : Block (Kept γ ρ) ε) (go : Kept γ ρ → Bool) : Block (Kept γ ρ) ε := fun n t =>\n'
     '  (a n t).map fun o =>\n    if o.error.isNone && go o.state && decide (o.done ≤ n) then\n'
     '      match b n o.state with\n      | some r => r.add o.done\n      | none => o\n    else o\n\n'
     'theorem Inside.andThen {a b : Block (Kept γ ρ) ε}', 'Inside.andThen'),
    ('a call that writes its two cells the other way around', 'Groups',
     '#[some (.ptr 1 fp), some (.ptr 0 back)]', '#[some (.ptr 0 back), some (.ptr 1 fp)]', 'frame_writes'),
    ('a return lands on a return behind the exit', 'Class',
     's.pcSegment = 0 && !p.hinted s.pc && stop ≠ some (0, s.pc)', 's.pcSegment = 0 && !p.hinted s.pc', 'chain_rows'),
    ('a call takes the return behind it although that has a hint', 'Class',
     's.pcSegment = 0 && !p.hinted s.pc && stop', 's.pcSegment = 0 && stop', 'chain_rows'),
    ('repeat a copy without comparing the immediate', 'Groups',
     '(i.source ≠ .imm || p.image.read (pc+1) = some b)', 'true', 'copy_append'),
    ('padding: one row too few', 'Finish', 'rows ++ Array.replicate (steps - rows.size) last',
     'rows ++ Array.replicate (steps - rows.size - 1) last', 'padded_run'),
    ('padding: no room for the end step', 'Finish', 'if used < steps ∧ enough steps', 'if used ≤ steps ∧ enough steps',
     'double_least'),
    ('final addresses: segments that overlap', 'Finish', '1 + (sizes.take t).sum', '1 + (sizes.take (t-1)).sum', 'base_next'),
    ('a call that may start anywhere', 'Step', 'i.dst = 0 ∧ i.op0 = 1 ∧ ', '', 'Known'),
]

C = [
    ('the append loop runs over the exit', 'class_loop.h', 'ap < limit && pc != halt', 'ap < limit', 'steps'),
    ('the pointer loop runs over the exit', 'class_loop.h',
     'if (stop && !stop->seg && stop->off-pc < n)', 'if (0)', 'steps'),
    ('the append loop takes a source from an empty cell', 'class_loop.h',
     'if (i >= ap || !mem[i].kind) break;\n                        src = mem+i;',
     'if (i >= ap) break;\n                        src = mem+i;', 'steps'),
    ('an append in a group gets the row of the next one', 'class_loop.h',
     'row->ap = ap;', 'row->ap = ap+1;', 'groups'),
    ('the pointer loop writes the row after the step', 'class_loop.h',
     'rows[i].pc.off = pc+i;\n            rows[i].ap = ap;', 'rows[i].pc.off = pc+i;\n            rows[i].ap = ap+(d->ap == 2);',
     'groups'),
    ('repeated copies: the rows start one too low', 'class_loop.h', 'rows[n+j].ap += j;', 'rows[n+j].ap += j-1;', 'groups'),
    ('the pointer loop stores in the reverse order', 'class_loop.h', 'cells[i] = *x;', 'cells[n-1-i] = *x;', 'groups'),
    ('a group counts the step that fails', 'class_loop.h', 'if (j >= s->cap || !cells[i].kind) break;',
     'if (j >= s->cap) break;', 'groups'),
    ('sums in one word: each is one too large', 'specialize.h', 'next = x + step;', 'next = x + step + 1;', 'groups'),
    ('sums in one word: a carry is lost', 'specialize.h', 'if (next < x) break;', '', 'groups'),
    ('repeated arithmetic: the first source stays', 'specialize.h', 'a += !d->op0_fp;', '', 'groups'),
    ('repeated arithmetic: the second source stays', 'specialize.h', 'b += d->source == 4;', '', 'groups'),
    ('the fast loop does not tell the pointer loop about the exit', 'cpu.c',
     'indirect_run(v,plan,budget-completed,stop,h,', 'indirect_run(v,plan,budget-completed,NULL,h,', 'groups'),
    ('a proof run does not ask for room for the offsets', 'proof.c', 'if (13*steps < q->rc_max-q->rc_min) return 0;', '', 'proof'),
    ('a proof run counts 12 range check units instead of 13', 'proof.c', 'if (13*steps <', 'if (12*steps <', 'proof'),
    ('a proof run forgets the unused cells of the output', 'proof.c', 'if (touched[2]) q->holes += output-touched[2];', '',
     'proof'),
    ('a proof run accepts a Blake2s step', 'proof.c', '!plan->valid || d->ext ||', '!plan->valid ||', 'proof'),
    ('padding repeats the first row', 'proof.c', 'trace[i] = trace[n];', 'trace[i] = trace[0];', 'proof'),
    ('padding without room for the end step', 'proof.c', 'while (q.steps <= n ||', 'while (q.steps < n ||', 'proof'),
    ('EC_OP in windows without the comparison with the opposite point', 'ec.c', 'if (!seen[b+low]) {', 'if (0) {', 'curve'),
    ('fresh EC_OP compares only at the bits that add', 'ec.c',
     'if (equal_x(&q.x, &p->x)) return 0;', '(void)0;', 'curve'),
    ('sparse EC_OP compares only at the bits that add', 'ec.c',
     'if (equal_x(&h, &u)) return 0;', '(void)0;', 'curve'),
    # One semantic fault, two mutually exclusive compilation paths.
    # Require a unique anchor in each even on a single-ISA runner.
    ('Blake2s: the last block is not marked', 'blake.c',
     ('ve = last ? ~iv[6] : iv[6]', 'if (last) d[2] = ~d[2];'),
     ('ve = iv[6]', '(void)last;'), 'blake'),
]


def replaced(text, old, new, where):
    if text.count(old) != 1:
        raise SystemExit(f'{where}: the text to replace occurs {text.count(old)} times, not once:\n{old}')
    return text.replace(old, new)


def broken(text, output):
    """The theorems that hold the lines of the errors."""
    names = [''] + [None] * len(text.splitlines())
    name = ''
    for n, line in enumerate(text.splitlines(), 1):
        found = re.match(r'(?:private )?(?:theorem|def) (\S+)', line)
        name = found[1] if found else name
        names[n] = name
    return {names[int(n)] for n in re.findall(r'\.lean:(\d+):\d+: error', output)}


def lean(tmp, env, module, text=None):
    source = tmp / f'formal/spec/{module}.lean'
    if text:
        source.write_text(text)
    return subprocess.run([os.environ.get('LEAN', 'lean'), '-DwarningAsError=true', '-o', tmp / f'formal/spec/{module}.olean',
                           f'formal/spec/{module}.lean'], cwd=tmp, env=env, capture_output=True, text=True)


def plant_lean(what, module, old, new, expected):
    with tempfile.TemporaryDirectory() as name:
        tmp = Path(name)
        shutil.copytree(BUILT / 'formal/spec', tmp / 'formal/spec')
        shutil.copy(ROOT / 'lean-toolchain', tmp)       # or elan takes, and fetches, its newest
        for f in (ROOT / 'formal/spec').glob('*.lean'):
            shutil.copy(f, tmp / 'formal/spec')
        env = dict(os.environ, LEAN_PATH=str(tmp))
        text = replaced((tmp / f'formal/spec/{module}.lean').read_text(), old, new, module)
        run = lean(tmp, env, module, text)
        if expected == 'Known':
            # The definition is wrong and its theorems may still hold. Published answers have to notice.
            for m in ['Blake', 'Block', 'Step']:
                built = lean(tmp, env, m)
                if built.returncode:
                    raise SystemExit(f'{what}: {m}.lean should still compile\n{built.stdout[-2000:]}')
            run = lean(tmp, env, 'Known')
            if run.returncode and 'did not evaluate to `true`' in run.stdout:
                return print(f'refused by the published answers: {what}', flush=True)
            raise SystemExit(f'NOT refused: {what}\n{run.stdout[-2000:]}')
        names = broken(text, run.stdout)
        if not run.returncode or expected not in names:
            raise SystemExit(f'NOT refused by {expected}: {what}\nbroken: {sorted(names)}\n{run.stdout[-2000:]}')
        print(f'refused by {expected}: {what}', flush=True)


def plant_c(what, file, old, new, part):
    with tempfile.TemporaryDirectory() as name:
        tmp = Path(name)
        for d in ['src', 'include', 'tools', 'formal/spec']:
            shutil.copytree(ROOT / d, tmp / d)
        shutil.copy(ROOT / 'Makefile', tmp)
        source = tmp / 'src' / file
        text = source.read_text()
        edits = [(old, new)] if isinstance(old, str) else zip(old, new, strict=True)
        for before, after in edits:
            text = replaced(text, before, after, file)
        source.write_text(text)
        subprocess.run(['make', '-j2', 'WARN=-w', 'build/libcvm.so'], cwd=tmp, check=True, stdout=subprocess.DEVNULL)
        run = subprocess.run(['python3', '-B', 'formal/spec/compare.py', part], cwd=tmp, capture_output=True, text=True,
                             env=dict(os.environ, ORACLE=str(ROOT / 'build/oracle')))
        if run.returncode != 1 or 'the definition and the C library differ' not in run.stderr:
            raise SystemExit(f'NOT refused by the comparison: {what}\n{run.stdout[-1000:]}{run.stderr[-1000:]}')
        print(f'refused by the comparison of {part}: {what}', flush=True)


def main():
    for entry in LEAN:
        plant_lean(*entry)
    for entry in C:
        plant_c(*entry)
    print(f'{len(LEAN) + len(C)} planted mistakes, all refused')


if __name__ == '__main__':
    main()
