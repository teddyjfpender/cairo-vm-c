"""Replay a C build against #232's per-block journals and state roots.

The reference evidence is checked after execution. No Rust process is
required. Use identical trusted inputs and compiler flags on both sides.
"""
import argparse
from contextlib import closing
import gc
from hashlib import sha256
import json
from pathlib import Path
import os
import statistics
import subprocess
import sys


def artifacts(engine):
    build = engine / "build"
    files = ["libcvm.so", "window-clock.so", "window-meter.so", "routes.so"]
    return dict(flags=(build / ".flags").read_text().splitlines(),
                sha256={name: sha256((build / name).read_bytes()).hexdigest() for name in files})


def preflight(args):
    """Run outside the clocks. Refuse different flags or a partial witness."""
    paths = (args.baseline, args.engine)
    builds = [artifacts(engine) for engine in paths]
    if (len(builds[0]["flags"]) != 4 or builds[0]["flags"] != builds[1]["flags"]):
        raise ValueError("expected identical compiler, preprocessor, optimization and warning flags")
    tests = Path(__file__).resolve().parents[1] / 'tests'
    sys.path.insert(0, str(tests))
    from live_lean import CORPUS
    frames, images, steps, digest = CORPUS["window"]
    expected = f"{frames} frames, {images} images, {steps} steps, sha256 {digest}"
    for engine in paths:
        for trace in ([], ["--trace-fast"]):
            cmd = [sys.executable, "-IB", engine / "tests/live_cpu.py",
                   "--fixtures", args.fixtures, "--constants", args.constants,
                   "--compare", args.checked_witness, *trace]
            result = subprocess.check_output(cmd, text=True)
            if result.splitlines() != [expected]:
                raise ValueError(f"{engine}: incomplete or unexpected CPU replay: {result[-300:]}")
            print(engine, "traced" if trace else "untraced", expected, file=sys.stderr, flush=True)
    if builds != [artifacts(engine) for engine in paths]:
        raise ValueError("build changed during replay")
    return builds


def compare(args):
    """Alternate two persistent workers so their loaded libcvms cannot collide."""
    cmd = [sys.executable, '-B', __file__, str(args.fixtures), str(args.constants),
           '--worker', '--samples', str(args.samples)]
    if args.oracle:
        cmd.extend(['--oracle', str(args.oracle)])
    if args.native_clock:
        cmd.append('--native-clock')
    builds = preflight(args) if args.checked_witness else None
    workers = []
    times = []
    try:
        for path in (args.baseline, args.engine):
            workers.append(subprocess.Popen(cmd + ['--engine', str(path)],
                                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))
        for sample in range(args.samples):
            row = [0, 0]
            for i in (sample % 2, 1 - sample % 2):
                child = workers[i]
                child.stdin.write('next\n')
                child.stdin.flush()
                line = child.stdout.readline()
                if not line:
                    raise RuntimeError(f'worker {i} exited with status {child.wait()} at sample {sample}')
                result = json.loads(line)
                if (result['sample'] != sample or result['roots'] != bool(args.oracle and not sample)
                        or result['native_clock'] != args.native_clock or result['ns'] <= 0):
                    raise ValueError('mismatched worker response')
                row[i] = result['ns']
            times.append(row)
            print(json.dumps(dict(sample=sample, baseline_ns=row[0], candidate_ns=row[1],
                                  roots=result['roots'], native_clock=args.native_clock)), flush=True)
        for child in workers:
            if child.wait() != 0:
                raise ValueError('worker failure')
    finally:
        for child in workers:
            if child.poll() is None:
                child.terminate()
            child.wait()
    if builds:
        if builds != [artifacts(engine) for engine in (args.baseline, args.engine)]:
            raise ValueError('build changed during timing')
        print(json.dumps(dict(baseline=builds[0], candidate=builds[1])), file=sys.stderr)
    print(json.dumps(dict(paired_median=statistics.median(a/b for a,b in times),
                          faster=sum(a > b for a,b in times), samples=len(times))))


def main():
    home = Path(__file__).resolve().parents[1]
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('fixtures', type=Path)
    p.add_argument('constants', type=Path)
    p.add_argument('--oracle', type=Path, help='CVM-216 tools/oracle, for root verification')
    p.add_argument('--engine', type=Path, default=home, help='built cairo-vm-c checkout')
    p.add_argument('--samples', type=int, default=1)
    p.add_argument('--baseline', type=Path, help='compare against a second trusted build')
    p.add_argument('--cpu', type=int, help='pin the process and both workers to one Linux CPU')
    p.add_argument('--native-clock', action='store_true',
                   help='use the optional C frame and callback clock in both builds')
    p.add_argument('--checked-witness', type=Path,
                   help='require matched flags and both fast modes against the sealed window before timing')
    p.add_argument('--worker', action='store_true', help=argparse.SUPPRESS)
    args = p.parse_args()
    if args.checked_witness and (not args.baseline or not args.native_clock or not args.oracle):
        p.error('--checked-witness requires --baseline, --native-clock and --oracle')
    if args.samples <= 0:
        p.error('expected a positive sample count')
    if args.cpu is not None:
        os.sched_setaffinity(0, {args.cpu})
    if args.baseline:
        return compare(args)
    sys.path.insert(0, str(args.engine.resolve() / 'bench/contracts'))
    from window import Window, archive, check, window_roots
    ref = json.loads((home / 'bench/perseverance/results/window.json').read_bytes())
    with closing(Window(args.fixtures, args.constants, True)) as vm:
        if args.native_clock:
            from window import NativeClock
            vm.native_clock = NativeClock()
        for sample in range(args.samples):
            if args.worker and input() != 'next':
                raise ValueError('unexpected worker command')
            auth = window_roots.Roots(args.oracle, args.fixtures, vm) if args.oracle and not sample else None
            total = 0
            for result, block in zip(vm.sweep(), ref['blocks'], strict=True):
                h, steps, count, ns, logs, cache = result
                ev = block['evidence']
                delta = [window_roots.diff(**d) for d in vm.deltas]
                digest = sha256(archive.encode([logs, delta])).hexdigest()
                check((h, steps, count, len(logs), digest, cache) ==
                      tuple(ev[k] for k in ('block', 'steps', 'frames', 'transactions',
                                            'journal_sha256', 'c_cache')), (h, 'different execution'))
                if auth:
                    roots = auth.block(vm.modern[f'{h}.json'], vm.deltas, vm.state[1, h-10])
                    check(json.loads(json.dumps(roots)) == block['roots'], (h, 'different roots'))
                total += ns
            check(vm.totals == ref['totals'] and vm.visible == ref['visible_call_resources']
                  and sha256(archive.encode(vm.priced)).hexdigest() == ref['prepayment']['sha256'],
                  'coverage or gas mismatch')
            # Drop the authentication tree and callback cycles before parking
            # this worker while its peer executes. Outside the timed region.
            verified = bool(auth)
            del auth
            gc.collect()
            print(json.dumps(dict(sample=sample, ns=total, roots=verified, totals=vm.totals,
                                  native_clock=args.native_clock)),
                  flush=True)


if __name__ == '__main__':
    main()
