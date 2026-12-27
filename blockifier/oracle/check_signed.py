"""Compare the bundled signed deployment, transfer and reverting multicall."""

import argparse
import gzip
import json
from pathlib import Path
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
SIGNED = ROOT / "blockifier" / "signed"


def trace(*args):
    result = subprocess.run(args, cwd=ROOT, text=True, stdout=subprocess.PIPE, check=True)
    records = [json.loads(line) for line in result.stdout.splitlines()]
    if len(records) != 4 or [r["reverted"] for r in records[:3]] != [False, False, True]:
        raise ValueError(f"Unexpected transaction trace from {args[0]}")
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("oracle", type=Path, help="compiled Rust compare binary")
    args = parser.parse_args()
    observed = trace(sys.executable, "-B", SIGNED / "run.py", "--json")
    with tempfile.TemporaryDirectory() as directory:
        paths = []
        for name in ("account", "token"):
            path = Path(directory) / f"{name}.casm.json"
            path.write_bytes(gzip.decompress((SIGNED / (path.name + ".gz")).read_bytes()))
            paths.append(path)
        expected = trace(args.oracle.resolve(), "--signed", *paths, SIGNED / "vectors.h")
    for i, (actual, wanted) in enumerate(zip(observed, expected, strict=True)):
        if actual != wanted:
            raise ValueError((i, actual, wanted))
    print("Signed deploy, transfer, paid revert and final balances matched Rust Blockifier")


if __name__ == "__main__":
    main()
