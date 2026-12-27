"""Independent replay of the mixed Cairo 0 and CASM block at 20,061,151."""
import argparse
import base64
from functools import lru_cache
import gzip
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

import continuation
import followup
import legacy_hash
import rpc

HEIGHT = 20061151
ROOT = "0x27b7ec01ee1b37fb3342e05a2883d781ebf044c761a9295fbdf4cc9f74e51a9"
DELAYED = "0x69883c6d9e0e519fed8929fb20bdb6d3bcd72731d5ca204b6839e1adae55d0b"
PROXY = "0x3530cc4759d78042f1b543bf797f5f3d647cde0388c33734cf91b7f7b9314a9"
IMPLEMENTATION = "0x309c042d3729173c7f2f91a34f04d8c509c1b292d334679ef1aabf8da0899cc"
SLOT = "0xf920571b9f85bdd92a867cfdc73319d0f8836f0e69e06e4c5566b6203f75cc"
SELECTORS = {
    "validate_invocation": "0x162da33a4585851fe8d3af3c2a9c60b557814e221e0d4f30ff0b2189d9c7775",
    "execute_invocation": "0x15d40a3d6ca2ac30f4031e42be28da9b056fef9bb7357ac5e85627ee876e5ad",
}
LEGACY = {
    PROXY: "a8c4c1fe7aaed254ce6985173548406eba139a013ff6f731bb7041dfac27f0c8",
    IMPLEMENTATION: "87f50e0b46c1afa69cf1b9ec1ecc597e34a7220ab2678b3b02e334d5243ab60a",
}


def keys():
    return continuation.load(Path(__file__).with_name("mixed-keys.json"))


def requests(spec):
    return continuation.openings(spec, HEIGHT, HEIGHT, HEIGHT - 1, spec["classes"])


def capture(directory):
    rpc.capture(directory, HEIGHT, HEIGHT)
    rpc.capture_traces(directory, HEIGHT, HEIGHT)
    for h, expected in LEGACY.items():
        path = directory / f"{h}.decoded.json"
        if not path.exists():
            raw, = rpc.read([("getClass", {"block_number": HEIGHT - 1}, h)])
            compressed = base64.b64decode(raw["program"], validate=True)
            raw["program"] = json.loads(gzip.decompress(compressed), object_pairs_hook=rpc.unique)
            if continuation.digest(raw) != expected:
                raise ValueError(f"unrecognized Cairo 0 class {h}")
            with path.open("x") as stream:
                json.dump(raw, stream, separators=(",", ":"))
    continuation.capture_proofs(directory, requests(keys()))


def trace_check(directory, block, spec):
    traces = continuation.load(directory / f"traces-{HEIGHT}.json")
    hashes = [item["receipt"]["transaction_hash"] for item in block["transactions"]]
    if len(hashes) != 2 or [t["transaction_hash"] for t in traces] != hashes:
        raise ValueError("wrong mixed block transaction order")

    def walk(call):
        yield call["class_hash"]
        for child in call["calls"]:
            yield from walk(child)

    called = {h for trace in traces for name, call in trace["trace_root"].items()
              if name.endswith("_invocation") for h in walk(call)}
    if (called != set(spec["classes"]) or len(called) != len(spec["classes"]) or
            not set(LEGACY).issubset(called)):
        raise ValueError("unexpected invoked classes")
    tx = block["transactions"][1]["transaction"]
    for name, selector in SELECTORS.items():
        proxy = traces[1]["trace_root"][name]
        child, = proxy["calls"]
        for frame, cls, kind in ((proxy, PROXY, "CALL"), (child, IMPLEMENTATION, "DELEGATE")):
            if (frame["class_hash"] != cls or frame["call_type"] != kind or frame["is_reverted"] or
                    frame["entry_point_selector"] != selector or frame["calldata"] != tx["calldata"] or
                    frame["contract_address"] != tx["sender_address"]):
                raise ValueError("wrong delegate trace")


def parent(directory, oracle, table):
    import window_roots

    path = oracle.resolve() / "state.py"
    expected = "6f02b3133790735ebb329f4f35e59a57d0d4eb5ffe3cc2a83649b40b5c0b40bc"
    if sha256(path.read_bytes()).hexdigest() != expected:
        raise ValueError("unexpected Patricia updater")
    sys.path.insert(0, str(oracle.resolve()))
    try:
        import state
        if Path(state.__file__) != path:
            raise ValueError("wrong oracle module")
    finally:
        sys.path.pop(0)
    roots = continuation.load(directory / "proof-0.json")["global_roots"]
    proof = dict(contracts_root=roots["contracts_tree_root"], classes_root=roots["classes_tree_root"],
                 nodes={}, class_nodes={}, accounts={})
    context = SimpleNamespace(table=table)

    @lru_cache(maxsize=16384)
    def compute(*args):
        return window_roots.Roots.compute(context, *args)

    return state.State(compute, proof, ROOT)


def legacy_image(directory, h, tree):
    code = continuation.load(directory / f"{h}.decoded.json")
    if continuation.digest(code) != LEGACY[h] or legacy_hash.class_hash(code, tree.compute) != h:
        raise ValueError("wrong legacy program")
    # A zero class trie leaf alone also describes an undeclared class.
    # Require both legacy identities via the contract and storage openings.
    if tree.class_nodes.read(tree.classes, "classes", int(h, 16)) != 0:
        raise ValueError("unexpected compiled class leaf for Cairo 0")
    return [h, "0x0", False, code, None]


def images(directory, oracle, fees, tree, spec):
    from frames import HASH

    # Only expand the selected class records from the pinned execution archive.
    raw = (oracle / "fixtures/execution.json.gz").read_bytes()
    if sha256(raw).hexdigest() != HASH["execution"]:
        raise ValueError("execution archive checksum")
    archive = gzip.decompress(raw).decode()
    decoder = json.JSONDecoder(object_pairs_hook=rpc.unique)
    classes = []
    hashes = {}
    for h in spec["classes"]:
        if h in LEGACY:
            classes.append(legacy_image(directory, h, tree))
        else:
            marker = f'"{h}":'
            row, _ = decoder.raw_decode(archive, archive.index(marker) + len(marker))
            code, version = row["class"], row["version"]
            result = subprocess.check_output([fees, "--class-hash"], text=True,
                                             input=json.dumps(code) + "\n").strip()
            hashes[h] = result
            classes.append([h, result, version >= [1, 7, 0], code, version])
    tree.check_classes(hashes)
    return classes


def prepare(directory, oracle, fees, table, workers=1):
    import window

    modern = {}
    continuation.blocks(directory, modern, HEIGHT, HEIGHT, followup.HISTORY[str(HEIGHT)])
    record = modern[f"{HEIGHT}.json"]
    block = record["block"]
    window.check(block["parent_hash"] == continuation.FINAL and
                 block["block_hash"] == record["update"]["block_hash"] and
                 record["update"]["old_root"] == ROOT and
                 block["new_root"] == followup.ROOT, "wrong block linkage")
    spec = keys()
    trace_check(directory, block, spec)
    tree = parent(directory, oracle, table)
    reads = []
    for name, query in requests(spec):
        reads.extend(continuation.include(tree, continuation.FINAL, query,
                                          continuation.load(directory / name)))
    for address, (cls, _, nonce) in tree.accounts.items():
        reads.extend([["H", address, "0x0", hex(cls)], ["N", address, "0x0", hex(nonce)]])
    old = tree.nodes.read(tree.accounts["0x1"][1], "0x1", HEIGHT - 10)
    reads.append(["S", "0x1", hex(HEIGHT - 10), hex(old)])
    sender = block["transactions"][1]["transaction"]["sender_address"]
    window.check(hex(tree.accounts[sender][0]) == PROXY and
                 ["S", sender, SLOT, IMPLEMENTATION] in reads, "wrong proxy or implementation")
    classes = images(directory, oracle, fees, tree, spec)
    init = dict(classes=[], streamed_classes=len(classes), workers=workers, rust_workers=workers,
                audit_reads=workers > 1, rounds=1, chained=True, reads=reads)
    payload = {k: block[k] for k in ("starknet_version", "l1_da_mode", "sequencer_address",
               "block_number", "timestamp", "l1_gas_price", "l2_gas_price", "l1_data_gas_price")}
    payload.update(delayed=DELAYED, transactions=[row["transaction"] for row in block["transactions"]])
    return tree, record, [init, *classes, payload]


def replay(directory, oracle, fees, exe, workers):
    import window

    table = window.native.new_table()
    window.check(table, "Pedersen table")
    try:
        tree, record, rows = prepare(directory, oracle, fees, table, workers)
        wire = "".join(json.dumps(row, separators=(",", ":")) + "\n" for row in rows)
        result = subprocess.check_output([exe, "--verify-c", str(workers), "--chained-os"],
                                         text=True, input=wire)
        output = json.loads(result, object_pairs_hook=rpc.unique)
        window.check(output["workers"] == output["c_workers"] == workers and
                     output["chained_os"] is True, "wrong paired execution profile")
        if workers > 1:
            audit, = output["speculative"]
            window.check(len(audit) == 4 and all(type(n) is int and n >= 0 for n in audit),
                         "missing parallel read audit")
        counts = window.compare(HEIGHT, record, output, tree)
        window.check(counts == {"SUCCEEDED": 2, "events": 14}, "wrong mixed block results")
        return dict(block=HEIGHT, workers=workers, classes=rows[0]["streamed_classes"],
                    legacy_classes=len(LEGACY), root=hex(tree.root()), **counts)
    finally:
        window.native.free_table(table)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("capture").add_argument("directory", type=Path)
    run = commands.add_parser("replay")
    for path in ("directory", "oracle", "fees", "exe"):
        run.add_argument(path, type=Path)
    run.add_argument("--workers", type=int, choices=(1, 4), default=1)
    options = parser.parse_args()
    if options.command == "capture":
        capture(options.directory)
    else:
        print(json.dumps(replay(options.directory, options.oracle, options.fees,
                                options.exe, options.workers)))
