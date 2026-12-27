"""Count direct allocation requests while replaying the authenticated window.

Build two isolated Rust bindings with a compiler wrapper. Instrument just
the candidate, parallel, bouncer and state translation units. The reports
include cold session setup and growth. Never use these runs for timing.
"""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
UNITS = ("candidate", "parallel", "bouncer", "state")
HEADER = r"""
#include <stdlib.h>
#include <stdio.h>
static unsigned long requests;
static void __attribute__((destructor)) emit_requests(void)
{
    fprintf(stderr,"requests %s %lu\n",COUNT_UNIT,requests);
}
#define malloc(n) (__sync_fetch_and_add(&requests,1UL), malloc(n))
#define calloc(n,m) (__sync_fetch_and_add(&requests,1UL), calloc(n,m))
#define realloc(p,n) (__sync_fetch_and_add(&requests,1UL), realloc(p,n))
"""
WRAPPER = """#!/usr/bin/env python3
import os, sys
from pathlib import Path
extra = []
root = Path(os.environ["COUNT_ROOT"]) / "blockifier"
for name in sys.argv[1:]:
    if name.endswith(".c"):
        source = Path(name).resolve()
        if source.parent == root and source.stem in os.environ["COUNT_UNITS"].split():
            extra = ['-DCOUNT_UNIT="' + source.stem + '"', "-include", os.environ["COUNT_HEADER"]]
os.execvp("gcc", ["gcc", *extra, *sys.argv[1:]])
"""


def build(root, directory):
    directory.mkdir()
    header, wrapper = directory / "counter.h", directory / "compiler"
    header.write_text(HEADER)
    wrapper.write_text(WRAPPER)
    wrapper.chmod(0o700)
    env = dict(os.environ, CC=str(wrapper), COUNT_ROOT=str(root),
               COUNT_UNITS=" ".join(UNITS), COUNT_HEADER=str(header),
               CARGO_TARGET_DIR=str(directory / "target"))
    subprocess.run(["cargo", "build", "--release", "--locked", "--example", "window"],
                   cwd=root / "blockifier/rust", env=env, check=True)
    return directory / "target/release/examples/window"


def measure(args, exe, workers):
    command = [sys.executable, "-B", ROOT / "blockifier/oracle/window.py",
               args.oracle, args.fees, exe, "--workers", str(workers), "--rounds", "1"]
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode:
        raise SystemExit(result.stderr)
    evidence = json.loads(result.stdout)
    counts = {}
    for line in result.stderr.splitlines():
        tag, unit, value = line.split()
        if tag != "requests" or unit not in UNITS or unit in counts or not value.isdecimal():
            raise ValueError(line)
        counts[unit] = int(value)
    if set(counts) != set(UNITS):
        raise ValueError(f"Missing instrumentation: {counts}")
    keys = ("first", "last", "root", "classes", "SUCCEEDED", "REVERTED", "events", "workers")
    return dict(evidence={k: evidence[k] for k in keys}, requests=counts,
                total=sum(counts.values()), sha256=sha256(exe.read_bytes()).hexdigest())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("oracle", "fees", "baseline"):
        parser.add_argument(name, type=lambda v: Path(v).resolve(strict=True))
    args = parser.parse_args()
    if args.baseline == ROOT:
        parser.error("provide a separate baseline checkout")
    with TemporaryDirectory() as temp:
        old = build(args.baseline, Path(temp) / "old")
        new = build(ROOT, Path(temp) / "new")
        rows = []
        for width in (1, 4):
            a, b = (measure(args, exe, width) for exe in (old, new))
            if a["evidence"] != b["evidence"] or a["sha256"] == b["sha256"]:
                raise ValueError("mismatched replay or identical binaries")
            rows.append(dict(before=a, after=b, reduction=a["total"] / b["total"]))
        print(json.dumps(rows, indent=2))


if __name__ == "__main__":
    main()
