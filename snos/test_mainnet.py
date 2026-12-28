"""Project independently pinned parent data into the native block API.

Python is a fixture reader only. The native test receives no execution
traces, calls, CLASS_HASH witnesses, replay results, VM memory or OS data.
"""
from hashlib import sha256
import gzip
import json
from pathlib import Path
import subprocess
import sys
import os
import resource
from statistics import median
from time import perf_counter_ns
from tempfile import TemporaryFile

from window_proofs import account_proofs, _path, _rows

DIGESTS = {
    "execution": "4b20af9c74d04c52fe3cc40aaab3e0af9d5d36cab135aa7478713f4ae9e5a41d",
    "modern": "b3fad33878181f949c7ead5799ddb420bee7831aecffd5b6620a0f2943665ac0",
    "openings": "cbf239e88de22670d04e64d2e423c938e92c159f42cb6320e947ead918845838",
}


def load(folder, key):
    data = (folder / (key + '.json.gz')).read_bytes()
    if sha256(data).hexdigest() != DIGESTS[key]:
        raise ValueError(f'unrecognized {key} archive')
    return json.loads(gzip.decompress(data))


def classes(proof, selected):
    nodes = {}
    for key in selected:
        _path(proof['class_nodes'], proof['classes_root'], int(key, 16), nodes)
    return dict(classes_proof=_rows(nodes),
                contracts_proof=dict(nodes=[], contract_leaves_data=[]),
                contracts_storage_proofs=[],
                global_roots=dict(block_hash=proof['block_hash'],
                                  contracts_tree_root=proof['contracts_root'],
                                  classes_tree_root=proof['classes_root']))


def deletion_sibling(nodes, root, key, slots):
    # Retain one opening on the other side of the deepest fork so
    # collapsing an edge can recover the sibling's path.
    height = 251
    sibling = None
    while height and int(root, 16):
        n, x, y = nodes[root]
        if n:
            height -= n
            root = x
        else:
            height -= 1
            sibling = (height, (key >> height) ^ 1)
            root = y if (key >> height) & 1 else x
    if sibling and sibling[0]:
        h, prefix = sibling
        return next(slot for slot in slots if slot >> h == prefix)
    return None


def rows(folder, plan, window=False):
    seed, modern, proof = (load(folder, k) for k in DIGESTS)
    snapshot = modern['20061000.json']
    history = modern['history.json']
    if not (proof['height'] == seed['height'] == 20060999 and
            proof['block_hash'] == seed['parent'] == history['hashes']['20060999']
            == snapshot['block']['parent_hash'] and
            snapshot['update']['old_root'] == history['root'] == seed['root'] and
            set(proof['classes']) == set(seed['classes'])):
        raise ValueError('wrong parent snapshot')
    selected = sorted(seed['classes'] if plan is None else plan['classes'],
                      key=lambda x: int(x, 16))
    yield dict(block=snapshot['block'], update=snapshot['update'],
               historical_hash=history['hashes']['20060990'], count=len(selected))
    for h in selected:
        row = seed['classes'][h]
        yield dict(hash=h, sierra=int(row['version'] >= [1, 7, 0]), casm=row['class'])
    yield classes(proof, selected)
    requests = {a: (keys, gone) for a, keys, gone in plan['accounts']} if plan else {}
    for row in account_proofs(seed, modern, proof, include_absent=window):
        address = row['address']
        if plan:
            if address not in requests:
                continue
            keys, gone = requests.pop(address)
            root = proof['accounts'][address][1]
            slots = [int(k, 16) for k in row['keys']]
            needed = {int(k, 16) for k in keys} or {slots[0]}
            for k in gone:
                extra = deletion_sibling(proof['nodes'], root, int(k, 16), slots)
                if extra is not None:
                    needed.add(extra)
            storage = {}
            row['keys'] = []
            for slot in sorted(needed):
                _path(proof['nodes'], root, slot, storage)
                row['keys'].append(hex(slot))
            row['proof']['contracts_storage_proofs'] = [_rows(storage)]
        yield row
    if requests:
        raise ValueError('missing account openings')
    if window:
        yield dict(end=True)
        hashes = dict(history['hashes'])
        hashes['20061000'] = snapshot['block']['block_hash']
        for i in range(20061001, 20061100):
            item = modern[f'{i}.json']
            block = item['block']
            if block['parent_hash'] != hashes[str(i-1)]:
                raise ValueError('wrong parent')
            yield dict(block=block, update=item['update'], historical_hash=hashes[str(i-10)])
            hashes[str(i)] = block['block_hash']


def chain(binary, folder, witness):
    with TemporaryFile('w+b') as f:
        for row in rows(folder, None, window=True):
            f.write(json.dumps(row, separators=(',', ':')).encode()+b'\n')
        rounds = int(os.getenv('ROUNDS', '1'))
        if not 1 <= rounds <= 100:
            raise ValueError('ROUNDS must be in [1, 100]')
        expected = None
        variants = ['--serial', '--parallel']
        oracle = None
        for trial in range(rounds):
            for variant in variants:
                f.seek(0)
                before = resource.getrusage(resource.RUSAGE_CHILDREN)
                start = perf_counter_ns()
                cmd = [binary, variant] + (['--witness'] if witness else [])
                result = subprocess.run(cmd, stdin=f, check=True,
                                        text=True, stdout=subprocess.PIPE)
                wall = (perf_counter_ns()-start)/1e6
                after = resource.getrusage(resource.RUSAGE_CHILDREN)
                cpu = 1e3*(after.ru_utime-before.ru_utime + after.ru_stime-before.ru_stime)
                lines = result.stdout.splitlines()
                agreement = [line for line in lines if line.startswith('agreement=')]
                if len(agreement) != 1 or len(agreement[0]) != 74:
                    raise ValueError('missing call and state fingerprint')
                if expected is not None and agreement[0] != expected:
                    raise ValueError('serial/parallel capture disagreement')
                expected = agreement[0]
                if witness:
                    # RPC traces never enter the native process. Read them
                    # only for a second comparison after it exits.
                    if oracle is None:
                        from trace_check import trace_digest
                        oracle = trace_digest(load(folder, 'modern'))
                    if [s[6:] for s in lines if s.startswith('trace=')] != [oracle]:
                        raise ValueError('native calls differ from RPC trace')
                samples = [float(line.split('prepare_ms=')[1])
                           for line in lines if line.startswith('height=')]
                if len(samples) != 100:
                    raise ValueError('incomplete mainnet window')
                print(result.stdout, end='')
                print(f'trial={trial} {variant[2:]} wall_ms={wall:.3f} cpu_ms={cpu:.3f} '
                      f'median_ms={median(samples):.3f} p95_ms={sorted(samples)[94]:.3f}',
                      flush=True)
            variants.reverse()


def run(binary, folder, *args):
    plan = None
    for mode in ('window', 'planned'):
        with TemporaryFile('w+b') as f:
            slots = 0
            for row in rows(folder, plan):
                slots += len(row.get('keys', []))
                f.write(json.dumps(row, separators=(',', ':')).encode()+b'\n')
            print(f'mode={mode} input_bytes={f.tell()} opened_slots={slots}', flush=True)
            f.seek(0)
            result = subprocess.run([binary, *args], stdin=f, text=True, stdout=subprocess.PIPE,
                                    check=True)
        found = []
        for line in result.stdout.splitlines():
            if line.startswith('plan '):
                found.append(json.loads(line[5:]))
            else:
                print(line)
        if len(found) != 1 or (plan and plan != found[0]):
            raise ValueError('access plan mismatch')
        plan = found[0]


if __name__ == '__main__':
    if sys.argv[3:] in (['--window'], ['--witness']):
        chain(sys.argv[1], Path(sys.argv[2]), sys.argv[3] == '--witness')
    else:
        run(sys.argv[1], Path(sys.argv[2]), *sys.argv[3:])
