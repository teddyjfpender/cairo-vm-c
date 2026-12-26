"""Callgrind Ir estimate for untraced C runs. Use non-LTO drivers."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
import compare


def measure(valgrind, count, kind, engine):
    binary = compare.ROOT / 'build' / ('real' if kind == 'recur' else 'speed')
    state = compare.expected(kind, count)
    with tempfile.TemporaryDirectory() as tmp:
        output = Path(tmp)/'callgrind.out'
        result = subprocess.run([valgrind, '--quiet', '--tool=callgrind',
                                 '--collect-atstart=no', '--toggle-collect=cvm_run',
                                 '--callgrind-out-file='+str(output),
                                 binary, kind, str(count), engine], check=True,
                                cwd=compare.ROOT, stdout=subprocess.PIPE)
        if tuple(map(int, result.stdout.split()[1:])) != state:
            raise ValueError('C result differs from independent recurrence model')
        header = output.read_text().split('\nob=')[0]
        match = re.search(r'^events: Ir\nsummary: (\d+)$', header, re.M)
        if not match or int(match[1]) <= count:
            raise ValueError('Missing instruction count. Rebuild without LTO.')
        ir = int(match[1])
        return dict(steps=count, ir=ir, ir_per_step=ir/count)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--valgrind', default='valgrind')
    parser.add_argument('--json', type=Path)
    args = parser.parse_args()
    results = {}
    for kind in compare.KINDS:
        results[kind] = {}
        for engine in ('ref', 'fast', 'aot'):
            row = measure(args.valgrind, 65004 if kind == 'recur' else 65000, kind, engine)
            results[kind][engine] = row
            print(f"{kind:<6} {engine:<4} {row['ir_per_step']:8.2f} Ir/step", flush=True)
    if args.json:
        args.json.write_text(json.dumps(results, indent=2) + '\n')


if __name__ == '__main__':
    main()
