"""Create a deterministic SDK archive from the Makefile's public file list."""
import argparse
import gzip
from hashlib import sha256
from io import BytesIO
from pathlib import Path
import tarfile
from tempfile import TemporaryDirectory


def checksum(name, data):
    return f'{sha256(data).hexdigest()}  {name}\n'.encode('ascii')


def archive(sdk, members):
    # Never walk the staging directory. It can also contain local clients,
    # retired headers and fixtures that do not belong in a distribution.
    source = Path(__file__).resolve().parent
    paths = {'LICENSE': source.parent / 'LICENSE'}
    for name in ('README.md', 'OPERATIONS.md', 'PACKAGING.md', 'HOST.md', 'DISPATCH.md', 'PATRICIA.md',
                 'BENCHMARKS.md', 'test_block.c', 'test_sdk.cpp'):
        paths[name] = source / name
    for name in members:
        if name in paths or not name.startswith(('bin/', 'lib/', 'include/snos/')) or \
                '..' in Path(name).parts or Path(name).as_posix() != name:
            raise SystemExit(f'invalid SDK member {name!r}')
        paths[name] = sdk / name

    def add(tar, name, data):
        # New TarInfo avoids inheriting timestamps, owners or permission bits.
        entry = tarfile.TarInfo('snos-c-sdk/' + name)
        entry.mode = 0o755 if name.startswith('bin/') else 0o644
        entry.size = len(data)
        tar.addfile(entry, BytesIO(data))

    output = BytesIO()
    with gzip.GzipFile(fileobj=output, mode='wb', mtime=0, compresslevel=6) as zipped:
        with tarfile.open(fileobj=zipped, mode='w', format=tarfile.USTAR_FORMAT) as tar:
            manifest = bytearray()
            for name, path in sorted(paths.items()):
                if path.is_symlink() or not path.is_file():
                    raise SystemExit(f'expected a regular SDK file at {path}')
                data = path.read_bytes()
                add(tar, name, data)
                manifest.extend(checksum(name, data))
            add(tar, 'SHA256SUMS', manifest)
    return output.getvalue()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--check', action='store_true', help='repackage and compare without writing')
    p.add_argument('sdk', type=Path)
    p.add_argument('output', type=Path)
    p.add_argument('members', nargs='+')
    args = p.parse_args()
    data = archive(args.sdk, args.members)
    dest = args.output
    sidecar = dest.with_name(dest.name + '.sha256')
    digest = checksum(dest.name, data)
    if args.check:
        if dest.read_bytes() != data or sidecar.read_bytes() != digest:
            raise SystemExit('SDK archive or checksum changed on repack')
        print('SDK repack is byte-identical')
        return
    with TemporaryDirectory(dir=dest.parent) as tmp:
        for path, content in ((dest, data), (sidecar, digest)):
            staged = Path(tmp) / path.name
            staged.write_bytes(content)
            staged.replace(path)
    print(digest.decode().strip())


if __name__ == '__main__':
    main()
