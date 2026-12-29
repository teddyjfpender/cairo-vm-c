"""Report coverage on the separate 1,000-height Lean accounts capture.

Run from the repository root. This is an untimed snapshot diagnostic.
A failure on one block never changes the next block's reference parent.
No traces, receipts or updates from the current height enter execution.
The report exits 1 for incomplete coverage, 2 for verifier disagreement.
"""
import argparse
from collections import Counter
import gzip
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory

from prepare import HEIGHTS, ROOT, load, same, unique
from window_check import expected, verify, worker
from window_prepare import apply, block_words, initial_state, write_batches

PINS = {
    "20061000-20061999.json.gz": "8666383d4e7c04946d1100e4f91c218b0112c47b597c6756ec0769871d6434a7",
    "prestate/inputs.json.gz": "8443a4123a21b0f4b9bc36790ea399b0d77c999ca4f4a9e2581a8ac930d86326",
    "accounts/inputs.delta.json.gz": "a58596e49f0d73d83a07a3ab66b9d6586655499e632cb9f6a29381f4b1ebfd7c",
}


def pinned(directory, name):
    data = (directory / name).read_bytes()
    same(sha256(data).hexdigest(), PINS[name], name)
    return json.loads(gzip.decompress(data), object_pairs_hook=unique)


def corpus(fixtures):
    history = load(fixtures, "modern")["history.json"]
    source = fixtures / "windows"
    capture = pinned(source, "20061000-20061999.json.gz")
    base = pinned(source, "prestate/inputs.json.gz")
    delta = pinned(source, "accounts/inputs.delta.json.gz")
    same(len(capture["blocks"]), 1000, "capture length")
    same(bool(base["classes"].keys() & delta["classes"].keys()), False, "duplicate class")
    classes = {**base["classes"], **delta["classes"]}
    legacy = set(base["legacy"]) | set(delta["legacy"])
    same({k for k, v in classes.items() if "bytecode" not in v["class"]}, legacy, "legacy registry")
    # Retain the actual bindings. Looking up legacy code must fail until
    # the unified driver can execute it. Never substitute another class.
    modern = {k: v for k, v in classes.items() if k not in legacy}
    anchor = dict(height=HEIGHTS.start - 1, classes=modern, reads=base["reads"] + delta["reads"])
    return capture["blocks"], history, anchor, legacy


def invoked(value):
    if isinstance(value, dict):
        if "class_hash" in value and "entry_point_selector" in value:
            yield value["class_hash"]
        for child in value.values():
            yield from invoked(child)
    elif isinstance(value, list):
        for child in value:
            yield from invoked(child)


def failure(fault, trace, legacy):
    code = fault["fault"]
    if code == 4 and legacy.intersection(invoked(trace)):
        return "missing with legacy class in trace"
    if code == 8:
        return "unsupported instruction extension"
    if code == 9:
        return "execution limit"
    if code == 13:
        op = int(fault["op"], 16).to_bytes(32, "big").lstrip(b"\0")
        if op.startswith((b"Secp256k1", b"Secp256r1")):
            return "unsupported curve syscall"
        if op == b"Sha256ProcessBlock":
            return "unsupported SHA256 syscall"
    return f"fault {code}"


def check_group(binary, image, anchor, batch, legacy, workers, counts, failed):
    # Omit alias allocation in this diagnostic. The wide capture has no
    # exhaustive prior openings for the alias map. Delayed hashes remain.
    write_batches(image, anchor, [(h, words) for h, words, _, _ in batch], isolated=True)
    with worker(binary, image, 1, "ref") as reference, worker(binary, image, 1, "fast", workers) as fast:
        for index, (height, _, record, delayed) in enumerate(batch):
            size = record["block"]["transaction_count"]
            rows, _, fault = fast(index, size)
            control, _, other = reference(index, size)
            if json.dumps((rows, fault)) != json.dumps((control, other)):
                raise ValueError(f"mode disagreement at {height}")
            reason = None
            if fault is not None:
                reason = failure(fault, record["traces"][fault["tx"]], legacy)
            for i, row in enumerate(rows):
                want = expected(record, i, delayed if i == 0 else None)
                try:
                    verify(row, want)
                except ValueError as exc:
                    raise ValueError(f"receipt mismatch at {height}, transaction {i}") from exc
            counts["verified_receipts_including_prefixes"] += len(rows)
            if reason:
                failed[height] = reason
            else:
                same(len(rows), size, f"coverage at {height}")
                counts["complete_blocks"] += 1
                counts["complete_outside_primary_window"] += int(height not in HEIGHTS)
                counts["transactions_in_complete_blocks"] += size


def coverage(fixtures, binary, workers, tmp):
    records, history, anchor, legacy = corpus(fixtures)
    hashes = {int(k): v for k, v in history["hashes"].items()}
    root = history["root"]
    state = initial_state(anchor)
    counts = Counter(complete_blocks=0, complete_outside_primary_window=0, transactions_in_complete_blocks=0,
                     verified_receipts_including_prefixes=0)
    failed = {}
    batch = []
    for i, record in enumerate(records):
        h = HEIGHTS.start + i
        block, update = record["block"], record["update"]
        same((block["block_number"], block["parent_hash"], update["old_root"]),
             (h, hashes[h - 1], root), f"continuity at {h}")
        same((block["block_hash"], block["new_root"]), (update["block_hash"], update["new_root"]),
             f"header and update at {h}")
        same((block["starknet_version"], block["l1_da_mode"]), ("0.14.4", "BLOB"), "profile")
        txs = [pair["transaction"] for pair in block["transactions"]]
        same((len(txs), len(record["traces"])), (block["transaction_count"],) * 2, "envelope count")
        counts["blocks_outside_primary_window"] += int(h not in HEIGHTS)
        counts["transactions"] += len(txs)
        if any(tx["type"] != "INVOKE" for tx in txs):
            failed[h] = "unsupported envelope"
        else:
            batch.append((h, block_words(block, txs, state, hashes[h - 10]), record, hashes[h - 10]))
        # The image is materialized before applying this height's changes.
        apply(update["state_diff"], *state, include_aliases=False)
        hashes[h], root = block["block_hash"], block["new_root"]
        if len(batch) == 64 or (batch and i + 1 == len(records)):
            check_group(binary, tmp / "group.words", anchor, batch, legacy, workers, counts, failed)
            batch.clear()
    same(counts["transactions"], 3161, "transaction coverage")
    same(counts["complete_blocks"] + len(failed), len(records), "block coverage")
    return dict(counts, blocks=len(records), alias_finalization=False, root_verification=False,
                workers=workers, inputs=PINS, binary_sha256=sha256(binary.read_bytes()).hexdigest(),
                incomplete=Counter(failed.values()), failed_heights=dict(sorted(failed.items())))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("fixtures", type=Path)
    p.add_argument("--blood", type=Path, default=ROOT / "build/blood-vm")
    p.add_argument("--workers", type=int, choices=range(1, 9), default=4)
    p.add_argument("--json", type=Path)
    args = p.parse_args()
    try:
        with TemporaryDirectory() as td:
            report = coverage(args.fixtures, args.blood, args.workers, Path(td))
    except ValueError as error:
        p.error(str(error))
    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + "\n")
    print(f"{report['complete_blocks']}/{report['blocks']} complete snapshots, "
          f"{report['transactions_in_complete_blocks']}/{report['transactions']} transactions in complete blocks")
    print("Incomplete heights by cause", dict(report["incomplete"]))
    raise SystemExit(int(bool(report["failed_heights"])))
