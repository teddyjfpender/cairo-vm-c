"""Prepare complete SN_MAIN blocks of signed updates and ERC20 transfers.

Select by transaction inputs and parent class bindings. Each block starts
from one snapshot, including explicit zero-valued storage openings. The
worker checks every required key and carries writes between transactions.
"""
import argparse
from pathlib import Path

from prepare import (ACCOUNT, CLASSES, HEIGHTS, PRIME, STRK, TARGET, class_words,
                     envelope_words, load, same)

ETH = "0x49d36570d4e46f48e99674bd3fcc84644ddd6b96f7c741b1562b82f9e004dc7"
ETH_CLASS = "0xb45dbc3714180381c5680e41931172d67194d77d504413465390e0bef194ec"
TRANSFER_ACCOUNT_CLASS = "0x1a736d6ed154502257f02b1ccdf4d9d1089f80811cd6acad48e6b6a9d1f2003"
TRANSFER = "0x83afd3f4caedc6eebf44246fe54e38c95e3179a5ec9ea81740eca5b482d12e"
UPDATE = "0x21f6674fc564e7edede784c6b319e8b0940937be3ece368fe66c02de9a2aad4"
FIXED = {**CLASSES, ETH: ETH_CLASS}
CLASS_ORDER = (CLASSES[ACCOUNT], CLASSES[TARGET], CLASSES[STRK], TRANSFER_ACCOUNT_CLASS, ETH_CLASS)


def account_index(tx, bindings):
    """Recognize complete Cairo 1 call arrays, including every inner call."""
    if (tx["type"], tx["version"]) != ("INVOKE", "0x3"):
        return None
    sender = tx["sender_address"]
    data = tx["calldata"]
    if sender == ACCOUNT:
        if data[:-1] == ["0x1", TARGET, UPDATE, "0x1"]:
            return 0
        return None
    if bindings.get(sender) != TRANSFER_ACCOUNT_CLASS or not data:
        return None
    # A transfer has three arguments (recipient and two amount limbs).
    count = int(data[0], 16)
    if not count or len(data) != 1 + 6 * count:
        return None
    for i in range(1, len(data), 6):
        if data[i] not in (STRK, ETH) or data[i + 1:i + 3] != [TRANSFER, "0x3"]:
            return None
    return 3


def block_words(block, txs, indices, nonces, slots, history):
    addresses = {STRK}  # Every transaction pays fees in STRK.
    for tx, index in zip(txs, indices, strict=True):
        addresses.add(tx["sender_address"])
        addresses.update([TARGET] if index == 0 else tx["calldata"][1::6])
    before = {key: v for key, v in slots.items() if key[0] in addresses}
    same({a for a, _ in before}, addresses, "opened storage contracts")
    previous = nonces.copy()
    yield len(txs)
    for tx, index in zip(txs, indices, strict=True):
        sender = tx["sender_address"]
        nonce = previous[sender]
        yield index
        yield from envelope_words(block, tx, nonce, before)
        yield int(history, 16)
        # Repeated senders advance in input order. The VM shares storage
        # across the whole block, so subsequent envelopes carry no slots.
        previous[sender] = hex(int(nonce, 16) + 1)
        before = {}


def snapshots(archive, execution):
    same(execution["height"], HEIGHTS.start - 1, "initial height")
    reads = {(kind, a, k): v for kind, a, k, v in execution["reads"]}
    same(len(reads), len(execution["reads"]), "unique initial reads")
    bindings = {a: v for (kind, a, k), v in reads.items() if kind == "H" and k == "0x0"}
    nonces = {a: v for (kind, a, k), v in reads.items() if kind == "N" and k == "0x0"}
    slots = {(a, k): v for (kind, a, k), v in reads.items() if kind == "S"}
    parent, root = execution["parent"], execution["root"]
    history = {int(k): h for k, h in archive["history.json"]["hashes"].items()}
    for height in HEIGHTS:
        record = archive[f"{height}.json"]
        block, update = record["block"], record["update"]
        same((block["block_number"], block["starknet_version"], block["l1_da_mode"]),
             (height, "0.14.4", "BLOB"), "block context")
        same((block["parent_hash"], update["old_root"]), (parent, root), f"block {height} parent")
        same({a: bindings[a] for a in FIXED}, FIXED, f"block {height} class hashes")
        txs = [row["transaction"] for row in block["transactions"]]
        same(block["transaction_count"], len(txs), "transaction count")
        indices = [account_index(tx, bindings) for tx in txs]
        if txs and None not in indices:
            yield height, list(block_words(block, txs, indices, nonces, slots, history[height - 10]))

        # Only earlier blocks contribute updates to a snapshot, including
        # those skipped because one or more transactions were unsupported.
        parent, root = block["block_hash"], block["new_root"]
        history[height] = parent
        same((update["block_hash"], update["new_root"]), (parent, root), "state update")
        diff = update["state_diff"]
        for row in diff["deployed_contracts"] + diff["replaced_classes"]:
            bindings[row["address"]] = row["class_hash"]
        for row in diff["nonces"]:
            nonces[row["contract_address"]] = row["nonce"]
        for row in diff["storage_diffs"]:
            for entry in row["storage_entries"]:
                slots[row["address"], entry["key"]] = entry["value"]


def write(directory, path):
    archive, execution = load(directory, "modern"), load(directory, "execution")
    batches = list(snapshots(archive, execution))
    same((len(batches), sum(batch[0] for _, batch in batches)), (44, 57), "blocks and transactions")
    words = [0x534e5634]
    for class_hash in CLASS_ORDER:
        words.append(int(class_hash, 16))
        words.extend(class_words(execution["classes"][class_hash]["class"]))
    words.extend(int(address, 16) for address in (TARGET, STRK, ETH))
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
