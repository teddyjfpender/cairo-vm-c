"""Run the stock Rust Blockifier peer with the same CASM bytes as signed/run.py.

From the repository root, run blood/stack/rust/build.sh, then
python3 -B blood/stack/rust/run.py --rounds 9. The first four JSON lines
are untimed. Each subsequent sample covers another fresh three-transaction batch.
"""

import argparse
import gzip
from hashlib import sha256
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
SIGNED = ROOT / "blockifier/signed"
sys.path.insert(0, str(ROOT))
from blockifier.signed.run import FIXTURES


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rounds", type=int, default=0)
    args = parser.parse_args()
    if not 0 <= args.rounds <= 10000:
        parser.error("use 0..10000 timed batches")
    with tempfile.TemporaryDirectory() as directory:
        paths = []
        for name in ("account", "token"):
            path = Path(directory) / f"{name}.casm.json"
            data = gzip.decompress((SIGNED / (path.name + ".gz")).read_bytes())
            if sha256(data).hexdigest() != FIXTURES[name]:
                raise ValueError(f"unexpected {name} CASM digest")
            path.write_bytes(data)
            paths.append(path)
        subprocess.run([ROOT / "build/signed-blockifier", "--signed", *paths,
                        SIGNED / "vectors.h", str(args.rounds)], check=True)


if __name__ == "__main__":
    main()
