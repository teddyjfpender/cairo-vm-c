"""Verify the CASM inputs and execute signed V3 transactions in stock Rust Blockifier.

    blood/stack/rust/build-block.sh
    build/sign-block 128 > build/signed128.words
    python3 -B blood/stack/rust/block.py build/signed128.words 2

The corpus uses one hexadecimal felt per line, starting with the transaction
count. Each record contains nonce, signature r and s, calldata length and
calldata. Nonce zero deploys the account. Invokes send one to four transfers
to 0x200 or the wide corpus recipient range 0x1000..0x11ff. A deliberate final overdraw tests whole-multicall rollback.
The initial receipt and balance trace precedes all timed fresh ledgers.
"""
import argparse
import gzip
from hashlib import sha256
from pathlib import Path
import subprocess
import tempfile

from run import FIXTURES, ROOT, SIGNED


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("corpus", type=Path)
    parser.add_argument("rounds", type=int)
    args = parser.parse_args()
    if not 0 <= args.rounds <= 10000:
        parser.error("use 0..10000 timed blocks")
    with tempfile.TemporaryDirectory() as directory:
        paths = []
        for name in ("account", "token"):
            path = Path(directory) / f"{name}.casm.json"
            data = gzip.decompress((SIGNED / (path.name + ".gz")).read_bytes())
            if sha256(data).hexdigest() != FIXTURES[name]:
                raise ValueError(f"unexpected {name} CASM digest")
            path.write_bytes(data)
            paths.append(path)
        subprocess.run([ROOT / "build/block-peer", *paths, args.corpus,
                        str(args.rounds)], check=True)


if __name__ == "__main__":
    main()
