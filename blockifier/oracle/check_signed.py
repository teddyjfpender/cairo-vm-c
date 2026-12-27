"""Compare the bundled signed deployment, transfer and reverting multicall."""

import argparse
import gzip
import json
from pathlib import Path
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
SIGNED = ROOT / "signed"
sys.path.insert(0, str(ROOT))
from schedules import PINS


def trace(*args, batches=1):
    result = subprocess.run(args, cwd=ROOT, text=True, stdout=subprocess.PIPE, check=True)
    records = [json.loads(line) for line in result.stdout.splitlines()]
    if len(records) != 4 * batches or any(
        [r["reverted"] for r in records[i:i+3]] != [False, False, True]
        for i in range(0, len(records), 4)
    ):
        raise ValueError(f"Unexpected transaction trace from {args[0]}")
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("oracle", type=Path, help="compiled Rust compare binary")
    parser.add_argument("--history", action="store_true", help="check all replay schedules")
    args = parser.parse_args()
    observed = trace(sys.executable, "-B", SIGNED / "run.py", "--json")
    with tempfile.TemporaryDirectory() as directory:
        paths = []
        for name in ("account", "token"):
            path = Path(directory) / f"{name}.casm.json"
            path.write_bytes(gzip.decompress((SIGNED / (path.name + ".gz")).read_bytes()))
            paths.append(path)
        oracle = [args.oracle.resolve(), "--signed", *paths, SIGNED / "vectors.h"]
        expected = trace(*oracle)
        if args.history:
            replay = trace(sys.executable, "-B", SIGNED / "run.py", "--built", "--json",
                           "--history", batches=len(PINS))
            for j, version in enumerate(PINS):
                actual = replay[4*j:4*j+4]
                wanted = trace(*oracle, "0", version)
                if actual != wanted:
                    raise ValueError((version, actual, wanted))
            print(f"Signed traces matched Rust under {len(PINS)} protocol versions")
    for i, (actual, wanted) in enumerate(zip(observed, expected, strict=True)):
        if actual != wanted:
            raise ValueError((i, actual, wanted))
    print("Signed deploy, transfer, paid revert and final balances matched Rust Blockifier")


if __name__ == "__main__":
    main()
