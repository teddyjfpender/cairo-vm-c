"""Fetch a pinned Invoke V3 continuation, or load its verified parent openings.

The downloaded state updates are only expectations. Every extra storage
value comes from a Patricia read at the original archive's parent height.
"""
from collections import defaultdict
from hashlib import sha256
import json
from pathlib import Path

import rpc


FIRST, LAST = 20061100, 20061150
PARENT = 20060999
FINAL = "0x62f81566fb86e9ea7b4ce12d0856f0c3d0d120897b88c211d8ba445199bcb0"
# The Sierra version comes from the first three getClass program words.
# Pin the full CASM including hints, separately from the V2 hash in the trie.
CLASSES = {
    "0x12276b8ff0f4c1f5c3a087ddc53a263fda97a5ee784f66bcda65467be5a98c":
        ([1, 7, 0], "b8258c2ed9eea4eb416ecac1918b6dcd4f90540978a2d4f1e79028c6b3dab6cc"),
    "0x173b0607daaec6f41b2daf8ad9894125af2c0df232944d1d81115373f128ad2":
        ([1, 9, 0], "782901e047e5f2be32532a522b1fbfc8fe1e27768f58057ac4fafee77af5d987"),
    "0x4f9849485e35f4a1c57d69b297feda94e743151f788202a6d731173babf4aec":
        ([1, 4, 0], "b1400f77ca77cc9f76e3c45b8bd63daebe0935e788e11e4af5e0821f01812246"),
    "0x58fde62cfd5d3bbe0ab863d752fc038fde5eb2e902e32c0eda866a3987f25c7":
        ([1, 10, 0], "2ecfd35d437bddc38fe3d6578f414e790a3c2ca941a92076e8a271106b0702df"),
    "0x6b5cb575a1830d6079fa45dd8067c37c700ef25d9e71d92a27b1a5f0bb1a4b":
        ([1, 7, 0], "75a3f2a2b9d38669032a6112d3ec4aea6cec1b9e1e2f4f965de000f52a93917f"),
    "0xd632f69c8e02ea43f1d8a7c3eb441c67eb935f460c02e3860f7c410115d10f":
        ([1, 9, 0], "2fc8c0fa879a6960e595c7b9fd3415d15d4bfd9b2da1293270d20cab16b6e576"),
}


def load(path):
    return json.loads(path.read_bytes(), object_pairs_hook=rpc.unique)


def requests():
    # Only addresses and slot keys, no read values, writes or receipts.
    spec = load(Path(__file__).with_name("continuation-keys.json"))
    return openings(spec, FIRST, LAST, PARENT, CLASSES)


def openings(spec, first, last, parent, classes):
    keys = spec["reads"].copy()
    keys["0x1"] = [hex(n - 10) for n in range(first, last + 1)]
    targets = [(a, k) for a, slots in keys.items() for k in slots or [None]]
    siblings = [dict(contract_address=a, storage_keys=ks)
                for a, ks in spec["deletion_siblings"].items()]
    for pos in range(0, len(targets), 40):
        batch = defaultdict(list)
        for a, k in targets[pos:pos+40]:
            slots = batch[a]
            if k is not None:
                slots.append(k)
        paths = [dict(contract_address=a, storage_keys=ks) for a, ks in batch.items() if ks]
        yield (f"proof-{pos}.json", ("getStorageProof", {"block_number": parent},
                                     list(classes) if pos == 0 else [], list(batch), paths))
    # Deletions can collapse a branch. The Patricia updater needs the
    # surviving sibling's preimage to compress its edge. Neither executor
    # receives the values along these extra paths.
    if siblings:
        yield "siblings.json", ("getStorageProof", {"block_number": parent}, [], [], siblings)


def digest(casm):
    encoded = json.dumps(casm, sort_keys=True, separators=(",", ":")).encode()
    return sha256(encoded).hexdigest()


def capture(directory):
    rpc.capture(directory, FIRST, LAST)
    for h, (_, expected) in CLASSES.items():
        path = directory / f"{h}.casm.json"
        if path.exists():
            continue
        # RPC backends can serve different compiler versions and even
        # different hints for the same bytecode. Use only the pinned image.
        for _ in range(10):
            casm, = rpc.read([("getCompiledCasm", h)])
            if digest(casm) == expected:
                with path.open("x") as out:
                    json.dump(casm, out, separators=(",", ":"))
                break
        else:
            raise ValueError(f"RPC did not serve pinned class {h}")
    capture_proofs(directory, requests())


def capture_proofs(directory, queries):
    for name, query in queries:
        path = directory / name
        if not path.exists():
            result, = rpc.read([query])
            with path.open("x") as out:
                json.dump(result, out, separators=(",", ":"))


def felt(value):
    n = int(value, 16)
    if not 0 <= n < 2**251 + 17 * 2**192 + 1 or value != hex(n):
        raise ValueError("noncanonical Patricia field")
    return n


def add_nodes(target, rows):
    for row in rows:
        node = row["node"]
        if "length" in node:
            length = node["length"]
            if type(length) is not int or not 1 <= length <= 251:
                raise ValueError("bad Patricia edge length")
            x, y = node["child"], node["path"]
        else:
            length, x, y = 0, node["left"], node["right"]
        if target.add(length, felt(x), felt(y)) != felt(row["node_hash"]):
            raise ValueError("Patricia node hash mismatch")


def include(tree, parent, query, proof):
    expected = dict(block_hash=parent, contracts_tree_root=hex(tree.contracts),
                    classes_tree_root=hex(tree.classes))
    if proof["global_roots"] != expected:
        raise ValueError("wrong parent for additional openings")
    contracts = proof["contracts_proof"]
    add_nodes(tree.class_nodes, proof["classes_proof"])
    add_nodes(tree.nodes, contracts["nodes"])
    if len(proof["contracts_storage_proofs"]) != len(query[4]):
        raise ValueError("wrong number of storage proof groups")
    for nodes in proof["contracts_storage_proofs"]:
        add_nodes(tree.nodes, nodes)
    for a, row in zip(query[3], contracts["contract_leaves_data"], strict=True):
        # No row for a contract that does not exist. The read below proves that.
        leaf = tuple(felt(row[k]) if row else 0 for k in ("class_hash", "storage_root", "nonce"))
        if (tree.nodes.read(tree.contracts, "contracts", felt(a)) != tree.leaf(*leaf)
                or tree.accounts.setdefault(a, leaf) != leaf):
            raise ValueError(f"unverified contract leaf {a}")
    for group in query[4]:
        a = group["contract_address"]
        for k in group["storage_keys"]:
            value = tree.nodes.read(tree.accounts[a][1], a, felt(k))
            # Sibling-only proofs have no requested contract leaves.
            # The caller reads the delayed hash slots for both windows.
            if query[3] and a != "0x1":
                yield ["S", a, k, hex(value)]


def extend(directory, tree, seed, modern):
    blocks(directory, modern, FIRST, LAST, FINAL)
    for h, (version, expected) in CLASSES.items():
        casm = load(directory / f"{h}.casm.json")
        if h in seed["classes"] or digest(casm) != expected:
            raise ValueError(f"duplicate or unrecognized class {h}")
        seed["classes"][h] = {"class": casm, "version": version}
    for name, query in requests():
        seed["reads"].extend(include(tree, seed["parent"], query, load(directory / name)))


def blocks(directory, modern, first, last, final):
    for height in range(first, last + 1):
        data = load(directory / f"{height}.json")
        block = data["block"]
        if block["starknet_version"] != "0.14.4" or block["block_number"] != height:
            raise ValueError(f"wrong block or version at {height}")
        for row in block["transactions"]:
            tx = row["transaction"]
            if (tx["type"], tx["version"], row["receipt"]["type"]) != ("INVOKE", "0x3", "INVOKE"):
                raise ValueError(f"unsupported transaction or receipt at {height}")
        modern[f"{height}.json"] = data
    if block["block_hash"] != final:
        raise ValueError("wrong continuation tip")


if __name__ == "__main__":
    import argparse

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    capture(parser.parse_args().directory)
