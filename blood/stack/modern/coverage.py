"""Check one signed update per height, including isolated transactions from mixed blocks.

This is a functional test. It does not time a block or measure throughput.
"""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from check import expected, verify
from prepare import ACCOUNT, HEIGHTS, ROOT, load, same, snapshots, unique, write


def check(directory, image, binary):
    archive, heights = write(directory, image, isolated=True)
    history = {int(k): v for k, v in archive["history.json"]["hashes"].items()}
    history.update({h: archive[f"{h}.json"]["block"]["block_hash"] for h in HEIGHTS})
    wants = []
    for h in heights:
        rec = archive[f"{h}.json"]
        i, = (j for j, row in enumerate(rec["block"]["transactions"])
              if row["transaction"]["sender_address"] == ACCOUNT)
        wants.append(expected(rec, history, i))
    reference = None
    for mode in ("fast", "ref"):
        data = subprocess.check_output([binary, "modern", image, "0", mode])
        records = [json.loads(line, object_pairs_hook=unique) for line in data.splitlines()]
        for row, want in zip(records, wants, strict=True):
            # Only the 31 single-transaction blocks have a C hole oracle.
            if row["holes"] not in (41, 42):
                raise ValueError("unexpected memory holes")
            verify(row, dict(want, holes=row["holes"]))
        if reference is not None:
            same(data, reference, "deterministic results across modes")
        reference = data
    print(f"Verified {len(records)} isolated updates with {sum(r['ec_op'] for r in records)} EC_OP.")

    # Mutate one input in the first snapshot and retain all other inputs.
    # In particular, changed calldata must invalidate the account signature.
    source = image.read_text().splitlines()
    batches = list(snapshots(archive, load(directory, "execution"), isolated=True))
    start = len(source) - sum(len(batch) for _, batch in batches)
    for label, offset in (("nonce", 7), ("signature", 15), ("bound", 11), ("calldata", 22)):
        invalid = list(source)
        invalid[start + offset] = hex(int(invalid[start + offset], 16) ^ 1)
        image.write_text("\n".join(invalid) + "\n")
        for mode in ("fast", "ref"):
            p = subprocess.run([binary, "modern", image, "0", mode], capture_output=True)
            if p.returncode != 2 or p.stdout or b"modern fault" not in p.stderr:
                raise ValueError(f"{mode} failed to reject {label}: {p.returncode} {p.stderr[:256]!r}")
    print("Both modes rejected altered nonce, signature, resource bound and calldata.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixtures", type=Path)
    parser.add_argument("--blood", type=Path, default=ROOT / "build/blood-vm")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        check(args.fixtures, Path(tmp) / "modern.words", args.blood)
