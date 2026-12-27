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
ROOT = HERE.parent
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
    parser.add_argument("--history", action="store_true", help="exercise all historical schedules")
    args = parser.parse_args()
    if args.history and args.rounds:
        parser.error("historical replay is untimed")
    if not 0 <= args.rounds <= 10000:
        parser.error("invalid round count")
    if not args.built:
        subprocess.run(["make", "-s", "all"], cwd=ROOT, check=True, stdout=sys.stderr)

    sys.path.insert(0, str(ROOT))
    from casm import Library, Ptr, crypto
    from schedules import PINS

    with TemporaryDirectory() as scratch:
        lib = str(Path(scratch) / "signed.so")
        cc = shlex.split(os.environ.get("CC", "cc"))
        subprocess.run([
            *cc, "-std=c89", "-pedantic-errors", "-Wall", "-Wextra", "-Werror",
            *shlex.split(os.environ.get("CFLAGS", "-O2")), "-shared", "-fPIC", "-Ibuild/cvm/include/cairo-vm-c", "-I.", *crypto("--cflags"),
            str(HERE / "driver.c"), "build/libblockifier.a", "build/cvm/lib/libcvm.a",
            *crypto("--libs"), "-o", lib,
        ], cwd=ROOT, check=True)
        # The driver has all of cairo-vm-c in it, so classes and calls share one copy.
        with Library(lib) as vm:
            run = vm.lib.bf_signed_test
            run.argtypes = [Ptr, Ptr, Ptr, c.c_int, c.c_ulong, c.c_char_p]
            classes = [vm.image(fixture(name)) for name in ("account", "token")]
            versions = [v.encode() for v in PINS] if args.history else [None]
            for version in versions:
                if run(vm.engine, *classes, args.json, args.rounds, version):
                    raise RuntimeError(f"signed transaction checks failed for {version}")
    if not args.json:
        if args.history:
            print(f"Signed deployment, transfer and paid revert passed under {len(PINS)} schedules")
        else:
            print("Signed deployment, transfer, failed validation, replay and rollback checks passed")


if __name__ == "__main__":
    main()
