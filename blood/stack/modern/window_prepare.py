"""Build authenticated input snapshots for the SN_MAIN 0.14.4 worker.

Full blocks only consume earlier blocks' updates. The optional --tx
debugger also applies the preceding transaction diffs in the selected
block. Neither mode uses a transaction's own trace or receipt as its input.
"""
import argparse
from pathlib import Path

from prepare import GAS, HEIGHTS, PRIME, STRK, class_words, load, same

MAGIC = 0x534e5636
ISOLATED_MAGIC = 0x534e5635


def envelope(block, tx, nonce, slots, history):
    same((tx["type"], tx["version"]), ("INVOKE", "0x3"), "transaction")
    same(tx["nonce"], nonce, "parent nonce")
    same((tx["nonce_data_availability_mode"], tx["fee_data_availability_mode"]),
         ("L1", "L1"), "DA modes")
    same((tx["account_deployment_data"], tx["paymaster_data"]), ([], []), "auxiliary data")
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
    for field in ("signature", "calldata"):
        yield len(tx[field])
        yield from (int(x, 16) for x in tx[field])
    yield int(nonce, 16)
    yield len(slots)
    for (address, key), value in sorted(slots.items()):
        yield from (int(address, 16), int(key, 16), int(value, 16))
    yield int(history, 16)


def initial_state(anchor):
    same(anchor["height"], HEIGHTS.start - 1, "initial height")
    reads = {(kind, a, k): v for kind, a, k, v in anchor["reads"]}
    same(len(reads), len(anchor["reads"]), "unique initial openings")
    bindings = {a: v for (kind, a, k), v in reads.items() if kind == "H" and k == "0x0"}
    nonces = {a: v for (kind, a, k), v in reads.items() if kind == "N" and k == "0x0"}
    slots = {(a, k): v for (kind, a, k), v in reads.items() if kind == "S"}
    same(len(bindings) + len(nonces) + len(slots), len(reads), "supported opening types")
    return bindings, nonces, slots


def apply(diff, bindings, nonces, slots, *, include_aliases=True):
    for key, rows in diff.items():
        if key not in ("storage_diffs", "nonces", "deployed_contracts"):
            same(rows, [], "unsupported change " + key)
    for row in diff["deployed_contracts"]:
        same(bindings[row["address"]], "0x0", "deployment target")
        bindings[row["address"]] = row["class_hash"]
    for row in diff["nonces"]:
        nonces[row["contract_address"]] = row["nonce"]
    for row in diff["storage_diffs"]:
        if not include_aliases and row["address"] == "0x2":
            continue
        for entry in row["storage_entries"]:
            slots[row["address"], entry["key"]] = entry["value"]


def block_words(block, txs, state, history):
    bindings, nonces, slots = state
    words = [len(bindings)]
    for address, class_hash in sorted(bindings.items()):
        words.extend((int(address, 16), int(class_hash, 16)))
    words.append(len(txs))
    previous = nonces.copy()
    for i, tx in enumerate(txs):
        sender = tx["sender_address"]
        nonce = previous[sender]
        words.extend(envelope(block, tx, nonce, {} if i else slots, history))
        previous[sender] = hex(int(nonce, 16) + 1)
    return words


def snapshots(archive, anchor, heights, tx_index=None):
    bindings, nonces, slots = initial_state(anchor)
    if tx_index is None:
        # Opened at the same parent as the account data. The paired
        # verifier authenticates these against the initial Patricia root.
        for key, value in archive["aliases.json"]["aliases"].items():
            slots["0x2", key] = value
        slots["0x2", "0x0"] = archive["history.json"]["alias_counter"]
    parent, root = anchor["parent"], anchor["root"]
    history = {int(k): h for k, h in archive["history.json"]["hashes"].items()}
    for height in HEIGHTS:
        record = archive[f"{height}.json"]
        block, update = record["block"], record["update"]
        same((block["block_number"], block["starknet_version"], block["l1_da_mode"]),
             (height, "0.14.4", "BLOB"), "block context")
        same((block["parent_hash"], update["old_root"]), (parent, root), f"block {height} parent")
        txs = [row["transaction"] for row in block["transactions"]]
        same(block["transaction_count"], len(txs), "transaction count")
        if height in heights:
            state = bindings, nonces, slots
            for class_hash in bindings.values():
                if class_hash != "0x0" and class_hash not in anchor["classes"]:
                    raise ValueError("missing deployed class " + class_hash)
            if tx_index is None:
                yield height, block_words(block, txs, state, history[height - 10])
            else:
                if tx_index != "all" and (len(heights) != 1 or not 0 <= tx_index < len(txs)):
                    raise ValueError("isolation needs one height and a valid transaction index")
                state = bindings.copy(), nonces.copy(), slots.copy()
                for i, tx in enumerate(txs):
                    if i == tx_index or tx_index == "all":
                        yield height, block_words(block, [tx], state, history[height - 10])
                        if i == tx_index:
                            return
                    if i + 1 < len(txs):
                        apply(record["traces"][i]["trace_root"]["state_diff"], *state, include_aliases=False)

        # The block under test is complete before we advance the parent.
        parent, root = block["block_hash"], block["new_root"]
        history[height] = parent
        same((update["block_hash"], update["new_root"]), (parent, root), "state update")
        apply(update["state_diff"], bindings, nonces, slots, include_aliases=tx_index is None)


def write(directory, path, heights=HEIGHTS, tx_index=None):
    archive, anchor = load(directory, "modern"), load(directory, "execution")
    batches = list(snapshots(archive, anchor, heights, tx_index))
    same([n for n, _ in batches], list(heights), "ordered heights")
    write_batches(path, anchor, batches, tx_index is not None)
    return archive, anchor


def write_batches(path, anchor, batches, isolated=False):
    classes = anchor["classes"]
    with path.open("w") as output:
        def emit(words):
            for n in words:
                if type(n) is not int or not 0 <= n < PRIME:
                    raise ValueError("noncanonical image word")
                output.write(f"{n:#x}\n")
        emit([ISOLATED_MAGIC if isolated else MAGIC, int(STRK, 16), len(classes)])
        for key, row in sorted(classes.items(), key=lambda kv: int(kv[0], 16)):
            emit([int(key, 16), int(row["version"] >= [1, 7, 0])])
            emit(class_words(row["class"]))
        emit([len(batches)])
        for _, words in batches:
            emit(words)


def selection(parser):
    parser.add_argument("--height", type=int, action="append", help="select a block (repeatable)")
    parser.add_argument("--tx", "--isolated", type=int, help="isolate one zero-based index at --height")


def select(args):
    heights = sorted(set(args.height)) if args.height else list(HEIGHTS)
    if args.tx is not None and len(heights) != 1:
        raise ValueError("--tx requires one --height")
    if not set(heights) <= set(HEIGHTS):
        raise ValueError("height outside the pinned archive")
    return heights


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixtures", type=Path)
    parser.add_argument("output", type=Path)
    selection(parser)
    args = parser.parse_args()
    write(args.fixtures, args.output, select(args), args.tx)
