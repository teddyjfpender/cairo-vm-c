"""Prepare the 31 single-transaction blocks in the pinned 0.14.4 window.

The executable receives CASM, transaction envelopes, block context and the
three contracts' pre-state. Traces and current receipts never enter the image.
"""
import argparse
import gzip
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "blood"))
from stack.prepare import PRIME, class_words

DIGESTS = {
    "modern": "b3fad33878181f949c7ead5799ddb420bee7831aecffd5b6620a0f2943665ac0",
    "execution": "4b20af9c74d04c52fe3cc40aaab3e0af9d5d36cab135aa7478713f4ae9e5a41d",
}
HEIGHTS = range(20_061_000, 20_061_100)
# Address -> class in image order. Verify these against the initial H reads
# and recheck the bindings after applying the preceding blocks' updates.
ACCOUNT = "0x1e806da524dde39ab2cbca7e2dc78bee051582eea5c32a1b7bfe9396e395841"
TARGET = "0x70512324327cca23545ba071b3675a53bc84376a60632a33eb8af7edb76db81"
STRK = "0x4718f5a0fc34cc1af16a1cdee98ffb20c31f5cd61d6ab07201858f4287c938d"
CLASSES = {
    ACCOUNT: "0x540d7f5ec7ecf317e68d48564934cb99259781b1ee3cedbbc37ec5337f8e688",
    TARGET: "0x13e959ac41fc1deeadf5f46d2c3fcc5eb9fc7b4251a9237177eb9f31aaf8561",
    STRK: "0x2e77ee61d4df3d988ee1f42ea5442e913862cc82c2584d212ecda76666498fc",
}
GAS = ("l1_gas", "l2_gas", "l1_data_gas")


def same(got, wanted, label):
    if got != wanted:
        raise ValueError(f"{label}: {got!r} != {wanted!r}")


def unique(pairs):
    obj = dict(pairs)
    if len(obj) != len(pairs):
        raise ValueError("duplicate JSON key")
    return obj


def load(directory, name):
    data = (directory / f"{name}.json.gz").read_bytes()
    same(hashlib.sha256(data).hexdigest(), DIGESTS[name], name + " digest")
    return json.loads(gzip.decompress(data), object_pairs_hook=unique)


def envelope(block, nonce, slots, index=0):
    tx = block["transactions"][index]["transaction"]
    same(tx["sender_address"], ACCOUNT, "sender")
    same(tx["calldata"][1], TARGET, "callee")
    yield from envelope_words(block, tx, nonce, slots)


def envelope_words(block, tx, nonce, slots):
    same((tx["type"], tx["version"]), ("INVOKE", "0x3"), "transaction")
    same(tx["nonce"], nonce, "pre-state nonce")
    same((tx["nonce_data_availability_mode"], tx["fee_data_availability_mode"]),
         ("L1", "L1"), "DA modes")
    same((tx["account_deployment_data"], tx["paymaster_data"]), ([], []), "auxiliary data")
    same(len(tx["signature"]), 2, "signature length")
    yield block["block_number"]
    yield block["timestamp"]
    yield int(block["sequencer_address"], 16)
    for kind in GAS:
        yield int(block[kind + "_price"]["price_in_fri"], 16)
    for key in ("sender_address", "nonce", "tip"):
        yield int(tx[key], 16)
    for kind in GAS:
        bounds = tx["resource_bounds"][kind]
        yield int(bounds["max_amount"], 16)
        yield int(bounds["max_price_per_unit"], 16)
    yield from (int(x, 16) for x in tx["signature"])
    yield len(tx["calldata"])
    yield from (int(x, 16) for x in tx["calldata"])
    yield int(nonce, 16)
    if len(slots) >= 2048:
        raise ValueError("storage capacity exceeded")
    yield len(slots)
    for (address, key), value in sorted(slots.items()):
        yield from (int(address, 16), int(key, 16), int(value, 16))


def snapshots(archive, execution, *, isolated=False):
    same(execution["height"], HEIGHTS.start - 1, "initial height")
    reads = {(kind, address, key): v for kind, address, key, v in execution["reads"]}
    same(len(reads), len(execution["reads"]), "unique initial reads")
    bindings = {a: reads["H", a, "0x0"] for a in CLASSES}
    same(bindings, CLASSES, "initial class hashes")
    nonce = reads["N", ACCOUNT, "0x0"]
    slots = {(a, k): v for (kind, a, k), v in reads.items() if kind == "S" and a in CLASSES}
    parent, root = execution["parent"], execution["root"]
    history = {int(k): h for k, h in archive["history.json"]["hashes"].items()}
    for height in HEIGHTS:
        record = archive[f"{height}.json"]
        block, update = record["block"], record["update"]
        same((block["block_number"], block["starknet_version"], block["l1_da_mode"]),
             (height, "0.14.4", "BLOB"), "block context")
        same((block["parent_hash"], update["old_root"]), (parent, root), f"block {height} parent")
        same(block["transaction_count"], len(block["transactions"]), "transaction count")
        if isolated or block["transaction_count"] == 1:
            same(bindings, CLASSES, f"block {height} class hashes")
            if isolated:
                # For the supplemental per-transaction check, earlier
                # transactions in a mixed block may have paid the same
                # sequencer. Never apply the target transaction's diff.
                index, = (i for i, row in enumerate(block["transactions"])
                          if row["transaction"]["sender_address"] == ACCOUNT)
                before = dict(slots)
                for trace in record["traces"][:index]:
                    diff = trace["trace_root"]["state_diff"]
                    for group in diff["storage_diffs"]:
                        if group["address"] in CLASSES:
                            for entry in group["storage_entries"]:
                                before[group["address"], entry["key"]] = entry["value"]
                    if any(row["contract_address"] == ACCOUNT for row in diff["nonces"]):
                        raise ValueError("unexpected earlier nonce change")
                    if diff["deployed_contracts"] or diff["replaced_classes"]:
                        raise ValueError("unexpected earlier class change")
            else:
                before, index = slots, 0
            yield height, [*envelope(block, nonce, before, index), int(history[height - 10], 16)]
        history[height] = block["block_hash"]
        # Apply only after taking the input snapshot, including blocks not
        # selected for execution. Preserve explicit zeroes and newly seen keys.
        parent, root = block["block_hash"], block["new_root"]
        same((update["block_hash"], update["new_root"]), (parent, root), "state update")
        diff = update["state_diff"]
        for row in diff["deployed_contracts"] + diff["replaced_classes"]:
            if row["address"] in CLASSES:
                bindings[row["address"]] = row["class_hash"]
        for row in diff["nonces"]:
            if row["contract_address"] == ACCOUNT:
                nonce = row["nonce"]
        for row in diff["storage_diffs"]:
            address = row["address"]
            if address in CLASSES:
                for entry in row["storage_entries"]:
                    slots[address, entry["key"]] = entry["value"]


def write(directory, path, *, isolated=False):
    archive, execution = load(directory, "modern"), load(directory, "execution")
    batches = list(snapshots(archive, execution, isolated=isolated))
    same(len(batches), 100 if isolated else 31, "snapshot count")
    words = [0x534e5633]
    for address, class_hash in CLASSES.items():
        words.append(int(address, 16))
        words.append(int(class_hash, 16))
        words.extend(class_words(execution["classes"][class_hash]["class"]))
    words.append(len(batches))
    for _, batch in batches:
        words.extend(batch)
    if any(type(n) is not int or not 0 <= n < PRIME for n in words):
        raise ValueError("noncanonical image word")
    path.write_text("".join(f"{n:#x}\n" for n in words))
    return archive, [height for height, _ in batches]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixtures", type=Path, help="directory with modern.json.gz and execution.json.gz")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    write(args.fixtures, args.output)
