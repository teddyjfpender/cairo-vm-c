"""An independently anchored mainnet window after the Cairo 0 sender at 20,061,151."""
import argparse
from pathlib import Path

import continuation
import rpc


FIRST, LAST = 20061152, 20061199
PARENT = FIRST - 1
ROOT = "0x75a8c7b37e30e1b307e5e978ea833ad2cc07a9da39569ca556f8822ce49b6c1"
FINAL = "0x2f7bb0c3d01ae981e49ec445afe6e9cd9796326dcfb98e503049ba2610be2b8"
# Ten hashes for the delayed system writes, ending at the new parent.
HISTORY = {
    "20061142": "0x619678dfcbdbcb11e571fd3cd4cf43980bcd2c4a1c6576e3176328fc5a9e2c1",
    "20061143": "0x7ea041333483a300b4f1fbee8d345059b671c25de43ac625fc01980b19b3735",
    "20061144": "0x18ef078c2eadde6848a75e87b79a98efb7e5d0707b9a1f660579e92436f5c6d",
    "20061145": "0x50b2015b9e7d8cdce410d025f0aab9f335bf4aa621ec2df7eaff4031eecfe3b",
    "20061146": "0x29496835c6a474e1d9c9e1055cd22580aebe81f1941e8cb44c801dfbfb83e3a",
    "20061147": "0x6a286f8ffb36a07ff05dfc372a731fadbf5b64ac2b55a640b08ea8a0343bf8b",
    "20061148": "0x442dd42f0294d7cbce7d88141f08d46d33d0b882329899e3851dce2735f24aa",
    "20061149": "0x772b3df06603f69fe3e1973bf657a8d40625a1e9c19d868b3bf0ea700605363",
    "20061150": "0x62f81566fb86e9ea7b4ce12d0856f0c3d0d120897b88c211d8ba445199bcb0",
    "20061151": "0x351017f4233dd6300fcd8040f82a1c0cf60608c35c9dd5dc009ac2f8af33c05",
}


def keys():
    return continuation.load(Path(__file__).with_name("followup-keys.json"))


def requests(spec):
    yield from continuation.openings(spec, FIRST, LAST, PARENT, [])
    classes = spec["classes"]
    for pos in range(0, len(classes), 40):
        yield f"classes-{pos}.json", ("getStorageProof", {"block_number": PARENT},
                                      classes[pos:pos+40], [], [])


def prepare(directory, archived_tree, classes):
    spec = keys()
    modern = {"history.json": {"hashes": HISTORY}}
    continuation.blocks(directory, modern, FIRST, LAST, FINAL)
    first = continuation.load(directory / "proof-0.json")["global_roots"]
    proof = dict(contracts_root=first["contracts_tree_root"], classes_root=first["classes_tree_root"],
                 nodes={}, class_nodes={}, accounts={})
    # Use only the authenticated oracle's verifier and hashing implementation.
    # Its constructor checks the combined state commitment against ROOT.
    tree = type(archived_tree)(archived_tree.compute, proof, ROOT)
    parent = HISTORY[str(PARENT)]
    reads = []
    for name, query in requests(spec):
        reads.extend(continuation.include(tree, parent, query, continuation.load(directory / name)))
    # window.py independently hashes all selected CASMs and checks their new
    # class trie openings before launching either engine.
    return tree, dict(classes={h: classes[h] for h in spec["classes"]}, reads=reads), modern


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    directory = parser.parse_args().directory
    rpc.capture(directory, FIRST, LAST)
    continuation.capture_proofs(directory, requests(keys()))
