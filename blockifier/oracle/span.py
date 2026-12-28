"""A window of real blocks from public data only, authenticated by its parent.

A manifest pins the window: the hash of every block, the parent, the class images
and the keys that execution reads. It holds no contract code and no values. `fetch`
downloads the rest from the public node of rpc.py, `window.py --span` and
`paired.py --span` verify it against the parent and replay it without network.

`discover` writes a new manifest. It finds the keys by running the C executor
(rust/examples/window.rs) and asking the node for what is missing. Those answers and
the published state updates choose keys and proofs, and never reach a checked run:
there every value comes from an opening below the parent's root.
"""
import argparse
import base64
from collections import defaultdict
import gzip
import json
from pathlib import Path
import subprocess

import continuation
from continuation import digest, felt, load
import rpc

BATCH = 40


def batched(rows, size):
    rows = list(rows)
    return [rows[i:i + size] for i in range(0, len(rows), size)]


def store(path, value):
    with path.open("x") as out:
        json.dump(value, out, separators=(",", ":"))


def fetched(path, query):
    if not path.exists():
        store(path, rpc.read([query])[0])
    return load(path)


def image(directory, h, parent, pin=None):
    """[class, Sierra version], or [program, None] for Cairo 0. The node may serve one
    class with other hints from one request to the next, so a pin asks again."""
    path = directory / f"class-{h}.json"
    for _ in range(10):
        if not path.exists():
            raw, = rpc.read([("getClass", {"block_number": parent}, h)])
            if "sierra_program" in raw:
                version = [int(x, 16) for x in raw["sierra_program"][:3]]
                raw, = rpc.read([("getCompiledCasm", h)])
                # Some backends say so that code of an old compiler has no segments. The class
                # trie decides: window.py compares its leaf with the hash of this image.
                if raw.get("bytecode_segment_lengths") == [0]:
                    del raw["bytecode_segment_lengths"]
            else:
                version = None
                program = gzip.decompress(base64.b64decode(raw["program"], validate=True))
                raw["program"] = json.loads(program, object_pairs_hook=rpc.unique)
            store(path, [raw, version])
        row = load(path)
        if pin in (None, [row[1], digest(row[0])]):
            return row
        path.unlink()
    raise ValueError(f"the node did not serve the pinned image of class {h}")


def queries(manifest):
    """Openings of all reads, then the nodes beside deleted leaves. The last item says
    whether its values are reads."""
    first, last, parent = manifest["first"], manifest["last"], manifest["first"] - 1
    spec = dict(reads=manifest["reads"], deletion_siblings={})
    classes = batched(manifest["classes"], BATCH)
    for name, query in continuation.openings(spec, first, last, parent, classes[0]):
        yield name, query
    for i, rows in enumerate(classes[1:]):
        yield f"classes-{i}.json", ("getStorageProof", {"block_number": parent}, rows, [], [])
    if manifest["history"]:       # older block hashes that a contract asked for
        yield "history.json", ("getStorageProof", {"block_number": parent}, [], ["0x1"],
                               [dict(contract_address="0x1", storage_keys=manifest["history"])])
    for i, (label, key) in enumerate(manifest["siblings"]):
        yield f"sibling-{i}.json", sibling(parent, label, key)


def sibling(parent, label, key):
    if label == "contracts":
        return "getStorageProof", {"block_number": parent}, [], [key], []
    return ("getStorageProof", {"block_number": parent}, [], [],
            [dict(contract_address=label, storage_keys=[key])])


def include(tree, parent, name, query, proof):
    if not name.startswith("sibling"):
        reads = list(continuation.include(tree, parent, query, proof))
        if name == "history.json":
            root = tree.accounts["0x1"][1]
            reads += [["S", "0x1", k, hex(tree.nodes.read(root, "0x1", felt(k)))]
                      for k in query[4][0]["storage_keys"]]
        return reads
    # Only nodes: an executor gets no value along these paths.
    contracts = proof["contracts_proof"]
    continuation.add_nodes(tree.nodes, contracts["nodes"])
    for nodes in proof["contracts_storage_proofs"]:
        continuation.add_nodes(tree.nodes, nodes)
    return []


def fetch(directory, manifest):
    directory.mkdir(parents=True, exist_ok=True)
    rpc.capture(directory, manifest["first"], manifest["last"])
    for h, pin in manifest["classes"].items():
        image(directory, h, manifest["first"] - 1, pin)
    continuation.capture_proofs(directory, queries(manifest))


def blocks(directory, manifest):
    modern = {}
    first, last = manifest["first"], manifest["last"]
    continuation.blocks(directory, modern, first, last, manifest["hashes"][str(last)])
    for n in range(first, last + 1):
        if modern[f"{n}.json"]["block"]["block_hash"] != manifest["hashes"][str(n)]:
            raise ValueError(f"block {n} is not the one of the manifest")
    return modern


def parent_state(directory, manifest, table):
    from patricia import State, hashing

    roots = load(directory / "proof-0.json")["global_roots"]
    proof = dict(contracts_root=roots["contracts_tree_root"], classes_root=roots["classes_tree_root"],
                 nodes={}, class_nodes={}, accounts={})
    return State(hashing(table), proof, manifest["parent_root"])


def prepare(directory, manifest, table):
    """The verified parent, its reads and classes, the blocks and the Cairo 0 images."""
    import legacy_hash

    tree = parent_state(directory, manifest, table)
    first = manifest["first"]
    parent = manifest["hashes"][str(first - 1)]
    reads = []
    for name, query in queries(manifest):
        reads.extend(include(tree, parent, name, query, load(directory / name)))
    classes, legacy = {}, []
    for h, pin in manifest["classes"].items():
        raw, version = image(directory, h, first - 1, pin)
        if version is not None:
            classes[h] = {"class": raw, "version": version}
        elif (legacy_hash._class_hash(raw, tree.compute, None) != h or
              tree.class_nodes.read(tree.classes, "classes", int(h, 16)) != 0):
            raise ValueError(f"wrong Cairo 0 program {h}")
        else:
            legacy.append([h, "0x0", False, raw, None])
    modern = blocks(directory, manifest)
    modern["history.json"] = {"hashes": {k: v for k, v in manifest["hashes"].items()
                                         if int(k) < first}}
    return tree, dict(classes=classes, reads=reads), modern, legacy


def called(traces):
    """Contracts and classes of all calls, in failed transactions too."""
    def walk(call):
        if "class_hash" in call:
            yield call["contract_address"], call["class_hash"]
        for child in call.get("calls", []):
            yield from walk(child)

    for trace in traces:
        for name, call in trace["trace_root"].items():
            if name.endswith("_invocation") and call:
                yield from walk(call)


def answers(batch):
    """A contract that is not deployed has only zeros. The node calls that an error, and
    one error hides a batch, so ask again for its halves. The openings prove the zeros."""
    try:
        return rpc.read(batch)
    except ValueError as error:
        if "'code': 20," not in str(error):
            raise
        half = len(batch) // 2
        return answers(batch[:half]) + answers(batch[half:]) if half else ["0x0"]


def run(exe, data, hashes, images, values, classes, ask):
    """Execute the blocks and ask for what they miss. Return early when that is a class."""
    from patricia import check
    from wire import receive

    rows = [[h, "0x0" if version is None else "0x1", version is not None and version >= [1, 7, 0],
             raw, version] for h, (raw, version) in images.items()]
    init = dict(classes=rows, workers=1, rounds=1, chained=False, discover=True,
                reads=[[*k, v] for k, v in values.items()])
    asked = 0
    with subprocess.Popen([exe], text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            print(json.dumps(init), file=proc.stdin)
            for row in data:
                block = row["block"]
                n = block["block_number"]
                payload = {k: v for k, v in block.items() if k != "transactions"}
                payload.update(delayed=hashes[str(n - 10)],
                               transactions=[t["transaction"] for t in block["transactions"]])
                print(json.dumps(payload), file=proc.stdin, flush=True)
                while "missing" in (output := receive(proc, n, "discovery")):
                    missing = output["missing"]
                    classes |= {h for kind, h, _ in missing if kind == "C"}
                    missing = [k for k in missing if k[0] != "C"]
                    ask(missing)
                    asked += len(missing)
                    answer = [[*k, values[tuple(k)]] for k in missing]
                    classes |= {v for kind, _, _, v in answer if kind == "H" and v != "0x0"}
                    if classes - images.keys():
                        return asked
                    print(json.dumps(dict(reads=answer)), file=proc.stdin, flush=True)
                expected = [t["receipt"]["transaction_hash"] for t in block["transactions"]]
                check([r["transaction_hash"] for r in output["receipts"]] == expected, (n, "order"))
            proc.stdin.close()
            check(proc.wait() == 0, "discovery run")
        finally:
            proc.kill()
    return asked


def discover(directory, first, last, exe):
    from patricia import Missing, check
    import window

    directory.mkdir(parents=True, exist_ok=True)
    parent = first - 1
    rpc.capture(directory, first, last)
    rpc.capture_traces(directory, first, last)
    headers = rpc.read([("getBlockWithTxHashes", {"block_number": n}) for n in range(first - 10, first)])
    hashes = {str(b["block_number"]): b["block_hash"] for b in headers}
    data = [load(directory / f"{n}.json") for n in range(first, last + 1)]
    hashes.update({str(d["block"]["block_number"]): d["block"]["block_hash"] for d in data})
    contracts, classes = {"0x1", "0x2"}, set()
    for n in range(first, last + 1):
        for contract, h in called(load(directory / f"traces-{n}.json")):
            contracts.add(contract)
            classes.add(h)
    keys = defaultdict(set)
    for row in data:
        for group in row["update"]["state_diff"]["storage_diffs"]:
            keys[group["address"]] |= {e["key"] for e in group["storage_entries"]}
    known = directory / "values.json"       # so that another attempt goes on from here
    values = {tuple(k): v for k, v in load(known)} if known.exists() else {}

    def ask(rows):
        rows = [r for r in rows if tuple(r) not in values]
        method = {"S": "getStorageAt", "N": "getNonce", "H": "getClassHashAt"}
        for part in batched(rows, BATCH):
            at = {"block_number": parent}
            found = answers([(method[r[0]], r[1], r[2], at) if r[0] == "S" else
                             (method[r[0]], at, r[1]) for r in part])
            values.update(zip(map(tuple, part), found, strict=True))
        if rows:
            known.write_text(json.dumps(list(values.items())))

    system = {"0x1", "0x2"}      # contracts without a class
    values.update({(kind, a, "0x0"): "0x0" for a in system for kind in "NH"})
    ask([kind, a, "0x0"] for a in sorted(contracts) for kind in "NH")
    ask(["S", a, k] for a in sorted(keys) if a != "0x1" for k in sorted(keys[a]))
    delayed = {hex(n - 10) for n in range(first, last + 1)}    # what each block writes itself
    values.update({("S", "0x1", k): "0x0" for k in delayed})
    classes |= {v for (kind, _, _), v in values.items() if kind == "H" and v != "0x0"}
    images, asked = {}, 0
    # A trace does not show every class, and a run cannot take more of them: start again.
    while classes - images.keys():
        images.update({h: image(directory, h, parent) for h in sorted(classes - images.keys())})
        asked += run(exe, data, hashes, images, values, classes, ask)
    reads = defaultdict(set)
    for kind, a, k in values:
        if a != "0x1":
            reads[a] |= {k} if kind == "S" else set()
    by_value = lambda rows: sorted(rows, key=lambda x: int(x, 16))
    history = {k for kind, a, k in values if (kind, a) == ("S", "0x1")} - delayed
    counts = [sum(t["receipt"]["execution_status"] == s for d in data for t in d["block"]["transactions"])
              for s in ("SUCCEEDED", "REVERTED")]
    events = sum(len(t["receipt"]["events"]) for d in data for t in d["block"]["transactions"])
    manifest = dict(first=first, last=last, parent_root=headers[-1]["new_root"],
                    root=data[-1]["block"]["new_root"], counts=[*counts, events], hashes=hashes,
                    classes={h: [version, digest(raw)] for h, (raw, version) in images.items()},
                    reads={a: by_value(reads[a]) for a in by_value(reads)},
                    history=by_value(history), siblings=[])
    # The published updates find the nodes beside deleted leaves. The replay repeats the
    # walk with the changes of the executor.
    continuation.capture_proofs(directory, queries(manifest))
    table = window.native.new_table()
    check(table, "Pedersen table")
    try:
        tree = parent_state(directory, manifest, table)
        for name, query in queries(manifest):
            include(tree, hashes[str(parent)], name, query, load(directory / name))
        for row in data:
            while True:
                try:
                    root = tree.advance(row["update"]["state_diff"])
                    break
                except Missing as gap:
                    i = len(manifest["siblings"])
                    check(i < 1000, "too many siblings")
                    manifest["siblings"].append([gap.label, hex(gap.key)])
                    name, query = f"sibling-{i}.json", sibling(parent, gap.label, hex(gap.key))
                    include(tree, None, name, query, fetched(directory / name, query))
            check(root == row["block"]["new_root"], (row["block"]["block_number"], "published root"))
    finally:
        window.native.free_table(table)
    print(f"{len(values)} values, {asked} of them asked for by the executor")
    return manifest


def write(path, manifest):
    """One contract, class or run of hashes per line, so that a manifest stays small."""
    def table(rows):
        return "{\n" + ",\n".join(f"  {json.dumps(k)}: {json.dumps(v, separators=(',', ':'))}"
                                  for k, v in rows.items()) + "\n }"

    with path.open("x") as out:
        out.write("{\n" + ",\n".join(
            f" {json.dumps(k)}: " + (table(v) if isinstance(v, dict) else json.dumps(v))
            for k, v in manifest.items()) + "\n}\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    get = commands.add_parser("fetch")
    new = commands.add_parser("discover")
    for sub in (get, new):
        sub.add_argument("manifest", type=Path)
        sub.add_argument("directory", type=Path)
    new.add_argument("first", type=int)
    new.add_argument("last", type=int)
    new.add_argument("exe", type=Path)
    args = parser.parse_args()
    if args.command == "fetch":
        fetch(args.directory, load(args.manifest))
    else:
        write(args.manifest, discover(args.directory, args.first, args.last, args.exe.resolve()))
