"""Check the Rust host adapter against the authenticated mainnet archive.

Run from the repository root after building the three release examples.
The host receives only the parent, classes, headers and transactions.
"""

import argparse
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

import chain
from paired_mainnet import window
from prepare import HEIGHTS, ROOT, load, same, unique


def check_changes(archive, output):
    total = 0
    for height, line in zip(HEIGHTS, output.splitlines(), strict=True):
        number, edits = json.loads(line, object_pairs_hook=unique)
        same(number, height, "host block number")
        actual = {(kind, address, key): value for kind, address, key, value in edits}
        same(len(actual), len(edits), f"unique host changes at {height}")
        expected = window.normalized(archive[f"{height}.json"]["update"]["state_diff"])
        same(actual, expected, f"host state diff at {height}")
        total += len(actual)
    return total


def check(args, directory):
    archive = load(args.fixtures, "modern")
    inputs = chain.inputs(archive, load(args.fixtures, "execution"))
    document = directory / "batch.json"
    image = directory / "batch.words"
    output = directory / "receipts.jsonl"
    document.write_text(json.dumps(inputs, separators=(",", ":")))
    chain.write_image(inputs, image)
    encoded = subprocess.check_output([args.examples / "encode", document])
    if encoded != image.read_bytes():
        raise ValueError("Rust and Python encoded different host inputs")
    with output.open("wb") as sink:
        subprocess.run([ROOT / "build/blood-vm", "chain", image, "fast"], stdout=sink, check=True)
    subprocess.run([args.examples / "replay", image, output], check=True)
    changes = subprocess.check_output([args.examples / "blocks", document, "4"])
    count = check_changes(archive, changes)
    print(f"Verified {count} host changes at {len(HEIGHTS)} heights")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("fixtures", type=Path)
    p.add_argument("examples", type=Path)
    with TemporaryDirectory() as tmp:
        check(p.parse_args(), Path(tmp))
