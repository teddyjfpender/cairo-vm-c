"""Optional private fixture test for the native snos-prepare CLI.

Run python3 -B test_snapshot.py build/test-mainnet build/snos-prepare FIXTURES.
This is a local projection of a digest-pinned archive, not a live RPC fetch
or an independent oracle for the post-state. The native witness driver
derives the child contracts root. The projected history supplies acceptance
labels and the proof probes contain only the global roots used by fresh.c.
No traces, replay output or post-state data enter the parent snapshot.
SNOS_SNAPSHOT_ROUNDS=4 measures four full/reduced pairs in alternating
order. Timings cover the entire CLI subprocess, excluding fixture creation,
plan discovery, JSON comparison and the separate witness driver.
"""
from hashlib import sha256
import json
import os
from pathlib import Path
import re
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory, TemporaryFile
from time import perf_counter_ns

from test_mainnet import load, rows


HEIGHT = 20061000
CLASSES, ACCOUNTS = 75, 299


class Failure(Exception):
    """Only fixed diagnostics may reach stdout or stderr."""


def require(condition, message):
    if not condition:
        raise Failure(message)


def encode(row):
    return json.dumps(row, separators=(',', ':'), allow_nan=False).encode() + b'\n'


def snapshot_lines(folder, archive):
    stream = rows(folder, None, window=True)
    first = next(stream)
    require(first['count'] == CLASSES, 'unexpected class count')
    archive.write(encode(first))
    yield encode(dict(format='snos-parent-v1', classes=CLASSES, accounts=ACCOUNTS,
                      pricing='chained'))
    for _ in range(CLASSES + 1):  # Class artifacts, then their shared opening.
        line = encode(next(stream))
        archive.write(line)
        yield line
    absent = 0
    for _ in range(ACCOUNTS):
        account = next(stream)
        absent += bool(account.get('absent'))
        line = encode(account)
        archive.write(line)
        yield line
    end = next(stream)
    require(end == {'end': True} and absent == 4, 'unexpected account coverage')
    archive.write(encode(end))
    for row in stream:
        archive.write(encode(row))


def planned_lines(folder, plan):
    stream = rows(folder, plan, window=False)
    classes = next(stream)['count']
    accounts = len(plan['accounts'])
    require(classes == len(plan['classes']) and 0 < classes < CLASSES and
            0 < accounts < ACCOUNTS, 'unexpected plan coverage')
    yield encode(dict(format='snos-parent-v1', classes=classes, accounts=accounts,
                      pricing='chained'))
    count = 0
    for row in stream:
        require('end' not in row and 'absent' not in row, 'unexpected planned record')
        count += 1
        yield encode(row)
    require(count == classes + 1 + accounts, 'incorrect planned record count')


def write_snapshot(path, lines):
    digest = sha256()
    with path.open('wb') as output:
        for line in lines:
            digest.update(line)
            output.write(line)
    return digest.hexdigest()


def child_roots(driver, archive, *, window=False):
    archive.seek(0)
    result = subprocess.run([driver, '--serial', '--witness'], stdin=archive,
                            env=dict(os.environ, SNOS_TEST_CHILD_ROOT='all' if window else '1'),
                            capture_output=True)
    require(result.returncode == 0, 'native witness driver failed')
    roots = re.findall(rb'^child_contracts=(0x[0-9a-fA-F]{1,64})$', result.stdout, re.M)
    require(len(roots) == (100 if window else 1), 'missing or ambiguous child contracts root')
    return [r.decode('ascii') for r in roots]


def rpc_batches(modern, snapshot, children):
    history = modern['history.json']
    hashes = dict(history['hashes'])
    old = history['root']
    with snapshot.open('rb') as f:
        for _ in range(CLASSES + 1):
            next(f)
        before = json.loads(next(f))['global_roots']
    for height, child in enumerate(children, HEIGHT):
        item = modern[f'{height}.json']
        block, update = item['block'], item['update']
        require(before['block_hash'] == block['parent_hash'] == hashes[str(height-1)] and
                update['old_root'] == old, 'archive parent mismatch')
        require(not any(update['state_diff'].get(k) for k in
                        ('declared_classes', 'deprecated_declared_classes',
                         'migrated_compiled_classes', 'replaced_classes')), 'unexpected class update')
        after = dict(before, contracts_tree_root=child, block_hash=block['block_hash'])
        ancestors = []
        for h in range(height-1, height-11, -1):
            row = dict(status=block['status'], block_number=h, block_hash=hashes[str(h)])
            if h > height-10:
                row['parent_hash'] = hashes[str(h-1)]
            ancestors.append(row)
        ancestors[0]['new_root'] = old
        results = ['0x534e5f4d41494e', ancestors[0], item['hashes'], block, update,
                   dict(global_roots=before), dict(global_roots=after), *ancestors[1:]]
        yield [dict(jsonrpc='2.0', id=i, result=v) for i, v in enumerate(results)]
        before, old = after, block['new_root']
        hashes[str(height)] = block['block_hash']


def broken_rows(source, duplicate):
    for i, line in enumerate(source):
        if duplicate and i == 1:
            # A permissive last-key-wins decoder would see the original hash.
            require(line.startswith(b'{"hash":'), 'unexpected class row encoding')
            line = b'{"hash":"0x0",' + line[1:]
        elif not duplicate and i == CLASSES + 2:
            row = json.loads(line)
            row['proof']['contracts_proof']['nodes'][0]['node_hash'] = '0x1'
            line = encode(row)
        yield line


def check_witness(report, block, diff):
    receipts = report['receipts']
    require(len(receipts) == report['transactions'] == len(block['transactions']) and
            len(report['os_reads']) == report['reads'] and
            len(report['journal']) == report['writes'] and
            sum(len(r['calls']) for r in receipts) == report['calls'] and
            sum(len(r['accesses']) for r in receipts) == report['accesses'],
            'witness lengths disagree with capture counts')
    for receipt, pair in zip(receipts, block['transactions']):
        source = pair['receipt']
        require(int(receipt['hash'], 16) == int(source['transaction_hash'], 16) and
                int(receipt['fee'], 16) == int(source['actual_fee']['amount'], 16) and
                receipt['reverted'] is (source['execution_status'] == 'REVERTED'),
                'receipt mismatch')
        def values(items):
            return [int(v, 16) for v in items]

        require(len(receipt['events']) == len(source['events']) and
                len(receipt['messages']) == len(source['messages_sent']), 'effect count mismatch')
        for event, expected in zip(receipt['events'], source['events']):
            require(0 <= event['call'] < len(receipt['calls']) and
                    int(event['contract'], 16) == int(expected['from_address'], 16) and
                    all(values(event[k]) == values(expected[k]) for k in ('keys', 'data')),
                    'event content or ordering mismatch')
        for message, expected in zip(receipt['messages'], source['messages_sent']):
            require(0 <= message['call'] < len(receipt['calls']) and
                    int(message['from'], 16) == int(expected['from_address'], 16) and
                    int(message['to'], 16) == int(expected['to_address'], 16) and
                    values(message['payload']) == values(expected['payload']),
                    'message content or ordering mismatch')
        for i, call in enumerate(receipt['calls']):
            require(call['parent'] is None or 0 <= call['parent'] < i, 'bad call parent')
        for access in receipt['accesses']:
            require(0 <= access['call'] < len(receipt['calls']) and
                    not (access['undone'] and access['apply']), 'bad access ownership or rollback')

    # BfSpace tags for storage, nonces and deployments. Compare sorted lists so a repeated
    # journal entry cannot silently replace another write.
    writes = [(0, int(group['address'], 16), int(row['key'], 16), int(row['value'], 16))
              for group in diff['storage_diffs'] for row in group['storage_entries']]
    writes += [(1, int(row['contract_address'], 16), 0, int(row['nonce'], 16))
               for row in diff['nonces']]
    writes += [(2, int(row['address'], 16), 0, int(row['class_hash'], 16))
               for row in diff['deployed_contracts']]
    journal = [(row['space'], int(row['address'], 16), int(row['key'], 16), int(row['after'], 16))
               for row in report['journal']]
    require(sorted(writes) == sorted(journal), 'journal differs from pinned state update')


def run(driver, binary, folder, work, index_test=None):
    rounds = int(os.getenv('SNOS_SNAPSHOT_ROUNDS', '1'))
    require(1 <= rounds <= 100, 'SNOS_SNAPSHOT_ROUNDS must be in [1, 100]')
    parent, batch = work / 'parent.ndjson', work / 'batch.json'
    with TemporaryFile('w+b', dir=work) as archive:
        digest = write_snapshot(parent, snapshot_lines(folder, archive))
        children = child_roots(driver, archive)
    rpc = next(rpc_batches(load(folder, 'modern'), parent, children))
    block = rpc[3]['result']
    pin = block['block_hash']
    batch.write_bytes(encode(rpc))

    expected_witness = None

    def prepare(workers, *, mode=None, block_hash=pin, snapshot=parent, expected=digest,
                reject=None, times=None):
        nonlocal expected_witness
        cmd = [binary, str(HEIGHT), block_hash, batch, snapshot, expected, str(workers)]
        if mode:
            cmd.append(mode)
        env = {**os.environ, "SNOS_STATS": "1"}
        begin = perf_counter_ns()
        result = subprocess.run(cmd, capture_output=True, env=env)
        elapsed = (perf_counter_ns() - begin) / 1e6
        if reject:
            require(result.returncode == 1 and not result.stdout.strip(), reject)
            return
        require(result.returncode == 0, 'snapshot preparation failed')
        stats = json.loads(result.stderr)
        require(stats['parent_bytes'] == snapshot.stat().st_size and
                stats['capture_bytes'] > 0 and stats['decode_bytes'] > 0,
                'invalid preparation stats')
        if times is not None:
            times.append(elapsed)
            # Only print aggregate measurements with a fixed schema.
            print('snapshot=' + ('full' if snapshot == parent else 'reduced'),
                  f'wall_ms={elapsed:.3f} output_bytes={len(result.stdout)}',
                  *(f'{k}={float(stats[k])}' for k in
                    ('batch_ms', 'parent_read_ms', 'open_ms', 'prepare_ms', 'emit_ms',
                     'cpu_ms', 'capture_bytes', 'peak_kib')), flush=True)
        report = json.loads(result.stdout)
        require(report['format'] == 'snos-capture-v1' and report['verified'] is True and
                report['pie'] is False, 'wrong verification status')
        update = rpc[4]['result']
        require(all(int(report[k], 16) == int(block[k], 16)
                    for k in ('block_hash', 'parent_hash', 'new_root')) and
                int(report['old_root'], 16) == int(update['old_root'], 16), 'block binding mismatch')
        fields = ('height', 'transactions', 'reads', 'writes', 'calls', 'accesses')
        counts = tuple(report[k] for k in fields)
        require(all(type(n) is int and n > 0 for n in counts) and
                counts[:4] == (HEIGHT, 4, 98, 26), 'unexpected execution counts')
        if mode == '--witness':
            if expected_witness is None:
                expected_witness = result.stdout
            require(result.stdout == expected_witness, 'witness bytes disagree')
            check_witness(report, block, update['state_diff'])
        return report

    summary = prepare(1)
    require(summary == prepare(4), 'worker results disagree')
    discovery = prepare(4, mode='--plan')
    plan = discovery.pop('plan')
    require(discovery == summary, 'plan and summary results disagree')
    reduced = work / 'planned.ndjson'
    reduced_digest = write_snapshot(reduced, planned_lines(folder, plan))
    full_bytes, reduced_bytes = parent.stat().st_size, reduced.stat().st_size
    require(0 < reduced_bytes < full_bytes, 'plan did not reduce input size')
    # Both modes run as fresh processes. Alternate AB and BA to avoid
    # consistently favoring one mode on a warm filesystem.
    full_ms, reduced_ms = [], []
    variants = [(parent, digest, full_ms), (reduced, reduced_digest, reduced_ms)]
    reference = None
    for _ in range(rounds):
        for path, sha, samples in variants:
            details = prepare(4, mode='--witness', snapshot=path, expected=sha, times=samples)
            if reference is None:
                reference = details
                require({k: v for k, v in details.items()
                         if k not in ('receipts', 'os_reads', 'journal')} == summary,
                        'summary and witness results disagree')
            require(details == reference, 'full and reduced witnesses differ')
        variants.reverse()
    # Independently authenticate the index at issuance. The original
    # archive is unchanged. No precomputed access list is supplied.
    index = work / 'parent.sni'
    start = perf_counter_ns()
    created = subprocess.run([binary, str(HEIGHT), pin, batch, parent, digest, '4', '--make-index'],
                             capture_output=True)
    require(created.returncode == 0 and created.stdout.startswith(b'SNOSIDX1') and
            created.stdout[16:48] == bytes.fromhex(digest), 'index generation failed')
    index.write_bytes(created.stdout)
    key = sha256(created.stdout).hexdigest()
    print(f'index_bytes={len(created.stdout)} index_build_ms={(perf_counter_ns()-start)/1e6:.3f}')
    cmd = [binary, '--indexed', index, str(HEIGHT), pin, batch, parent, key, '4', '--witness']
    for i in range(rounds):
        start = perf_counter_ns()
        result = subprocess.run(cmd, capture_output=True, env=dict(os.environ, SNOS_STATS='1'))
        wall = (perf_counter_ns()-start)/1e6
        require(result.returncode == 0 and result.stdout == expected_witness,
                'indexed and full witnesses differ')
        stats = json.loads(result.stderr)
        require(stats['index_bytes'] == len(created.stdout) and
                0 < stats['parent_bytes'] < full_bytes and
                0 < stats['indexed_classes'] < CLASSES and 0 < stats['indexed_accounts'] < ACCOUNTS,
                'index did not select a subset')
        print(f'snapshot=indexed trial={i} wall_ms={wall:.3f}',
              *(f'{k}={float(stats[k])}' for k in
                ('cpu_ms', 'parent_bytes', 'index_bytes', 'range_reads', 'indexed_classes',
                 'indexed_accounts', 'peak_kib')), flush=True)
    # A packed source is authenticated by its directory pin. Check both
    # the no-plan case and one explicitly projected by the archive owner.
    bundles = []
    for label, source, source_pin in [('packed', parent, digest),
                                      ('packed-plan', reduced, reduced_digest)]:
        dest = work / (label + '.snp')
        pack = [binary, '--bundle', dest, str(HEIGHT), pin, batch, source, source_pin, '4']
        start = perf_counter_ns()
        built = subprocess.run(pack, capture_output=True)
        build_ms = (perf_counter_ns()-start)/1e6
        require(built.returncode == 0 and re.fullmatch(rb'[0-9a-f]{64}\n', built.stdout),
                'bundle creation failed')
        saved = dest.read_bytes()
        directory = built.stdout.strip().decode()
        nclass, naccount = (int.from_bytes(saved[i:i+4], 'big') for i in (8, 12))
        end = 48 + 36*2 + nclass*100 + naccount*68
        start_data = end + 36*(nclass+naccount+2)
        require(saved[:8] == b'SNOSBND2' and saved[16:48] == bytes.fromhex(source_pin) and
                sha256(saved[:start_data]).hexdigest() == directory,
                'directory pin or source digest mismatch')
        conflict = subprocess.run(pack, capture_output=True)
        require(conflict.returncode == 1 and not conflict.stdout and dest.read_bytes() == saved,
                'bundle must never overwrite')
        print(f'archive={label} stored_bytes={len(saved)} build_ms={build_ms:.3f}', flush=True)
        packed = [binary, '--packed', str(HEIGHT), pin, batch, dest, directory, '4', '--witness']
        bundles.append((label, packed, len(saved)))
        def bad_bundle(data, expected=directory):
            dest.write_bytes(data)
            bad = subprocess.run([*packed[:6], expected, *packed[7:]], capture_output=True)
            require(bad.returncode == 1 and not bad.stdout, 'invalid bundle accepted')
        bad_bundle(saved, '0'*64)
        bad_bundle(saved[:-1])
        damaged = bytearray(saved)
        damaged[start_data] ^= 1
        bad_bundle(damaged)
        damaged = bytearray(saved)
        damaged[end:end+4] = bytes(4)
        bad_bundle(damaged, sha256(damaged[:start_data]).hexdigest())
        # Even with a new valid stored digest, the raw record must match.
        damaged = bytearray(saved)
        damaged[start_data] ^= 1
        length = int.from_bytes(saved[end:end+4], 'big')
        damaged[end+4:end+36] = sha256(damaged[start_data:start_data+length]).digest()
        bad_bundle(damaged, sha256(damaged[:start_data]).hexdigest())
        dest.write_bytes(saved)
    for trial in range(rounds):
        for label, packed, stored in bundles:
            start = perf_counter_ns()
            result = subprocess.run(packed, capture_output=True, env=dict(os.environ, SNOS_STATS='1'))
            wall = (perf_counter_ns()-start)/1e6
            require(result.returncode == 0 and result.stdout == expected_witness,
                    'packed witness differs from original bytes')
            stats = json.loads(result.stderr)
            require(0 < stats['parent_bytes'] <= stored and stats['index_bytes'] == 0 and
                    stats['range_reads'] == 4 + stats['indexed_classes'] + stats['indexed_accounts'],
                    'packed read accounting failed')
            print(f'snapshot={label} trial={trial} wall_ms={wall:.3f}',
                  *(f'{k}={float(stats[k])}' for k in
                    ('cpu_ms', 'parent_bytes', 'range_reads', 'indexed_classes',
                     'indexed_accounts', 'peak_kib')), flush=True)
        bundles.reverse()
    if index_test:
        projected = next(cmd for label, cmd, _ in bundles if label == 'packed-plan')
        checked = subprocess.run([index_test, parent, index, batch, pin, *projected[5:7]],
                                 capture_output=True)
        require(checked.returncode == 0, 'indexed reader retry checks failed')
        print(checked.stdout.decode().strip())
    # An altered index must fail even if the archive is still genuine.
    altered = bytearray(created.stdout)
    altered[-1] ^= 1
    index.write_bytes(altered)
    bad = subprocess.run(cmd, capture_output=True)
    require(bad.returncode == 1 and not bad.stdout and b'index digest' in bad.stderr,
            'index pin was not checked')
    # A re-pinned false compiled hash still cannot pass class membership.
    altered = bytearray(created.stdout)
    altered[48+36+99] ^= 1
    index.write_bytes(altered)
    bad = subprocess.run([*cmd[:7], sha256(altered).hexdigest(), *cmd[8:]], capture_output=True)
    require(bad.returncode == 1 and not bad.stdout and b'class membership' in bad.stderr,
            'invalid class hash was not rejected')
    prepare(1, expected=('1' if digest[0] == '0' else '0') + digest[1:],
            reject='incorrect snapshot digest was not rejected cleanly')
    prepare(1, block_hash=block['parent_hash'], reject='wrong block pin was not rejected cleanly')
    for duplicate in (False, True):
        broken = work / 'changed.ndjson'
        with parent.open('rb') as source:
            changed = write_snapshot(broken, broken_rows(source, duplicate))
        require(changed != digest, 'snapshot mutation was ineffective')
        prepare(1, snapshot=broken, expected=changed,
                reject=('duplicate field' if duplicate else 'bad proof') + ' was not rejected cleanly')
    fee = block['transactions'][0]['receipt']['actual_fee']
    fee['amount'] = hex(int(fee['amount'], 16) + 1)
    batch.write_bytes(encode(rpc))
    prepare(1, reject='wrong receipt fee was not rejected cleanly')
    print(f'full_bytes={full_bytes} reduced_bytes={reduced_bytes}')
    for full, small in zip(full_ms, reduced_ms):
        print(f'full_ms={full:.3f} reduced_ms={small:.3f}')
    print(f'median_full_ms={median(full_ms):.3f} median_reduced_ms={median(reduced_ms):.3f}')


if __name__ == '__main__':
    if len(sys.argv) not in (4, 5):
        sys.exit('usage: test_snapshot.py TEST_MAINNET SNOS_PREPARE FIXTURES')
    os.umask(0o077)
    try:
        with TemporaryDirectory() as directory:
            run(sys.argv[1], sys.argv[2], Path(sys.argv[3]), Path(directory), *sys.argv[4:])
    except Failure as error:
        sys.exit(str(error))
    except Exception as error:
        # Fixture and subprocess errors can include private values.
        sys.exit(f'snapshot fixture test failed ({type(error).__name__})')
