"""Prepare a continuous SN_MAIN 0.14.4 Invoke V3 chain from one parent.

    python3 blood/stack/modern/chain.py ../pvdata/fixtures build/chain.words
    python3 blood/stack/modern/chain.py ../pvdata/fixtures build/prefix.words --prefix 3 --export build/input.json
    python3 blood/stack/modern/chain.py --json build/input.json build/import.words

The portable JSON contains chain_id, parent, classes and blocks. Parent
contains height, hash, ten history hashes keyed by decimal height, and reads
of the form [kind, address, key, value]. H and N use key 0x0. S includes
the alias table and counter at 0x2. Classes map hash to {version, class}
with the Sierra version triple and compiled CASM. Blocks contain header
context and raw RPC transaction bodies. Use --export for a complete example.

Imported classes, header hashes and parent openings must be authenticated by
the caller. This adapter checks shape, bounds, continuity and sender nonces.
It never applies a state update or supplies execution results to the worker.
"""
import argparse
import json
from pathlib import Path
from tempfile import NamedTemporaryFile

from prepare import GAS, HEIGHTS, PRIME, STRK, class_words, load, same, unique
from window_prepare import block_words

MAGIC = 0x534e5637
PATRICIA = 1 << 251
U64 = 1 << 64
BLOCK = ("block_number", "block_hash", "parent_hash", "timestamp", "sequencer_address",
         "starknet_version", "l1_da_mode", "transaction_count")
TX = ("type", "version", "sender_address", "nonce", "tip", "signature", "calldata",
      "nonce_data_availability_mode", "fee_data_availability_mode", "paymaster_data",
      "account_deployment_data", "resource_bounds")


def fields(obj, names, label):
    if not isinstance(obj, dict) or obj.keys() != set(names):
        raise ValueError(f"unexpected {label} fields")


def number(value, end=U64):
    if type(value) is not int or not 0 <= value < end:
        raise ValueError(f"expected an unsigned integer below {end}")
    return value


def felt(value, end=PRIME):
    if type(value) is not str or not 3 <= len(value) <= 65 or hex(int(value, 16)) != value:
        raise ValueError("noncanonical felt")
    return number(int(value, 16), end)


def vector(value, maximum, minimum=0):
    if type(value) is not list or not minimum <= len(value) <= maximum:
        raise ValueError(f"expected a list of length {minimum}..{maximum}")
    return value


def inputs(archive, anchor, prefix=None):
    """Project only initial data, headers and transactions from the pinned fixtures."""
    count = len(HEIGHTS) if prefix is None else prefix
    if not 1 <= count <= len(HEIGHTS):
        raise ValueError("prefix outside the pinned window")
    history, aliases = archive["history.json"], archive["aliases.json"]
    same(anchor["height"], HEIGHTS.start - 1, "initial height")
    same(aliases["height"], anchor["height"], "alias height")
    same(history["root"], anchor["root"], "history root")
    reads = list(anchor["reads"])
    reads.extend(["S", "0x2", k, v] for k, v in aliases["aliases"].items())
    reads.append(["S", "0x2", "0x0", history["alias_counter"]])
    parent = dict(height=anchor["height"], hash=anchor["parent"], history=history["hashes"], reads=reads)
    classes = {h: {"version": row["version"], "class": row["class"]}
               for h, row in anchor["classes"].items()}
    blocks = []
    for height in HEIGHTS[:count]:
        block = archive[f"{height}.json"]["block"]
        row = {k: block[k] for k in BLOCK}
        for k in GAS:
            row[k + "_price"] = {"price_in_fri": block[k + "_price"]["price_in_fri"]}
        row["transactions"] = [item["transaction"] for item in block["transactions"]]
        blocks.append(row)
    return dict(chain_id="SN_MAIN", parent=parent, classes=classes, blocks=blocks)


def openings(parent, classes):
    fields(parent, ("height", "hash", "history", "reads"), "parent")
    height = number(parent["height"])
    if height < 9:
        raise ValueError("initial parent needs ten history hashes")
    fields(parent["history"], map(str, range(height - 9, height + 1)), "history")
    history = {int(k): v for k, v in parent["history"].items()}
    if any(not felt(v) for v in history.values()):
        raise ValueError("empty history hash")
    same(history[height], parent["hash"], "initial parent hash")
    bindings, nonces, slots = {}, {}, {}
    for row in vector(parent["reads"], 8192 + 8192 + 32768):
        kind, address, key, value = vector(row, 4, 4)
        felt(address, PATRICIA)
        felt(key, PATRICIA)
        felt(value, U64 if kind == "N" else PRIME)
        if kind == "S":
            target, index = slots, (address, key)
        elif kind in ("H", "N") and key == "0x0":
            target, index = (bindings if kind == "H" else nonces), address
        else:
            raise ValueError("unsupported opening")
        if index in target:
            raise ValueError("duplicate parent opening")
        target[index] = value
    if len(slots) > 32768 or len(bindings) > 8192 or len(nonces) > 8192:
        raise ValueError("parent exceeds worker capacity")
    if bindings.get(STRK, "0x0") == "0x0" or set(bindings.values()) - {"0x0"} - classes.keys():
        raise ValueError("missing STRK binding or class")
    if ("0x2", "0x0") not in slots:
        raise ValueError("missing alias counter")
    counter = felt(slots["0x2", "0x0"], PATRICIA) or 128
    if counter < 128:
        raise ValueError("alias counter below 128")
    taken = set()
    for (address, key), value in slots.items():
        if address == "0x2" and key != "0x0" and value != "0x0":
            if not 128 <= int(value, 16) < counter or value in taken:
                raise ValueError("invalid or duplicate existing alias")
            taken.add(value)
    return bindings, nonces, slots, history


def validate_tx(tx):
    fields(tx, TX, "transaction")
    felt(tx["sender_address"], PATRICIA)
    felt(tx["nonce"], U64 - 1)
    felt(tx["tip"], 1 << 63)
    fields(tx["resource_bounds"], GAS, "resource bounds")
    for k in GAS:
        bounds = tx["resource_bounds"][k]
        fields(bounds, ("max_amount", "max_price_per_unit"), k)
        felt(bounds["max_amount"], 1 << 32)
        felt(bounds["max_price_per_unit"], 1 << 63)
    for k in ("signature", "calldata"):
        for value in vector(tx[k], 4096):
            felt(value)


def validate_class(casm):
    names = {"bytecode", "hints", "entry_points_by_type", "prime"}
    fields(casm, names | ({"bytecode_segment_lengths", "compiler_version"} & casm.keys()), "CASM")
    same(casm["prime"], hex(PRIME), "CASM prime")
    size = len(vector(casm["bytecode"], 1_000_000, 1))
    entries = casm["entry_points_by_type"]
    fields(entries, ("CONSTRUCTOR", "EXTERNAL", "L1_HANDLER"), "entry point groups")
    if sum(len(vector(g, 1024)) for g in entries.values()) > 1024:
        raise ValueError("too many entry points")
    for group in entries.values():
        for entry in group:
            fields(entry, ("selector", "offset", "builtins"), "entry point")
            felt(entry["selector"])
            number(entry["offset"], size)
            vector(entry["builtins"], 8)
    previous = total = 0
    for row in vector(casm["hints"], 100_000):
        pc, hints = vector(row, 2, 2)
        total += len(vector(hints, 100_000))
        if number(pc, size) < previous or total > 100_000:
            raise ValueError("invalid CASM hint order or count")
        previous = pc


def words(document):
    fields(document, ("chain_id", "parent", "classes", "blocks"), "chain")
    same(document["chain_id"], "SN_MAIN", "chain id")
    parent, classes = document["parent"], document["classes"]
    if not isinstance(classes, dict) or not 1 <= len(classes) <= 512:
        raise ValueError("invalid class count")
    bindings, nonces, slots, history = openings(parent, classes)
    blocks = vector(document["blocks"], 1024, 1)
    yield from (MAGIC, int(STRK, 16), len(classes))
    for key in sorted(classes, key=felt):
        if not felt(key):
            raise ValueError("zero class hash")
        row = classes[key]
        fields(row, ("version", "class"), "class")
        version = [number(v) for v in vector(row["version"], 3, 3)]
        validate_class(row["class"])
        yield from (int(key, 16), int(version >= [1, 7, 0]))
        yield from class_words(row["class"])
    yield len(nonces)
    for address in sorted(nonces, key=felt):
        yield from (int(address, 16), int(nonces[address], 16))
    yield len(blocks)
    timestamp = 0
    for i, block in enumerate(blocks):
        fields(block, (*BLOCK, "transactions", *(k + "_price" for k in GAS)), "block")
        height = parent["height"] + 1 + i
        same(number(block["block_number"]), height, "height")
        same(block["parent_hash"], history[height - 1], f"parent hash at {height}")
        same((block["starknet_version"], block["l1_da_mode"]), ("0.14.4", "BLOB"), "block profile")
        if not felt(block["block_hash"]) or number(block["timestamp"]) < timestamp:
            raise ValueError(f"invalid hash or decreasing timestamp at {height}")
        timestamp = block["timestamp"]
        felt(block["sequencer_address"], PATRICIA)
        for k in GAS:
            price = block[k + "_price"]
            fields(price, ("price_in_fri",), k + " price")
            if not felt(price["price_in_fri"], 1 << 63):
                raise ValueError("zero gas price")
        txs = vector(block["transactions"], 1024, 1)
        same(number(block["transaction_count"]), len(txs), "transaction count")
        for tx in txs:
            validate_tx(tx)
            if tx["sender_address"] not in nonces:
                raise ValueError("missing initial nonce")
        # block_words checks each declared nonce against the expected value,
        # including repeated senders within this block. Keep the same sequence
        # across heights, including transactions that pay for a revert.
        if slots.get(("0x1", hex(height - 10)), "0x0") != "0x0":
            raise ValueError("delayed hash slot already occupied")
        state = (bindings, nonces, slots) if i == 0 else ({}, nonces, {})
        yield from block_words(block, txs, state, history[height - 10])
        for tx in txs:
            sender = tx["sender_address"]
            nonces[sender] = hex(int(nonces[sender], 16) + 1)
        history[height] = block["block_hash"]


def write_image(document, path):
    # Never leave a partial worker image when a later block is invalid.
    output = NamedTemporaryFile("w", dir=path.parent, delete=False)
    tmp = Path(output.name)
    try:
        with output:
            for n in words(document):
                output.write(f"{number(n, PRIME):#x}\n")
        tmp.replace(path)
    finally:
        tmp.unlink(missing_ok=True)


def reject_constant(value):
    raise ValueError(f"invalid JSON number {value}")


def write(directory, path, prefix=None):
    archive, anchor = load(directory, "modern"), load(directory, "execution")
    write_image(inputs(archive, anchor, prefix), path)
    return archive, anchor


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("source", type=Path, help="fixtures directory, or JSON file with --json")
    parser.add_argument("output", type=Path)
    parser.add_argument("--json", action="store_true", help="use a standalone parent and blocks JSON file")
    parser.add_argument("--prefix", type=int, help="take the first N blocks")
    parser.add_argument("--export", type=Path, help="also save portable receipt-free JSON")
    args = parser.parse_args()
    paths = [args.source, args.output] + ([args.export] if args.export else [])
    if len(set(p.resolve() for p in paths)) != len(paths):
        parser.error("source, worker image and optional export must be distinct paths")
    if args.json:
        data = json.loads(args.source.read_text(), object_pairs_hook=unique, parse_constant=reject_constant)
        if args.prefix is not None:
            if not 1 <= args.prefix <= len(data["blocks"]):
                parser.error("prefix outside the supplied chain")
            data["blocks"] = data["blocks"][:args.prefix]
    else:
        data = inputs(load(args.source, "modern"), load(args.source, "execution"), args.prefix)
    write_image(data, args.output)
    if args.export:
        with args.export.open("w") as stream:
            json.dump(data, stream, separators=(",", ":"))
            stream.write("\n")
