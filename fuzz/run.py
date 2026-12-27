#!/usr/bin/env python3
"""Fuzz the C VM. Without arguments: build every target and run each for a
minute. See fuzz/README.md."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

HERE = Path(__file__).resolve().parent
BUILD = HERE.parent/'build'/'fuzz'
TARGETS = ['load', 'class', 'legacy', 'host', 'tree', 'field', 'dict', 'relocate', 'diff']
CLANG = os.environ.get('CLANG', 'clang')
LLVM = os.environ.get('LLVM', 'xcrun ' if sys.platform == 'darwin' else '')
LIMITS = ['-max_len=1200', '-timeout=20', '-rss_limit_mb=3000', '-malloc_limit_mb=2000000000']
# The load target asks for more memory than exists, which must be refused.
ENV = {**os.environ, 'ASAN_OPTIONS': 'allocator_may_return_null=1',
       'MSAN_OPTIONS': 'allocator_may_return_null=1',
       'UBSAN_OPTIONS': 'print_stacktrace=1'}


def has_fuzzer():
    """Apple's Clang comes without libFuzzer."""
    test = 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n){return !d && n;}'
    return not subprocess.run([CLANG, '-fsanitize=fuzzer', '-xc', '-', '-o', os.devnull],
                              input=test, text=True, capture_output=True).returncode


def build(mode, args):
    command = ['make', '-C', HERE, f'-j{args.jobs}', f'MODE={mode}', f'CLANG={CLANG}', *args.targets]
    command += ['WIDE=1'] * args.wide + ['SAN=memory'] * args.memory
    done = subprocess.run(command, text=True, capture_output=True)
    if done.returncode:
        sys.exit(done.stdout[-2000:] + done.stderr[-4000:])
    return BUILD/(mode + '-wide' * args.wide + '-memory' * args.memory)


def corpus(target):
    """The checked-in inputs, one line of hex each, and what fuzzing added."""
    folder = BUILD/'corpus'/target
    folder.mkdir(parents=True, exist_ok=True)
    for line in (HERE/'corpus'/f'{target}.txt').read_text().splitlines():
        data = bytes.fromhex(line.partition('#')[0])
        if data:
            (folder/hashlib.sha1(data).hexdigest()).write_bytes(data)
    return folder


def replay(binary, path, peer=True):
    env = ENV if peer else {**ENV, 'FUZZ_NO_PEER': '1'}
    return subprocess.run([binary, path], env=env, text=True, errors='replace',
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT)


def report(args, folder, target, path, kind):
    """Name a fault of the C VM in full. The other VM may be at fault if the C
    VM alone is content, so then only say that much."""
    data = path.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    again = replay(folder/target, path, peer=False)
    if target == 'diff' and not again.returncode:
        private = BUILD/'private'
        private.mkdir(exist_ok=True)
        path.rename(private/digest)
        print(f'diff: the peer failed or the two VMs differ ({kind}). SHA-256 of the input: {digest}')
        print('The input is in build/fuzz/private. Do not publish it before the cause is known.')
        return
    saved = BUILD/'found'/f'{target}-{digest[:16]}'
    path.rename(saved)
    print(f'{target}: the C VM failed.\n{again.stdout[-6000:]}')
    flags = ' --wide' * args.wide + ' --memory' * args.memory
    print(f'Repeat it with: python3 fuzz/run.py{flags} --input {saved.name} {target}')
    if len(data) < 2000:
        print(f'or, without the file: --input {data.hex()}')


def fuzz(args):
    folder = build('fuzz', args)
    for name in ('found', 'new', 'logs'):
        shutil.rmtree(BUILD/name, ignore_errors=True)
        (BUILD/name).mkdir(parents=True)
    running = []
    for target in args.targets:
        inputs = corpus(target)
        for seed in range(args.seed, args.seed+args.workers):
            log = open(BUILD/'logs'/f'{target}-{seed}', 'w+', errors='replace')
            command = [folder/target, inputs, *LIMITS, f'-seed={seed}', f'-max_total_time={args.seconds}',
                       f'-reload={int(args.share)}', f'-artifact_prefix={BUILD}/new/{target}.{seed}.']
            running.append((target, log, subprocess.Popen(command, env=ENV, stdout=log, stderr=log)))
    start, ends = time.time(), {}
    while len(ends) < len(running):
        time.sleep(0.5)
        for i, (_, _, process) in enumerate(running):
            if process.poll() is not None:
                ends.setdefault(i, time.time()-start)
    failed = 0
    for i, (target, log, process) in enumerate(running):
        failed += process.returncode != 0
        log.seek(0)
        rows = re.findall(r'^#(\d+)\s+\w+\s+cov: (\d+) ft: \d+ corp: (\d+)', log.read(), re.M)
        runs, edges, kept = rows[-1] if rows else '000'
        print(f'{target}: {runs} inputs, {edges} edges reached, {kept} inputs kept, '
              f'{"failed" if process.returncode else "passed"} after {ends[i]:.0f} s')
    for path in sorted((BUILD/'new').iterdir()):
        target, _, kind = path.name.split('.', 2)
        if not kind.startswith('slow-unit'):
            report(args, folder, target, path, kind.split('-')[0])
    return failed != 0


def random_inputs(args):
    print('This Clang has no libFuzzer. Running random inputs without coverage or ASan.')
    folder = build('replay', args)
    failed = 0
    for target in args.targets:
        seeds = sorted(corpus(target).iterdir())
        done = [subprocess.run([folder/target, *more], env=ENV).returncode
                for more in (seeds, ['-r', str(20*args.seconds)])]
        print(f'{target}: {"failed" if any(done) else "passed"}')
        failed |= any(done)
    return failed


def one_input(args):
    folder = build('fuzz' if has_fuzzer() else 'replay', args)
    path = BUILD/'input'
    for file in (Path(args.input), BUILD/'found'/args.input, BUILD/'private'/args.input):
        if len(args.input) < 200 and file.is_file():
            path = file
            break
    else:
        path.write_bytes(bytes.fromhex(args.input))
    failed = 0
    for target in args.targets:
        done = replay(folder/target, path)
        print(f'{done.stdout}{target}: {"failed" if done.returncode else "passed"}')
        failed |= done.returncode != 0
    return failed


def minimise(args):
    folder = build('fuzz', args)
    for target in args.targets:
        old = corpus(target)
        new = BUILD/'corpus'/f'{target}.min'
        shutil.rmtree(new, ignore_errors=True)
        new.mkdir()
        done = subprocess.run([folder/target, '-merge=1', *LIMITS, new, old], env=ENV, capture_output=True)
        if done.returncode or not any(new.iterdir()):
            sys.exit(f'{target}: the merge failed')
        print(f'{target}: {len(list(old.iterdir()))} inputs, {len(list(new.iterdir()))} after the merge')
        shutil.rmtree(old)
        new.rename(old)
    return 0


def coverage(args):
    """Markdown: how much of src/ each target reaches."""
    folder = build('cover', args)
    rows = [(t, 'its corpus', sorted(corpus(t).iterdir()), {}) for t in args.targets]
    if 'diff' in args.targets:
        rows += [('diff', '2000 generated programs, no guidance', ['-r', '2000'], {}),
                 ('diff', '2000 programs of random words', ['-r', '2000'], {'FUZZ_RANDOM_WORDS': '1'})]
    print('| Target | Inputs | Lines of src/ | Branches | Steps per program |\n|---|---|--:|--:|--:|')
    data = BUILD/'coverage'
    for target, name, inputs, extra in rows:
        env = {**ENV, **extra, 'LLVM_PROFILE_FILE': f'{data}.raw', 'FUZZ_STATS': '1', 'FUZZ_NO_PEER': '1'}
        done = subprocess.run([folder/target, *inputs], env=env, text=True, capture_output=True)
        if done.returncode:
            sys.exit(f'{target}: failed on {name}')
        subprocess.run([*f'{LLVM}llvm-profdata'.split(), 'merge', f'{data}.raw', '-o', data], check=True)
        out = subprocess.run([*f'{LLVM}llvm-cov'.split(), 'export', '-summary-only', folder/target,
                              f'-instr-profile={data}', HERE.parent/'src'],
                             check=True, text=True, capture_output=True).stdout
        total = json.loads(out)['data'][0]['totals']
        steps = re.search(r'([\d.]+) each', done.stdout)
        print(f'| {target} | {name} | {total["lines"]["percent"]:.1f}% | '
              f'{total["branches"]["percent"]:.1f}% | {steps[1] if steps else ""} |')
    return 0


def kinds(args):
    """Which hints ran alike on both VMs, in the corpus and in random programs."""
    folder = build('replay', args)
    count = {}
    for inputs in (sorted(corpus('diff').iterdir()), ['-r', '3000']):
        done = subprocess.run([folder/'diff', *inputs], env={**ENV, 'FUZZ_STATS': '1'}, text=True,
                              capture_output=True)
        if done.returncode:
            # Say no more here: the fault may be in the other VM.
            sys.exit('diff: failed on a stored or random program. Run: python3 fuzz/run.py diff')
        for name, n in re.findall(r'^hint (\w+): (\d+)$', done.stdout, re.M):
            count[name] = count.get(name, 0) + int(n)
    print('| Hint | Times run on both VMs |\n|---|--:|')
    for name, n in count.items():
        print(f'| {name} | {n} |')
    never = [name for name, n in count.items() if not n]
    if never or not count:
        print(f'never compared: {", ".join(never) or "every hint"}. Teach fuzz/program.c to use it.')
    return bool(never or not count)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('targets', nargs='*', metavar='TARGET', help=', '.join(TARGETS))
    parser.add_argument('--seconds', type=int, default=60, help='time for each target')
    parser.add_argument('--workers', type=int, default=1, help='processes for each target')
    parser.add_argument('--seed', type=int, default=1, help='of the first worker')
    parser.add_argument('--share', action='store_true', help='workers read what the others find')
    parser.add_argument('--jobs', type=int, default=2, help='of make')
    parser.add_argument('--wide', action='store_true', help='build with CVM_USE_INT128')
    parser.add_argument('--memory', action='store_true', help='look for uninitialised reads instead')
    parser.add_argument('--input', metavar='FILE|HEX', help='run one input')
    parser.add_argument('--minimise', action='store_true', help='drop inputs that reach nothing new')
    parser.add_argument('--kinds', action='store_true', help='print how often diff compares each hint')
    parser.add_argument('--coverage', action='store_true', help='print what the corpus reaches')
    args = parser.parse_args()
    unknown = set(args.targets) - set(TARGETS)
    if unknown:
        parser.error(f'no target {", ".join(sorted(unknown))}. Choose from {", ".join(TARGETS)}.')
    if args.memory and 'diff' in args.targets:
        parser.error('the diff target contains Rust code, which --memory cannot check')
    if not args.targets:
        args.targets = TARGETS[:-1] if args.memory else TARGETS
    if args.input:
        return one_input(args)
    if args.kinds:
        args.targets = ['diff']
        return kinds(args)
    if args.minimise:
        return minimise(args)
    if args.coverage:
        return coverage(args)
    return fuzz(args) if has_fuzzer() else random_inputs(args)


if __name__ == '__main__':
    sys.exit(main())
