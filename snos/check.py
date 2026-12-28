"""Differential tests against the committed Rust SNOS leaves."""
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile

import os
ROOT = Path(os.environ.get('STWO', Path(__file__).resolve().parent / 'build/stwo')).resolve()
VECTORS = ROOT / 'vectors/starknet/mainnet'
MEMBERS = ('version.json', 'metadata.json', 'additional_data.json',
           'execution_resources.json', 'memory.bin')


def require(cond, msg):
    if not cond:
        raise RuntimeError(msg)


def digest(stream):
    h = sha256()
    while data := stream.read(1 << 20):
        h.update(data)
    return h.digest()


def identity(path):
    with ZipFile(path) as z:
        require(sorted(z.namelist()) == sorted(MEMBERS), path)
        h = sha256()
        for member in MEMBERS:
            with z.open(member) as f:
                h.update(digest(f))
        return h.hexdigest()


def test_producer(binary, source, job, work):
    """Use recorded hints as a stand-in producer, never as a fresh benchmark."""
    import shutil
    with ZipFile(source) as ref, ZipFile(job) as seed:
        plan, cells, candidate = work / 'plan', work / 'cells', work / 'created.zip'
        meta = json.loads(ref.read('metadata.json'))
        code = meta['program']
        sizes = [0] * 16
        for seg in [meta['program_segment'], meta['execution_segment'],
                    *meta['builtin_segments'].values(), *meta['extra_segments']]:
            sizes[seg['index']] = seg['size']
        # Leave unused space. The producer must measure actual extents.
        sizes[1] += 100
        sizes[2] += 20
        sizes[15] += 37
        with zip_memory(ref) as f:
            output = []
            while len(output) < 6:
                chunk = f.read(40 * 8192)
                require(chunk and len(chunk) % 40 == 0, 'missing output')
                if (int.from_bytes(chunk[-40:-32], 'little') >> 47) & 65535 < 2:
                    continue
                for offset in range(0, len(chunk), 40):
                    key = int.from_bytes(chunk[offset:offset+8], 'little')
                    if (key >> 47) & 65535 == 2:
                        output.append(int.from_bytes(chunk[offset+8:offset+40], 'little'))
                        if len(output) == 6:
                            break
        with plan.open('w') as f:
            print(len(code['data']), code['main'], len(sizes), *sizes, *code['data'], *output, file=f)
        with seed.open('snos.cells') as stream, cells.open('wb') as f:
            shutil.copyfileobj(stream, f)
        compact = work / 'compact.zip'
        sealed = work / 'sealed.zip'
        subprocess.run([binary.parent / 'test-os', plan, cells, candidate, compact, sealed], check=True)
        require(identity(candidate) == identity(sealed), 'sealed member divergence')
        sealed.unlink()
        require(identity(candidate) == identity(compact), 'different producer members')
        print('producer archives', candidate.stat().st_size, compact.stat().st_size, flush=True)
        compact.unlink()
        with ZipFile(candidate) as got:
            with zip_memory(ref) as a, zip_memory(got) as b:
                require(digest(a) == digest(b), 'producer memory')
            for member in MEMBERS[:4]:
                a, b = json.loads(ref.read(member)), json.loads(got.read(member))
                if member == 'execution_resources.json':
                    # The source retains pre-merge holes, which cannot be
                    # recovered from coalesced segments. Compare the measured
                    # value independently against secure Rust replay below.
                    premerge, merged = a.pop('n_memory_holes'), b.pop('n_memory_holes')
                    print('pre-merge holes', premerge, 'C merged holes', merged, flush=True)
                    # Pinned for 15627905-15627907 by two secure Rust replays
                    # in Actions run 52196071300. Neither value enters the VM.
                    require(0 <= merged <= sum(sizes), 'invalid hole count')
                    if source.stem == '15627905-15627907':
                        require((premerge, merged) == (174804, 328745), 'hole counts')
                if a != b:
                    print('differing keys', member, [k for k in a if a[k] != b.get(k)])
                    if member == 'execution_resources.json':
                        print('expected', a, 'actual', b)
                    raise RuntimeError('producer mismatch ' + member)
        print('Producer matched memory, metadata, version, additional data, steps and builtin counts', flush=True)
        if rust := os.getenv('RUST_REPLAY'):
            for i, src in enumerate((source, candidate)):
                replayed = work / f'secure{i}.zip'
                subprocess.run([rust, src, replayed], check=True)
                with ZipFile(replayed) as z:
                    reference = json.loads(z.read('execution_resources.json'))['n_memory_holes']
                    print('secure Rust merged holes', reference, flush=True)
                    require(reference == merged, 'Rust merged hole mismatch')
        return candidate


def zip_memory(z):
    return z.open('memory.bin')


def central_entry(source, member):
    """Locate a directory entry without relying on member order or ZIP comments."""
    raw = bytearray(source.read_bytes())
    with ZipFile(source) as archive:
        pos = archive.start_dir
        for info in archive.infolist():
            require(raw[pos:pos+4] == b'PK\x01\x02', 'central directory')
            if info.filename == member:
                return raw, pos
            pos += 46 + sum(int.from_bytes(raw[pos+k:pos+k+2], 'little') for k in (28, 30, 32))
    raise AssertionError(member)


def check_replay(binary, source, work, pin):
    """A fully assigned PIE has two independent representations.
    Encoding the VM from immutable prefixes must agree with the staged
    encoder. A partial decode, incomplete program image or invalid memory
    may never escape the temporary file, even under the source's own pin.
    """
    for level in ('0', 'parallel'):
        for threads, overlap in [('2', '0'), ('3', '0'), ('3', '1')]:
            out = work / 'replayed.zip'
            result = subprocess.run([binary, 'replay', source, out, pin],
                                    env={**os.environ, 'SNOS_IO_THREADS': threads, 'SNOS_REPLAY_OVERLAP': overlap,
                                         'SNOS_DEFLATE': level}, capture_output=True)
            require(result.returncode == 0 and result.stdout.strip() == pin.encode() and
                    identity(out) == pin and b'pipelined='+overlap.encode() in result.stderr,
                    ('replay', threads, level, overlap, result.stderr[-500:]))
            out.unlink()
    # Drop the very first program cell. The VM still has it in the code
    # image, so the CPU can finish but an independent re-encoding differs.
    missing = work / 'missing-code.zip'
    with ZipFile(source) as src, ZipFile(missing, 'w') as dst:
        for name in src.namelist():
            data = src.read(name)
            if name == 'memory.bin':
                require(int.from_bytes(data[:8], 'little') == 1 << 63, 'unexpected first address')
                data = data[40:]
            dst.writestr(name, data)
    # A CRC failure occurs after the last slot, when earlier prefixes
    # have already reached the private archive. Mutate the directory.
    corrupt = work / 'corrupt-input.zip'
    raw, pos = central_entry(source, 'memory.bin')
    raw[pos+16] ^= 1
    corrupt.write_bytes(raw)
    for file, token, reason in [(missing, identity(missing), b'source memory mismatch'),
                                (corrupt, pin, b'memory'),
                                (source, '0'*64, b'digest mismatch')]:
        out = work / 'bad.zip'
        result = subprocess.run([binary, 'replay', file, out, token], capture_output=True,
                                env={**os.environ, 'SNOS_IO_THREADS':'3', 'SNOS_DEFLATE':'parallel',
                                     'SNOS_REPLAY_OVERLAP':'1'})
        require(result.returncode == 1 and reason in result.stderr and not result.stdout and
                not out.exists() and not list(work.glob('bad.zip.tmp.*')), result.stderr[-500:])


def check(binary, case):
    source = VECTORS / case['file']
    with source.open('rb') as f:
        require(digest(f).hex() == case['sha256'], 'source digest')
    pin = identity(source)
    with TemporaryDirectory() as folder:
        work = Path(folder)
        job, pie = work / 'job.zip', work / 'rebuilt.zip'
        for args in [('capture', source, job), ('build', job, pie, pin)]:
            out = subprocess.check_output([binary, *args], text=True)
            require(out.strip() == pin, 'receipt')
        require(pie.stat().st_size <= 256 << 20, 'sidecar limit')
        require(identity(pie) == pin, 'member divergence')
        with ZipFile(job) as z, ZipFile(pie) as ref:
            size = z.getinfo('snos.cells').file_size
            total = ref.getinfo('memory.bin').file_size
            require(0 < size < total and size % 40 == 0, 'sparse size')
            if case['blocks'] == [15627905, 15627907]:
                require(total == 990840 * 40 and size == 441289 * 40, 'first touch count')
            print(source.name, 'sparse bytes', size, 'full bytes', total, pin, flush=True)

        for archive, kind, records in [(job,'job',size//40),(pie,'pie',total//40)]:
            report = json.loads(subprocess.check_output([binary, 'inspect', archive]))
            require(report['kind'] == kind and report['verified'] is False and
                    report['archive_bytes'] == archive.stat().st_size and
                    report['input_records'] == records and report['reserved_cells'] >= records and
                    report['memory_bin_bound'] >= total, 'incorrect preflight')

        def reject(file, token, reason):
            dest = work / 'bad.zip'
            p = subprocess.run([binary, 'build', file, dest, token], capture_output=True)
            require(p.returncode == 1 and reason in p.stderr and not p.stdout, p.stderr[-800:])
            require(not dest.exists() and not list(work.glob('bad.zip.tmp.*')), 'partial publish')

        reject(job, ('0' if pin[0] != '0' else '1') + pin[1:], b'digest mismatch')
        reject(pie, pin, b'unknown or duplicate member')
        test_producer(binary, source, job, work)
        child = [sys.executable, str(Path(__file__).resolve()), 'inspect-sealed', '@PIE@', pin]
        subprocess.run([binary, 'handoff', job, pin, '--', *child], check=True)
        if case['blocks'] == [15627905, 15627907]:
            check_replay(binary, source, work, pin)
            # Invalid pins must fail before opening the input.
            for token in ('g'*64, 'A'*64, pin[:-1]):
                reject(work / 'absent.zip', token, b'invalid digest')
            # Advice may be unavailable or ignored. The same receipt and
            # member bytes are required in every case.
            for pages in ('0', '1', '2'):
                dst = work / 'page-test.zip'
                p = subprocess.run([binary, 'build', job, dst, pin], capture_output=True,
                                   env={**os.environ, 'SNOS_HUGEPAGES': pages})
                if pages == '2':
                    require(p.returncode == 1 and b'SNOS_HUGEPAGES' in p.stderr and
                            not p.stdout and not dst.exists(), p.stderr)
                else:
                    require(p.returncode == 0 and p.stdout.strip() == pin.encode() and
                            identity(dst) == pin, p.stderr)
                    dst.unlink()
            marker = work / 'must-not-launch'
            refused = subprocess.run([binary, 'handoff', job, '0'*64, '--',
                                      'cp', '@PIE@', marker], capture_output=True)
            require(refused.returncode == 1 and b'digest mismatch' in refused.stderr
                    and not marker.exists(), 'unverified handoff')
            failed = subprocess.run([binary, 'handoff', job, pin, '--',
                                     sys.executable, '-c', 'import sys; sys.exit(37)', '@PIE@'],
                                    capture_output=True)
            require(failed.returncode == 37, 'consumer status lost')
            for limit in ('1', '0', '-1', '32000001', '12junk'):
                path = work / 'limited.zip'
                limited = subprocess.run([binary, 'build', job, path, pin],
                                         env={**os.environ, 'SNOS_MAX_CELLS':limit},
                                         capture_output=True)
                require(limited.returncode == 1 and not path.exists() and not limited.stdout,
                        'cell budget did not fail closed')
            # Simultaneous verification and serialization must fail closed
            # even with a matching external pin for an invalid assignment.
            mutant = work / 'replay-mutant.zip'
            with ZipFile(pie) as src, ZipFile(mutant, 'w') as out:
                for name in src.namelist():
                    data = bytearray(src.read(name))
                    if name == 'memory.bin':
                        # Corrupt the first frame pointer after valid loading.
                        key = ((1 << 63) | (1 << 47)).to_bytes(8, 'little')
                        pos = next(i for i in range(0, len(data), 40) if data[i:i+8] == key)
                        data[pos+13] ^= 128
                    out.writestr(name, data)
            for mode in ['0', 'parallel']:
                path = work / 'bad.zip'
                invalid = subprocess.run([binary, 'replay', mutant, path, identity(mutant)],
                                         env={**os.environ, 'SNOS_IO_THREADS':'3', 'SNOS_DEFLATE': mode},
                                         capture_output=True)
                require(invalid.returncode == 1 and b'frame pointer' in invalid.stderr and
                        not invalid.stdout and not path.exists() and not list(work.glob('bad.zip.tmp.*')),
                        (mode, invalid.returncode, invalid.stderr[-1200:], invalid.stdout,
                         list(work.glob('bad.zip*'))))
            # The source pin never comes from the input being tested.
            duplicate = subprocess.run([binary, 'build', job, pie, pin], capture_output=True)
            require(duplicate.returncode == 1 and b'cannot publish' in duplicate.stderr
                    and not duplicate.stdout and identity(pie) == pin, 'replacement')
            # Corrupt the ZIP CRC in the central directory. A local header
            # mismatch is also grounds for refusing to open memory.
            broken = work / 'crc.zip'
            raw, pos = central_entry(job, 'snos.cells')
            raw[pos+16] ^= 1
            broken.write_bytes(raw)
            reject(broken, pin, b'memory')
            # Sparse jobs cannot carry program or output cells. A declared
            # record per reserved cell must fail even at metadata preflight.
            raw[pos+16] ^= 1
            raw[pos+24:pos+28] = report['memory_bin_bound'].to_bytes(4, 'little')
            broken.write_bytes(raw)
            reject(broken, pin, b'invalid record count')
            over = subprocess.run([binary, 'inspect', broken], capture_output=True)
            require(over.returncode == 1 and b'invalid record count' in over.stderr and
                    not over.stdout, over.stderr)
            # Synthetic interior headers. The boundary values come from
            # the pinned OS output. Exercise out-of-order JSON-RPC replies.
            block = 15627904
            start = '0x416fb113c196b5ba1e48c888c16a3330044d93b01038c8ca71a1b40b62015f7'
            end = '0x4a9ca9a9bfe1afa8f437bf938551b1b6015ab1d35f29863165f0b2862965399'
            reply = [{'jsonrpc': '2.0', 'id': 0, 'result': '0x534e5f4d41494e'}]
            for i, value in enumerate([start, '0x12', '0x23', end]):
                reply.append({'jsonrpc': '2.0', 'id': i+1, 'result': {
                    'block_number': block+i, 'block_hash': value,
                    'parent_hash': reply[-1]['result']['block_hash'] if i else '0x0',
                    'new_root': case['initial_root'] if not i else case['final_root'],
                    'status': 'ACCEPTED_ON_L1'}})
            for i in range(1, 4):
                prev, current = reply[i]['result'], reply[i+1]['result']
                reply.append({'jsonrpc': '2.0', 'id': 4+i, 'result': {
                    'block_hash': current['block_hash'], 'old_root': prev['new_root'],
                    'new_root': current['new_root'], 'state_diff': {}}})
            response, dest = work / 'headers.json', work / 'bound.zip'
            args = [binary, 'recorded', job, dest, pin, response]
            response.write_text(json.dumps(reply[::-1]))
            subprocess.run(args, check=True)
            require(identity(dest) == pin, 'recorded headers')
            dest.unlink()
            mutations = [(4, 'parent_hash', '0x0'), (4, 'new_root', '0x1'),
                         (4, 'block_number', block), (4, 'status', 'REJECTED'),
                         (6, 'old_root', '0x1'), (6, 'block_hash', '0x1'),
                         (5, 'new_root', '0x1'), (5, 'state_diff', None),
                         (7, 'id', 5), (0, 'result', '0x1')]
            for index, key, value in mutations:
                bad = json.loads(json.dumps(reply))
                obj = bad[index] if key in ('id', 'result') else bad[index]['result']
                obj[key] = value
                response.write_text(json.dumps(bad))
                p = subprocess.run(args, capture_output=True)
                require(p.returncode == 1 and b'header binding' in p.stderr and not p.stdout,
                        'bad header accepted')
                require(not dest.exists() and not list(work.glob('bound.zip.tmp.*')), 'bad publication')
            for mutation, reason in [('frame', b'frame pointer'), ('step', b'final state'),
                                     ('order', b'cross-chunk'), ('tail', b'cell length'),
                                     ('output', b'contains program or output'),
                                     ('tag', b'pointer'), ('intra', b'cell order'),
                                     ('offset', b'pointer outside reservation')]:
                with ZipFile(job) as src, ZipFile(work / 'mutant.zip', 'w') as out:
                    for name in src.namelist():
                        data = bytearray(src.read(name))
                        if name == 'snos.cells':
                            if mutation == 'tag':
                                data[16] = 1
                            elif mutation == 'intra':
                                data[40:80] = data[:40]
                            elif mutation == 'offset':
                                data[13] |= 1
                            elif mutation == 'frame':
                                data[13] ^= 128  # initial output pointer now targets segment 3
                            elif mutation == 'order':
                                k = 4096*40
                                data[k:k+40] = data[k-40:k]
                            elif mutation == 'output':
                                data[5:7] = b'\0\x01'  # first record becomes segment two
                            elif mutation == 'tail':
                                data.pop()
                        if name == 'execution_resources.json' and mutation == 'step':
                            res = json.loads(data)
                            res['n_steps'] -= 1
                            data = json.dumps(res).encode()
                        out.writestr(name, data)
                reject(work / 'mutant.zip', pin, reason)


def compare(binary, rust, case, rounds):
    """Paired full PIE replay. Sparse preparation and proof time stay separate."""
    import re
    import statistics
    import time
    require(rounds > 0, 'ROUNDS must be positive')
    source = VECTORS / case['file']
    with source.open('rb') as f:
        require(digest(f).hex() == case['sha256'], 'source')
    pin = identity(source)
    with TemporaryDirectory() as folder:
        work = Path(folder)
        job, pie = work / 'job.zip', work / 'out.zip'
        subprocess.run([binary, 'capture', source, job], check=True)
        if rust:
            test_producer(Path(binary), source, job, work)
        commands = {'replay': [binary, 'replay', source, pie, pin],
                    'build': [binary, 'build', job, pie, pin]}
        if rust:
            commands['rust'] = [rust, source, pie]
        else:
            commands['two'] = commands['replay']
            commands['overlap'] = commands['replay']
            commands['overlap-parallel'] = commands['replay']
            commands['compact'] = commands['replay']
        commands['parallel'] = commands['replay']
        commands['build-parallel'] = commands['build']
        if prior := os.getenv('PRIOR_REPLAY'):
            commands['prior'] = [prior, 'replay', source, pie, pin]
            commands['prior-build'] = [prior, 'build', job, pie, pin]
            commands['prior-parallel'] = commands['prior']
            commands['prior-build-parallel'] = commands['prior-build']
        if baseline := os.getenv('REFERENCE_CODEC'):
            commands['reference'] = [baseline, 'replay', source, pie, pin]
        data = {k: [] for k in commands}
        for i in range(rounds):
            order = list(commands)
            offset = i % len(order)
            for k in order[offset:] + order[:offset]:
                log = work / 'rss'
                start = time.monotonic_ns()
                env = {**os.environ, 'SNOS_REPLAY_OVERLAP':'1' if k.startswith('overlap') else '0',
                       'SNOS_IO_THREADS':'2' if k in ('two','reference') else '3',
                       'SNOS_DEFLATE': 'parallel' if k.endswith('parallel') else
                                       '1' if k == 'compact' else '0'}
                p = subprocess.run(['/usr/bin/time', '-f', '%M %U %S', '-o', log, *commands[k]],
                                   capture_output=True, text=True, env=env)
                wall_ms = (time.monotonic_ns()-start)/1e6
                require(p.returncode == 0, p.stderr[-1800:])
                metrics = {name: float(value) for name, value in re.findall(r'(\w+_ms)=([\d.]+)', p.stderr)}
                peak, user, system = log.read_text().split()
                metrics.update(wall_ms=wall_ms, rss_kib=int(peak), bytes=pie.stat().st_size,
                               process_ms=round((float(user)+float(system))*1000))
                if k == 'rust':
                    # Secure replay checks compatibility inside the VM. Hash memory
                    # separately because the serializer can reorder JSON maps.
                    with ZipFile(pie) as a, ZipFile(source) as b:
                        with a.open('memory.bin') as ma, b.open('memory.bin') as mb:
                            require(digest(ma) == digest(mb), 'Rust memory divergence')
                        for member in ('metadata.json', 'version.json'):
                            require(json.loads(a.read(member)) == json.loads(b.read(member)), member)
                else:
                    require(identity(pie) == pin, 'C member divergence')
                pie.unlink()
                data[k].append(metrics)
                print('sample', source.stem, i, k, json.dumps(metrics), flush=True)
        if 'reference' in data:
            for old, new in zip(data['reference'], data['replay']):
                require(old['bytes'] == new['bytes'], 'codec archive size drift')
        for k, rows in data.items():
            print('median', source.stem, k,
                  json.dumps({key: statistics.median(r[key] for r in rows) for key in rows[0]}), flush=True)


def sealed_digest(path):
    import fcntl
    with open(path, 'rb') as f:
        # Linux UAPI numbers when a Python build omits seal constants.
        mask = 0x0f  # WRITE, SHRINK, GROW, SEAL
        require(fcntl.fcntl(f, getattr(fcntl, 'F_GET_SEALS', 1034)) & mask == mask,
                'missing handoff seals')
        return digest(f).hex()


def prove_program(pie, work):
    cpu = ROOT / 'zig-out/bin/stwo-cairo-cpu'
    subprocess.run([cpu, 'run-and-prove', '--program', pie, '--program-type', 'pie',
                    '--proof', work / 'leaf.proof', '--proof-format', 'binary',
                    '--report-out', work / 'report.json', '--verify'], check=True)


def prove(binary, job, pin, directory, live, memory):
    """Only expose the resulting bundle after independent verification."""
    from os import rename
    destination = Path(directory).resolve()
    require(not destination.exists(), 'choose a new proof directory')
    with TemporaryDirectory(dir=destination.parent) as folder:
        work = Path(folder)
        if memory:
            mode = 'handoff-live' if live else 'handoff'
            subprocess.run([binary, mode, job, pin, '--', sys.executable, Path(__file__).resolve(),
                            'prove-sealed', '@PIE@', work], check=True)
            program = (work / 'program.sha256').read_text()
        else:
            pie = work / 'leaf.zip'
            receipt = subprocess.check_output([binary, 'mainnet' if live else 'build', job, pie, pin],
                                              text=True)
            require(receipt.strip() == pin and identity(pie) == pin, 'PIE identity')
            with pie.open('rb') as f:
                program = digest(f).hex()
            prove_program(pie, work)
        verifier = ROOT / 'tools/stwo-cairo-official-verifier-rs/target/release/stwo-cairo-official-verifier'
        proof = work / 'leaf.proof'
        report, result = work / 'report.json', work / 'verdict.json'
        subprocess.run([verifier, 'verify', '--proof', proof, '--channel', 'blake2s',
                        '--proof-format', 'binary', '--result', result], check=True)
        r, v = json.loads(report.read_bytes()), json.loads(result.read_bytes())
        require(r['execution']['program_type'] == 'pie' and
                r['execution']['program_sha256'] == program, 'wrong PIE')
        with proof.open('rb') as f:
            require(r['verification']['zig'] is True and v['verified'] is True and
                    r['proof']['sha256'] == v['proof_sha256'] == digest(f).hex(), 'verdict')
        (work / 'receipt.json').write_text(json.dumps({
            'members_sha256': pin, 'program_sha256': program,
            'transport': 'sealed' if memory else 'file', 'headers': 'mainnet' if live else 'offline',
            'proof_sha256': v['proof_sha256']}, indent=2) + '\n')
        require(not destination.exists(), 'proof directory appeared during run')
        rename(work, destination)
    print(destination)


def check_lock():
    import tomllib
    def packages(path):
        return {(p['name'], p['version'], p.get('source'), p.get('checksum'))
                for p in tomllib.loads(path.read_text())['package'] if 'source' in p}
    source = ROOT / 'tools/stwo-cairo-vm-adapter-rs/Cargo.lock'
    require(not (packages(Path(sys.argv[2])) - packages(source)), 'reference dependency drift')


if __name__ == '__main__':
    if sys.argv[1] == 'inspect-sealed':
        sealed_digest(sys.argv[2])
        require(identity(sys.argv[2]) == sys.argv[3], 'handoff digest')
        sys.exit(0)
    if sys.argv[1] == 'prove-sealed':
        pie, work = Path(sys.argv[2]), Path(sys.argv[3])
        (work / 'program.sha256').write_text(sealed_digest(pie))
        prove_program(pie, work)
        sys.exit(0)
    if sys.argv[1] in ('prove', 'prove-live', 'prove-memory', 'prove-memory-live'):
        _, mode, binary, job, pin, dest = sys.argv
        prove(Path(binary).resolve(), job, pin, dest, mode.endswith('-live'), 'memory' in mode)
        sys.exit(0)
    if sys.argv[1] == 'lock':
        check_lock()
        sys.exit(0)
    rust = os.getenv('RUST_REPLAY')
    fixtures = json.loads((VECTORS / 'manifest.json').read_bytes())['pies']
    wanted = set(sys.argv[2:] or ['15627905-15627907'])
    for case in fixtures:
        key = Path(case['file']).stem
        if case['initial_root'] and key in wanted:
            binary = Path(sys.argv[1]).resolve()
            if rust or os.getenv('SNOS_IO_BENCH'):
                compare(binary, rust, case, int(os.getenv('ROUNDS', '3')))
            else:
                check(binary, case)
            wanted.remove(key)
    require(not wanted, f'unknown cases {wanted}')
