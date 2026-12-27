"""Paths through a Quint model, for loop.py and reuse.py to replay on the C library."""
import json
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

from calls import decode

QUINT = os.environ.get('QUINT', 'quint')


def record(args, status=0):
    """Run quint and return {name: states} of the paths that it wrote."""
    with TemporaryDirectory() as tmp:
        command = [QUINT, *args, '--backend=typescript']
        name = '{test}' if args[0] == 'test' else '{seq}'
        done = subprocess.run([*command, f'--out-itf={tmp}/{name}.json'], capture_output=True, text=True)
        if done.returncode != status:
            raise SystemExit(f'{command} gave {done.returncode}, not {status}\n{done.stdout}{done.stderr}')
        return {p.stem: json.loads(p.read_text(), object_hook=decode)['states']
                for p in sorted(Path(tmp).glob('*.json'))}


def model(name):
    """The file, and the weakened variants it declares."""
    path = Path(__file__).with_name(name)
    return str(path), re.findall(r'^  action (weak\w+) = start', path.read_text(), re.M)


def tests(name):
    """All tests: those of the sound model, and one for each weakened variant."""
    path, weak = model(name)
    paths = record(['test', path])
    broken = {w: paths.pop(w + 'Test', None) for w in weak}
    if not weak or not all(broken.values()) or not paths or any(t.startswith('weak') for t in paths):
        raise SystemExit(f'{name}: a weakened variant without its test, or the reverse')
    return paths, broken


def samples(name, count, steps, seed):
    paths = record(['run', model(name)[0], '--invariant=inv', f'--seed={seed}', f'--max-samples={count}',
                    f'--n-traces={count}', f'--max-steps={steps}', '--verbosity=1'])
    if len(paths) != count:
        raise SystemExit(f'{name}: {len(paths)} paths instead of {count}')
    return paths


def search(name, steps, seed):
    """Random paths must find the mistake of each weakened variant by themselves."""
    path, weak = model(name)
    found = {}
    for w in weak:
        out = record(['run', path, f'--init={w}', '--invariant=inv', f'--seed={seed}', '--max-samples=20000',
                      f'--max-steps={steps}', '--verbosity=1'], status=1)
        found[w], = out.values()
    return found
