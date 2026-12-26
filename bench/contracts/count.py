"""Callgrind Ir for the same five archived entries at three execution boundaries."""
import argparse
import ctypes
from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from frames import Frame, ROOT, check, vm, workloads
import native as host
from native import Native, free_table, new_table


SYMBOL = {'assigned': 'cvm_run', 'deduction': 'cvm_run', 'entry': 'cvm_frame'}


def digest(data):
    return sha256(json.dumps(data, sort_keys=True, separators=(',', ':')).encode()).hexdigest()


def observed(v, n):
    return [[vm.read(v, vm.Addr(s, i)).export() for i in range(vm.size(v, s))]
            for s in range(1, n)]


def prepare(fixtures):
    for name, casm, call, storage, _ in workloads(fixtures):
        frame = Frame(casm, call, storage).run()
        yield dict(name=name, casm=casm, call=call, storage=list(storage.items()),
                   steps=frame.steps, end=frame.rows[-1], data=frame.data,
                   preload=frame.preload, memory=digest(frame.data))


def worker(mode):
    # The probe links to the same loaded library as vm. Do not instrument
    # any of the setup, including building the public Pedersen table.
    probe = ctypes.CDLL(str(ROOT/'build/count.so'))
    for module, name, wrapper in ((vm, 'execute', probe.measure_run),
                                  (host, 'run_frame', probe.measure_frame)):
        f = getattr(module, name)
        wrapper.argtypes, wrapper.restype = f.argtypes, f.restype
        setattr(module, name, wrapper)
    table = new_table() if mode == 'entry' else None
    if mode == 'entry':
        check(table, 'table')
    try:
        for row in json.load(sys.stdin):
            casm, call, state = row['casm'], row['call'], dict(row['storage'])
            frame = Frame(casm, call, state)
            if mode == 'entry':
                native = Native(casm, call, state, frame, table)
                try:
                    steps = native.run()
                    end = vm.regs(native.v).row()
                    data = observed(native.v, len(row['data'])+1)
                    check(all(vm.size(native.v, i) == 0 for i in range(len(data)+1, 66)),
                          'unexpected segment')
                finally:
                    native.close()
            else:
                frame.steps = row['steps']
                assigned = mode == 'assigned'
                frame.preload = row['data' if assigned else 'preload']
                result = vm.run(frame.scenario(), fast=True, trace_enabled=False, assigned=assigned)
                check(not result['error'], result['error'])
                end, = result['registers']
                steps = result['done']
                data = result['memory'][1:]
            check((steps, end, digest(data)) == (row['steps'], row['end'], row['memory']),
                  (mode, row['name'], 'wrong result'))
    finally:
        if table:
            free_table(table)


def measure(valgrind, rows, mode):
    with tempfile.TemporaryDirectory() as tmp:
        output = Path(tmp)/'callgrind.out'
        cmd = [valgrind, '--quiet', '--tool=callgrind', '--instr-atstart=no',
               '--callgrind-out-file='+str(output),
               sys.executable, '-B', str(Path(__file__).resolve()), '--worker', mode]
        subprocess.run(cmd, input=json.dumps(rows).encode(), check=True)
        # STOP_INSTRUMENTATION resets the current summary. The file's
        # totals line retains the sum of all five measured intervals.
        profile = output.read_text()
        check('\nevents: Ir\n' in profile, 'unexpected Callgrind event list')
        m = re.search(r'^totals: (\d+)$', profile, re.M)
        steps = sum(row['steps'] for row in rows)
        check(m and int(m[1]) > steps, 'no Ir count, check the Callgrind probe')
        ir = int(m[1])
        return dict(symbol=SYMBOL[mode], ir=ir, steps=steps, ir_per_step=ir/steps)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('fixtures', type=Path, nargs='?')
    p.add_argument('--valgrind', default='valgrind')
    p.add_argument('--json', type=Path)
    p.add_argument('--worker', choices=SYMBOL, help=argparse.SUPPRESS)
    args = p.parse_args()
    if args.worker:
        return worker(args.worker)
    if not args.fixtures:
        p.error('pass the mainnet fixture directory')
    rows = list(prepare(args.fixtures))
    report = dict(steps_by_frame={row['name']: row['steps'] for row in rows},
                  library_sha256=sha256((ROOT/'build/libcvm.so').read_bytes()).hexdigest(),
                  probe_sha256=sha256((ROOT/'build/count.so').read_bytes()).hexdigest(),
                  valgrind=subprocess.check_output([args.valgrind, '--version'], text=True).strip())
    for mode in SYMBOL:
        report[mode] = measure(args.valgrind, rows, mode)
        print(mode, report[mode], flush=True)
    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
