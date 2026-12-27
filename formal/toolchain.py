"""The proof tools and their versions. Everything that runs a proof reads them here.

  python3 formal/toolchain.py install [NAME...]   fetch the pinned releases into build/tools
  python3 formal/toolchain.py need NAME...        fail with an explanation if one is missing

`install` checks the SHA-256 of each archive before it is opened. The archives
are for Linux x86-64, which is what CI runs. On another system install the same
versions yourself and set LEAN, QUINT, CBMC, VERIFAST or Z3 to the program.
"""
import argparse
import hashlib
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import time
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[1]
DEST = ROOT / 'build' / 'tools'
GITHUB = 'https://github.com/'
LEAN = (ROOT / 'lean-toolchain').read_text().strip().split(':v')[-1]
# name: version, archive, SHA-256, program inside the archive, arguments that print the version
TOOLS = {
    'lean': (LEAN,
             GITHUB + f'leanprover/lean4/releases/download/v{LEAN}/lean-{LEAN}-linux.tar.zst',
             'a59c1fcdcc22ba3bdbf91052124a1bb4eb3918ab51974fda306a504c25b3695e',
             f'lean-{LEAN}-linux/bin/lean', ['--version']),
    'quint': ('0.35.1',
              GITHUB + 'quint-co/quint/releases/download/v0.35.1/quint-linux-amd64',
              'f0fd6a0ce630fe581efb36af075d61a33a1d7070645deaca733d94b7860a6ec5',
              'quint-linux-amd64', ['--version']),
    'cbmc': ('6.11.0',
             GITHUB + 'diffblue/cbmc/releases/download/cbmc-6.11.0/ubuntu-24.04-cbmc-6.11.0-Linux.deb',
             'b3721aa541038384d7801ea3aeabbcddc3e8845ac8f1cbff637cf8dec7481ac8',
             'usr/bin/cbmc', ['--version']),
    'verifast': ('26.10',
                 GITHUB + 'verifast/verifast/releases/download/26.10/verifast-26.10-linux.tar.gz',
                 '5ad2a65997457fd5996a27f93107ef7e52c90c0d12b63b6e67f7acbc73e90efd',
                 'verifast-26.10/bin/verifast', []),
    'z3': ('5.5.0',
           GITHUB + 'Z3Prover/z3/releases/download/z3-5.5.0/'
           'z3_solver-5.5.0.0-py3-none-manylinux_2_27_x86_64.whl',
           'fd14a8733748c4e5a6f8aa458ab592753436c97ee0900a17bcfd6f618bc7d060',
           'z3_solver-5.5.0.0.data/data/bin/z3', ['--version']),
    # Quint starts these two itself. It looks for them below its home folder,
    # and would fetch them unchecked if they were not there.
    'apalache': ('0.62.4',
                 GITHUB + 'apalache-mc/apalache/releases/download/v0.62.4/apalache.tgz',
                 '8ac8488422c30d552735bae11b92a2d014d8e02e8608702acc08f9a2d8a9abb2',
                 'apalache/bin/apalache-mc', None),
    'evaluator': ('0.8.0',
                  GITHUB + 'quint-co/quint/releases/download/evaluator/v0.8.0/'
                  'quint_evaluator-x86_64-unknown-linux-gnu.tar.gz',
                  '774020b648a887f511d040fd564a8223c62a996b80f8dc50ea24d8630235be51',
                  'quint_evaluator', None),
}
QUINT_HOME = DEST / 'home' / '.quint'
OWNED = {'apalache': QUINT_HOME / 'apalache-dist-0.62.4', 'evaluator': QUINT_HOME / 'rust-evaluator-v0.8.0'}


def folder(name):
    return OWNED.get(name) or DEST / f'{name}-{TOOLS[name][0]}'


def fetch(name, url, digest):
    part = DEST / (name + '.part')
    # A shared CI machine is now and then refused a file that others get.
    for wait in (15, 60, 120, None):
        seen = hashlib.sha256()
        try:
            with urllib.request.urlopen(url, timeout=60) as src, part.open('wb') as out:
                while block := src.read(1 << 20):
                    seen.update(block)
                    out.write(block)
            break
        except OSError as error:        # also HTTP errors
            if wait is None:
                raise SystemExit(f'{url}\n{error}') from error
            print(f'{name}: {error}. Trying again in {wait} s.', flush=True)
            time.sleep(wait)
    if seen.hexdigest() != digest:
        part.unlink()
        raise SystemExit(f'{url}\nexpected SHA-256 {digest}\nreceived         {seen.hexdigest()}')
    return part


def install(name):
    version, url, digest, program, _ = TOOLS[name]
    if name != 'apalache' and (platform.system(), platform.machine()) != ('Linux', 'x86_64'):
        where = OWNED[name] if name in OWNED else f'and set {name.upper()} to the program'
        raise SystemExit(f'{name}: only the Linux x86-64 release is pinned. Install version {version} '
                         f'yourself {"in " if name in OWNED else ""}{where}.')
    target = folder(name)
    program = target / program
    # A complete unpacking ends with the rename below.
    if not program.is_file():
        DEST.mkdir(parents=True, exist_ok=True)
        archive = fetch(name, url, digest)
        fresh = DEST / (name + '.new')
        shutil.rmtree(fresh, ignore_errors=True)
        fresh.mkdir()
        if url.endswith('.whl'):
            with zipfile.ZipFile(archive) as z:
                z.extractall(fresh)
        elif url.endswith('.deb'):
            subprocess.run(['dpkg-deb', '-x', archive, fresh], check=True)
        elif '.t' in url.rsplit('/', 1)[1]:
            subprocess.run(['tar', '-xf', archive, '-C', fresh], check=True)
        else:
            shutil.copy(archive, fresh / program.name)
        archive.unlink()
        if not (fresh / program.relative_to(target)).is_file():
            raise SystemExit(f'{name}: no {program.relative_to(target)} in {url}')
        shutil.rmtree(target, ignore_errors=True)
        target.parent.mkdir(parents=True, exist_ok=True)
        fresh.rename(target)
        program.chmod(0o755)
    if name not in OWNED:
        # Start each program from its own folder, where it finds its libraries.
        start = DEST / 'bin' / name
        start.parent.mkdir(exist_ok=True)
        start.write_text(f'#!/bin/sh\nexec "{program}" "$@"\n')
        start.chmod(0o755)
    print(f'{name} {version}: {program.relative_to(ROOT)}', flush=True)


def need(name):
    version, _, _, program, ask = TOOLS[name]
    how = (f'`make proof-tools TOOLS={name}` fetches it on Linux x86-64. Elsewhere install '
           f'{name} {version} and set {name.upper()} to the program.')
    if name in OWNED and not (folder(name) / program).is_file():
        raise SystemExit(f'{name} {version} not found. `make proof-tools TOOLS={name}` fetches it.')
    if name == 'evaluator':
        return
    if name == 'apalache':
        java = shutil.which('java')
        if not java or subprocess.run([java, '-version'], capture_output=True).returncode:
            raise SystemExit('java not found. Apalache needs a Java runtime, version 21 is tested.')
        return
    command = os.environ.get(name.upper()) or name
    if not shutil.which(command):
        raise SystemExit(f'{command} not found. {how}')
    run = subprocess.run([command, *ask], capture_output=True, text=True)
    if not re.search(rf'(?<![\d.]){re.escape(version)}(?![\w.-])', run.stdout + run.stderr):
        first = (run.stdout + run.stderr).strip().split('\n')[0]
        raise SystemExit(f'{command} is not {name} {version}, it says {first!r}. {how}')


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('action', choices=['install', 'need'])
    p.add_argument('names', nargs='*', metavar='NAME', help=', '.join(TOOLS))
    args = p.parse_args()
    unknown = set(args.names) - set(TOOLS)
    if unknown:
        p.error(f'unknown tool {", ".join(sorted(unknown))}: choose from {", ".join(TOOLS)}')
    for name in args.names or TOOLS:
        (install if args.action == 'install' else need)(name)


if __name__ == '__main__':
    main()
