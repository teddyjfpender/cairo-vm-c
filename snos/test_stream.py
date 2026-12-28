"""Check streamed capture against the same pinned archive as test_snapshot.

No archive preparation, plan discovery, reference execution or comparisons
are timed. Wall time includes the child and both pipes. CPU includes all
child threads and teardown. Only aggregate measurements leave the test.
The child contracts subroots are derived by the separate C witness driver.
Archived state commitments and RPC traces are checked independently.
"""
from hashlib import sha256
import json
import os
from pathlib import Path
from resource import RUSAGE_CHILDREN, getrusage
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory, TemporaryFile
from time import perf_counter_ns

from test_mainnet import load
from test_snapshot import (HEIGHT, Failure, check_witness, child_roots, encode, planned_lines,
                           require, rpc_batches, snapshot_lines, write_snapshot)
from trace_check import trace_digest


def serialized_calls(reports):
    """Use trace_check's encoding on the calls actually emitted by the CLI."""
    digest = sha256()

    def word(value):
        digest.update(int(value, 16).to_bytes(32, 'little'))

    def number(n):
        digest.update(n.to_bytes(8, 'little'))

    for report in reports:
        for receipt in report['receipts']:
            word(receipt['hash'])
            depths = []
            for call in receipt['calls']:
                parent = call['parent']
                depths.append(0 if parent is None else depths[parent]+1)
                if receipt['reverted'] and call['phase'] == 5:
                    continue  # The RPC omitted this execution subtree.
                for n in (call['phase'], depths[-1], call['kind'], call['delegate']):
                    number(n)
                for field in ('caller', 'contract', 'selector', 'class_hash'):
                    word(call[field])
                for field in ('calldata', 'result'):
                    number(len(call[field]))
                    for v in call[field]:
                        word(v)
    return digest.hexdigest()


def validate(modern, data):
    reports = [json.loads(line) for line in data.splitlines()]
    require(len(reports) == 100, 'wrong number of captures')
    for h, report in enumerate(reports, HEIGHT):
        item = modern[f'{h}.json']
        block, update = item['block'], item['update']
        require(report['height'] == h and report['format'] == 'snos-capture-v1' and
                report['verified'] is True and report['pie'] is False and
                all(int(report[k], 16) == int(block[k], 16)
                    for k in ('block_hash', 'parent_hash', 'new_root')) and
                int(report['old_root'], 16) == int(update['old_root'], 16),
                'wrong block binding in stream')
        check_witness(report, block, update['state_diff'])
    fields = ('transactions', 'calls', 'accesses', 'reads', 'writes')
    require(tuple(sum(r[k] for r in reports) for k in fields) == (374, 3837, 20146, 12139, 2104),
            'stream coverage changed')
    require(sum(len(tx['events']) for r in reports for tx in r['receipts']) == 1525,
            'event coverage changed')
    require(serialized_calls(reports) == trace_digest(modern), 'serialized calls differ from RPC')


def measure(cmd, stream, parent_bytes, trial, workers):
    before = getrusage(RUSAGE_CHILDREN)
    start = perf_counter_ns()
    result = subprocess.run(cmd, input=stream, capture_output=True, env=dict(os.environ, SNOS_STATS='1'))
    wall = (perf_counter_ns() - start) / 1e6
    after = getrusage(RUSAGE_CHILDREN)
    cpu = 1e3 * (after.ru_utime + after.ru_stime - before.ru_utime - before.ru_stime)
    require(result.returncode == 0, 'stream failed')
    compressed = '--witness-zstd' in cmd
    data = result.stdout
    if compressed:
        decoded = subprocess.run(['zstd', '-dc'], input=data, capture_output=True)
        require(decoded.returncode == 0, 'compressed capture is invalid')
        data = decoded.stdout
    require(data.endswith(b'\n'), 'incomplete stream')
    stats = [json.loads(line) for line in result.stderr.splitlines()]
    require([s['parent_bytes'] for s in stats] == [parent_bytes] + [0]*99,
            'expected one snapshot import')
    require(sum(s['json_bytes'] for s in stats) == len(data) and
            sum(s['written_bytes'] for s in stats) == len(result.stdout), 'wrong byte counts')
    warm = [s['elapsed_ms'] for s in stats[1:]]
    mode = 'packed' if '--packed' in cmd else 'index' if '--indexed' in cmd else 'full'
    expected = {'packed': 378, 'index': 376, 'full': 0}[mode]
    require(stats[0]['range_reads'] == expected and all(
            not s['range_reads'] and not s['index_bytes'] for s in stats[1:]), 'range reuse failed')
    print(f'trial={trial} mode={mode} compressed={int(compressed)} workers={workers} wall_ms={wall:.3f} cpu_ms={cpu:.3f}',
          f'input_bytes={len(stream)} output_bytes={len(result.stdout)}',
          f"parent_bytes={parent_bytes} peak_kib={max(s['peak_kib'] for s in stats)}",
          f"first_ms={stats[0]['elapsed_ms']:.3f} warm_median_ms={median(warm):.3f}",
          f'warm_p95_ms={sorted(warm)[94]:.3f}',
          *(f'{k}={sum(s[k] for s in stats):.3f}' for k in
            ('batch_ms', 'parent_read_ms', 'open_ms', 'prepare_ms', 'emit_ms')), flush=True)
    return data


def run(driver, binary, folder, work):
    rounds = int(os.getenv('SNOS_STREAM_ROUNDS', '1'))
    require(1 <= rounds <= 100, 'SNOS_STREAM_ROUNDS must be in [1, 100]')
    parent, batch = work / 'parent.ndjson', work / 'batch.json'
    with TemporaryFile('w+b', dir=work) as archive:
        digest = write_snapshot(parent, snapshot_lines(folder, archive))
        children = child_roots(driver, archive, window=True)
    modern = load(folder, 'modern')
    lines = [rpc[3]['result']['block_hash'].encode('ascii') + b' ' + encode(rpc)
             for rpc in rpc_batches(modern, parent, children)]
    stream = b''.join(lines)
    pin, body = lines[0].split(b' ', 1)
    batch.write_bytes(body)
    single = [binary, str(HEIGHT), pin.decode('ascii'), batch, parent, digest, '4']
    base = subprocess.run(single + ['--witness'], capture_output=True)
    require(base.returncode == 0, 'single capture failed')
    cmd = [binary, '--stream', str(HEIGHT), '100', parent, digest]
    packed = work / 'parent.snp'
    created = subprocess.run([binary, '--bundle', packed, *single[1:]], capture_output=True)
    require(created.returncode == 0, 'stream bundle creation failed')
    bundle = [binary, '--packed', '--stream', str(HEIGHT), '100',
              packed, created.stdout.strip().decode()]
    indexed = work / 'parent.sni'
    sidecar = subprocess.run(single + ['--make-index'], capture_output=True)
    require(sidecar.returncode == 0, 'stream index creation failed')
    indexed.write_bytes(sidecar.stdout)
    ranges = [binary, '--indexed', indexed, '--stream', str(HEIGHT), '100',
              parent, sha256(sidecar.stdout).hexdigest()]
    variants = [(cmd, 1, parent, '--witness'), (cmd, 4, parent, '--witness'),
                (bundle, 4, packed, '--witness'), (ranges, 4, parent, '--witness'),
                (bundle, 4, packed, '--witness-zstd')]
    expected = None
    for trial in range(rounds):
        for command, workers, source, output in variants:
            data = measure(command + [str(workers), output], stream, source.stat().st_size,
                           trial, workers)
            if expected is None:
                validate(modern, data)
                require(data.startswith(base.stdout), 'first capture differs from single CLI')
                expected = data
            require(data == expected, 'stream capture changed across workers or trials')
        variants.reverse()

    # The last parent row is not touched in the first block. A chain
    # authenticates all openings at import, before emitting any capture.
    with packed.open('r+b') as f:
        f.seek(-1, 2)
        byte = f.read(1)[0]
        f.seek(-1, 2)
        f.write(bytes([byte ^ 1]))
    bad = subprocess.run(bundle + ['4', '--witness'], input=stream, capture_output=True)
    require(bad.returncode == 1 and not bad.stdout, 'bad stream parent accepted')
    # Keep these prefix checks cheap with a projected first-block snapshot.
    plan = subprocess.run(single + ['--plan'], capture_output=True)
    require(plan.returncode == 0, 'could not derive plan')
    small = work / 'selected.ndjson'
    reduced = write_snapshot(small, planned_lines(folder, json.loads(plan.stdout)['plan']))
    second = lines[1]
    bad_pin = pin + b' ' + second.split(b' ', 1)[1]
    malformed = [(b'', b'missing stream record'),
                 (second[:-1], b'unterminated stream record'),
                 (second[:-1] + b'\0\n', b'binary'),
                 (bad_pin, b'block hash mismatch'),
                 (lines[0], b'invalid parent block'),
                 (b'0x1 []\n', b'incomplete SN_MAIN RPC batch')]
    for suffix, reason in malformed:
        result = subprocess.run([binary, '--stream', str(HEIGHT), '2', small, reduced, '--witness'],
                                input=lines[0] + suffix, capture_output=True)
        require(result.returncode == 1 and result.stdout == base.stdout and reason in result.stderr,
                'expected only the verified prefix on bad input')

    # The last two history rows agree with each other but conflict with
    # the earliest committed block. The CLI must detect this independently
    # of the single-batch parser and before executing block 11.
    hash11, body11 = lines[10].split(b' ', 1)
    rpc = json.loads(body11)
    rpc[-2]['result']['parent_hash'] = rpc[-1]['result']['block_hash'] = '0x1'
    result = subprocess.run([binary, '--stream', str(HEIGHT), '11', parent, digest, '4', '--witness'],
                            input=b''.join(lines[:10]) + hash11 + b' ' + encode(rpc),
                            capture_output=True)
    require(result.returncode == 1 and b'history differs from committed stream' in result.stderr and
            result.stdout == b''.join(expected.splitlines(keepends=True)[:10]),
            'inconsistent history escaped the stream check')
    print(f'stream=ok blocks=100 visible_calls=3340 events=1525 deployments=4 prefix_checks={len(malformed)+1}')


if __name__ == '__main__':
    if len(sys.argv) != 4:
        sys.exit('usage: test_stream.py TEST_MAINNET SNOS_PREPARE FIXTURES')
    os.umask(0o077)
    try:
        with TemporaryDirectory() as directory:
            run(sys.argv[1], sys.argv[2], Path(sys.argv[3]), Path(directory))
    except Failure as error:
        sys.exit(str(error))
    except Exception as error:
        sys.exit(f'stream fixture test failed ({type(error).__name__})')
