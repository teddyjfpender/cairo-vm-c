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


def classes(proof):
    nodes = []
    for h, (n, x, y) in proof['class_nodes'].items():
        node = dict(length=n, child=x, path=y) if n else dict(left=x, right=y)
        nodes.append(dict(node_hash=h, node=node))
    return dict(classes_proof=nodes,
                contracts_proof=dict(nodes=[], contract_leaves_data=[]),
                contracts_storage_proofs=[],
                global_roots=dict(block_hash=proof['block_hash'],
                                  contracts_tree_root=proof['contracts_root'],
                                  classes_tree_root=proof['classes_root']))


def rows(folder):
    seed, modern, proof = (load(folder, k) for k in DIGESTS)
    snapshot = modern['20061000.json']
    history = modern['history.json']
    if not (proof['height'] == seed['height'] == 20060999 and
            proof['block_hash'] == seed['parent'] == history['hashes']['20060999']
            == snapshot['block']['parent_hash'] and
            snapshot['update']['old_root'] == history['root'] == seed['root'] and
            set(proof['classes']) == set(seed['classes'])):
        raise ValueError('wrong parent snapshot')
    yield dict(block=snapshot['block'], update=snapshot['update'],
               historical_hash=history['hashes']['20060990'], count=len(seed['classes']))
    for h in sorted(seed['classes'], key=lambda x: int(x, 16)):
        row = seed['classes'][h]
        yield dict(hash=h, sierra=int(row['version'] >= [1, 7, 0]), casm=row['class'])
    yield classes(proof)
    from window_proofs import account_proofs
    yield from account_proofs(seed, modern, proof)


def run(binary, folder, *args):
    with subprocess.Popen([binary, *args], stdin=subprocess.PIPE, text=True) as p:
        try:
            with p.stdin as stream:
                for row in rows(folder):
                    print(json.dumps(row, separators=(',', ':')), file=stream)
        except BrokenPipeError:
            p.wait()
            raise
        if p.wait():
            raise RuntimeError('native mainnet test failed')


if __name__ == '__main__':
    run(sys.argv[1], Path(sys.argv[2]), *sys.argv[3:])
