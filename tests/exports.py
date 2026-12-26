"""Check dense CairoZero archives, complete builtin outputs and abort conditions."""
import argparse
from copy import deepcopy
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import run
import pie

EXPECTED = {
    'trace': (2060*24, 'bd750704089a920ee49ccd119401e9bcee9a7dcb25d18633bb023358fb5ff2db'),
    'memory': (1832*40, 'bad78601e61b2f31bbfcd58d5bfb7e6f953840771266d3ba49a95707db8d77c5'),
}


def rust_roundtrip(file, c, packed):
    target = Path(os.environ.get('CARGO_TARGET_DIR', ROOT / 'bench/rust/target'))
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([target / 'release/export', file, tmp], check=True)
        for name in ('trace', 'memory'):
            assert (Path(tmp) / ('rust.'+name)).read_bytes() == c[name], name
        from_rust = pie.read(Path(tmp)/'rust.pie')
        pie.same(from_rust, packed)
        assert pie.replay(from_rust, fast=False, fresh=True)['memory'] == c['memory']
        written = Path(tmp)/'from-c.pie'
        pie.write(written, packed)
        subprocess.run([target / 'release/export', written, tmp], check=True)
        for name in ('trace', 'memory'):
            assert (Path(tmp) / ('rust.'+name)).read_bytes() == c[name], name
        pie.same(pie.read(Path(tmp)/'rust.pie'), packed)


def rejects(contents, error=None):
    try:
        pie.replay(contents)
    except ValueError as exc:
        if error is not None:
            assert str(exc) == error, exc
        return
    raise AssertionError('accepted inconsistent builtin PIE')


def permissions(live):
    file = ROOT / 'bench/permissions.json'
    data = json.loads(file.read_bytes())
    assert data['compiler_version'] == '0.14.0.1' and data['hints'] == {}
    assert data['builtins'] == ['output', 'pedersen', 'range_check', 'bitwise']
    c = run.run(data, 79, pie=True)
    assert c == run.run(data, 80, fast=False, pie=True)
    assert c['steps'] == 79 and c['registers'] == [7, 0, 61, 0]
    assert c['sizes'] == [58, 61, 2, 9, 3, 15, 0, 0]
    expected = 1704843318845741299409664801220829972951362653976048907314409276357267429896
    assert c['output'] == [{'felt': '63'}, {'felt': str(expected)}]
    snapshots = {
        'trace': (79*24, 'e0bdcc268fb300da5728aba80b3e70165dcca199a852837663fb069b1aff8360'),
        'memory': (148*40, '65e27d4f3d872092b226f04edbd0037689d9246de6bf21cd98647ce0881f917c'),
        'raw': (148*40, 'e81901f5cd5044b462f2991363380ea6bb45dbf3e4392460ed7a3748c0599f51'),
    }
    for name, (length, digest) in snapshots.items():
        assert len(c[name]) == length and sha256(c[name]).hexdigest() == digest
    packed = pie.members(data, c)
    assert packed['execution_resources.json'] == {
        'n_steps': 79, 'n_memory_holes': 0,
        'builtin_instance_counter': {'output_builtin': 2, 'pedersen_builtin': 3,
                                     'range_check_builtin': 3, 'bitwise_builtin': 3},
    }
    assert packed['additional_data.json'] == {
        'output_builtin': {'pages': {}, 'attributes': {}},
        'pedersen_builtin': [[3, 2], [3, 5], [3, 8]],
        'range_check_builtin': None, 'bitwise_builtin': None,
    }
    for fast in (True, False):
        assert pie.replay(packed, fast=fast, fresh=True) == c

    # Reject malformed metadata, unsupported layouts and noncanonical
    # additional data even when all memory records remain untouched.
    for path, value in [
        (('metadata.json', 'builtin_segments', 'pedersen', 'index'), 4),
        (('metadata.json', 'program', 'builtins'), ['output', 'range_check', 'pedersen']),
        (('metadata.json', 'program', 'builtins'), ['ecdsa']),
        (('execution_resources.json', 'builtin_instance_counter', 'bitwise_builtin'), 15),
        (('additional_data.json', 'range_check_builtin'), []),
        (('additional_data.json', 'pedersen_builtin'), [[3, 2], [3, 5]]),
        (('additional_data.json', 'pedersen_builtin'), [[3, 2], [3, 5], [3, 5]]),
    ]:
        altered = deepcopy(packed)
        node = altered
        for key in path[:-1]:
            node = node[key]
        node[path[-1]] = value
        rejects(altered)

    # Alter all copies of the final commitment together. CPU equalities
    # still hold. The verified-address list cannot waive final builtin checks.
    raw = bytearray(c['raw'])
    for offset in range(8, len(raw), 40):
        if int.from_bytes(raw[offset:offset+32], 'little') == expected:
            raw[offset:offset+32] = (expected + 1).to_bytes(32, 'little')
    rejects({**packed, 'memory.bin': bytes(raw)}, 'invalid_builtin')
    for segment, index, value in [(4, 0, 1 << 128), (5, 3, 1)]:
        raw = bytearray(c['raw'])
        start = 40 * (sum(c['sizes'][:segment]) + index) + 8
        raw[start:start+32] = value.to_bytes(32, 'little')
        rejects({**packed, 'memory.bin': bytes(raw)})
    if live:
        rust_roundtrip(file, c, packed)
    print('CairoZero output, Pedersen, range check, bitwise and 79 steps match Rust v4',
          'live' if live else 'snapshots')


def test(live=False):
    file = ROOT / 'bench/output.json'
    data = json.loads(file.read_bytes())
    assert data['compiler_version'] == '0.14.0.1'
    c = run.run(data, 2060)
    assert c == run.run(data, 2061, fast=False)
    assert c['steps'] == 2060 and c['registers'] == [4, 0, 1803, 0]
    x, y = 2, 3
    for _ in range(256):
        x, y = y, (x*x+y) % run.P
    assert c['output'] == [{'felt': str(x)}, {'felt': str(y)}]
    for name, (n, digest) in EXPECTED.items():
        assert len(c[name]) == n and sha256(c[name]).hexdigest() == digest
    packed = pie.members(data, run.run(data, 2060, pie=True))
    assert len(packed['memory.bin']) == 1832*40
    assert pie.replay(packed, fresh=True)['trace'] == c['trace']
    plain = dict(data, builtins=[], data=['0x208b7fff7fff7ffe'],
                 identifiers={'__main__.main': {'pc': 0}})
    minimal = pie.members(plain, run.run(plain, 1, pie=True))
    assert pie.replay(minimal, fresh=True)['steps'] == 1
    for path, key, value in [
        ('version.json', 'cairo_pie', '1.2'),
        ('metadata.json', 'extra_segments', [{}]),
        ('metadata.json', 'ret_fp_segment', {'index': 3, 'size': 1}),
        ('execution_resources.json', 'n_steps', 2059),
        ('execution_resources.json', 'n_steps', 2061),
        ('execution_resources.json', 'n_memory_holes', False),
        ('additional_data.json', 'output_builtin', {}),
        ('memory.bin', None, packed['memory.bin'][:-40]),
        ('memory.bin', None, packed['memory.bin'][:-1]+b'\xff')
    ]:
        altered = deepcopy(packed)
        if key is None:
            altered[path] = value
        else:
            altered[path][key] = value
        try:
            pie.replay(altered)
        except ValueError:
            continue
        raise AssertionError(f'forged {path}/{key} accepted')
    if live:
        rust_roundtrip(file, c, packed)
    for obj, budget in [(data, 2059), (dict(data, prime='0x11'), 2060),
                        (dict(data, hints={'0': []}), 2060),
                        (dict(data, builtins=['output', 'output']), 2060)]:
        try:
            run.run(obj, budget)
        except ValueError:
            continue
        raise AssertionError('invalid program or budget accepted')
    permissions(live)
    print('CairoZero output, 2060 trace and 1832 memory records match Rust v4',
          'live' if live else 'snapshots')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--live', action='store_true')
    test(parser.parse_args().live)
