"""Exercise CLI framing and pin checks offline without a private snapshot."""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from test_fresh import fixture


def check(binary, parent):
    def reject(raw, message, *, start=20, count=1, code=1):
        cmd = [binary, '--stream', str(start), str(count), parent, '0'*64, '--witness']
        result = subprocess.run(cmd, input=raw, capture_output=True)
        if result.returncode != code or result.stdout or message not in result.stderr:
            raise AssertionError(f'expected rejection with {message!r}, got {result.stderr[:150]!r}')

    batch = json.dumps(fixture()).encode()
    row = b'0x14 ' + batch + b'\n'
    reject(b'', b'missing stream record')
    reject(row[:-1], b'unterminated')
    reject(row[:-1] + b'\0\n', b'binary')
    reject(b'0x14\n', b'missing stream pin')
    reject(b'14 ' + batch + b'\n', b'invalid stream pin')
    reject(b'0x15 ' + batch + b'\n', b'block hash mismatch')
    reject(row, b'usage:', count=0, code=2)
    reject(row, b'usage:', start=4294967294, count=2, code=2)
    # A well-framed, pinned batch reaches the independent parent check.
    reject(row, b'cannot read pinned parent')
    parent.write_bytes(b'{}\n')
    reject(row, b'snapshot digest mismatch')
    rpc = parent.with_suffix('.json')
    rpc.write_bytes(batch)
    for raw in (b'!', b'SNOSBND2' + bytes(40), b'SNOSBND2' + b'\xff'*40,
                b'SNOSBND2' + (1).to_bytes(4, 'big')*2 + bytes(1024)):
        parent.write_bytes(raw)
        args = [binary, '--packed', '20', '0x14', rpc, parent, '0'*64, '4', '--witness']
        result = subprocess.run(args, capture_output=True)
        if result.returncode != 1 or result.stdout or b'bundle' not in result.stderr:
            raise AssertionError('malformed bundle framing')



if __name__ == '__main__':
    with TemporaryDirectory() as tmp:
        check(sys.argv[1], Path(tmp)/'parent')
    print('SNOS input framing and independent pins passed')
