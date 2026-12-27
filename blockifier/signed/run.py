"""Run real account validation and transfers entirely offline on the C executor."""
import argparse
import ctypes as c
import gzip
from hashlib import sha256
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
FIXTURES = {
    "account": "a7bac920252744606161019a2f63294bbeb31cd1ea236c3a20cc96ade78f2c9c",
    "token": "9ec95c08900d33b8bf15ced26904209d0d20d970032268e915b703e87cd7d3c1",
}


def fixture(name):
    data = gzip.decompress((HERE / (name + ".casm.json.gz")).read_bytes())
    if sha256(data).hexdigest() != FIXTURES[name]:
        raise ValueError(f"unexpected {name} CASM digest")
    return json.loads(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--built", action="store_true", help="skip rebuilding the C libraries")
    parser.add_argument("--json", action="store_true", help="emit the committed transaction trace")
    parser.add_argument("--rounds", type=int, default=0,
                        help="time three signed transactions on each fresh ledger")
    args = parser.parse_args()
    if not 0 <= args.rounds <= 10000:
        parser.error("invalid round count")
    if not args.built:
        subprocess.run(["make", "-s", "all", "blockifier"], cwd=ROOT, check=True, stdout=sys.stderr)

    sys.path.insert(0, str(ROOT / "tests"))
    from metered import Ptr, create, destroy, image, release

    with TemporaryDirectory() as scratch:
        lib = str(Path(scratch) / "signed.so")
        cc = shlex.split(os.environ.get("CC", "cc"))
        subprocess.run([
            *cc, "-std=c89", "-pedantic-errors", "-Wall", "-Wextra", "-Werror", "-O2",
            "-shared", "-fPIC", "-Iinclude", "-Iblockifier", str(HERE / "driver.c"),
            "build/libblockifier.a", "build/libcvm.a", "-lcrypto", "-o", lib,
        ], cwd=ROOT, check=True)
        run = c.CDLL(lib).bf_signed_test
        run.argtypes = [Ptr, Ptr, Ptr, c.c_int, c.c_ulong]
        run.restype = c.c_int
        engine = Ptr()
        if create(1, 1, c.byref(engine)):
            raise RuntimeError("engine allocation")
        classes = []
        try:
            for name in ("account", "token"):
                classes.append(image(engine, fixture(name)))
            if run(engine, *classes, args.json, args.rounds):
                raise RuntimeError("signed transaction checks failed")
        finally:
            for cls in classes:
                release(cls)
            destroy(engine)
    if not args.json:
        print("Signed deployment, transfer, failed validation, replay and rollback checks passed")


if __name__ == "__main__":
    main()
