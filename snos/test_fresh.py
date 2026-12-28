"""Offline fresh input qualification, including independent Poseidon commitments."""
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def state_root(contracts, classes):
    p = 2**251 + 17*2**192 + 1
    keys = [int.from_bytes(hashlib.sha256(f"Hades{i}".encode()).digest(), "big") % p
            for i in range(273)]

    def permute(x, y, z):
        for i in range(91):
            x, y, z = (a + b for a, b in zip((x, y, z), keys[3*i:3*i+3]))
            if i < 4 or i >= 87:
                x, y = x**3, y**3
            z = z**3
            x, y, z = (3*x+y+z) % p, (x-y+z) % p, (x+y-2*z) % p
        return x, y, z

    x, y, z = permute(int.from_bytes(b"STARKNET_STATE_V0", "big"), contracts, 0)
    return hex(permute(x+classes, y+1, z)[0])


def fixture():
    def header(n):
        return dict(block_number=n, block_hash=hex(n), parent_hash=hex(n-1),
                    status="ACCEPTED_ON_L2", new_root=state_root(n, 2))

    def proof(n):
        return dict(global_roots=dict(block_hash=hex(n), contracts_tree_root=hex(n),
                                      classes_tree_root="0x2"))

    diff = {k: [] for k in ("nonces", "replaced_classes", "declared_classes",
                             "deprecated_declared_classes", "deployed_contracts")}
    diff["storage_diffs"] = [dict(address="0x1", storage_entries=[dict(key="0xa", value="0xa")])]
    change = dict(block_hash="0x14", old_root=state_root(19, 2),
                  new_root=state_root(20, 2), state_diff=diff)
    data = ["0x534e5f4d41494e", header(19), header(20), header(20), change,
            proof(19), proof(20), *map(header, range(18, 9, -1))]
    data[2]["transactions"] = ["0x21", "0x22"]
    data[3]["transactions"] = [
        dict(transaction=dict(type="INVOKE"), receipt=dict(
            transaction_hash=h, type="INVOKE", execution_status=status))
        for h, status in zip(data[2]["transactions"], ("SUCCEEDED", "REVERTED"))]
    return [dict(id=i, result=value, jsonrpc="2.0") for i, value in enumerate(data)]


def empty_input(fixture_exe, aliases=False):
    """Supply actual parent proof paths in an independent JSON-RPC transcript."""
    source = json.loads(subprocess.check_output([fixture_exe, "--alias-fixture" if aliases else "--fixture"]))
    assert source["height"] == 17
    batch = fixture()
    child = dict(block_hash="0x4", classes_tree_root="0x5",
                 contracts_tree_root="0x31a32dd8dc7170f7d0888bb6a069257e98f496b17f21afb776d0f468e1fa76c")
    if aliases:
        child = source["after"]
    assert int(source["next"], 16) == int(state_root(
        int(child["contracts_tree_root"], 16), int(child["classes_tree_root"], 16)), 16)
    data = [item["result"] for item in batch]
    data[1].update(block_number=16, block_hash="0x3", parent_hash="0xf", new_root=source["old"])
    for i in (2, 3):
        data[i].update(block_number=17, block_hash="0x4", parent_hash="0x3",
                       new_root=source["next"], transactions=[])
    data[4].update(block_hash="0x4", old_root=source["old"], new_root=source["next"])
    data[4]["state_diff"]["storage_diffs"][0]["storage_entries"][0].update(key="0x7", value="0xd")
    batch[5]["result"] = source["proof"]
    batch[6]["result"] = dict(global_roots=child)
    # Nine immediate predecessors of #16. Link the last hash to the buffered write.
    for i, n in enumerate(range(15, 6, -1), start=7):
        data[i].update(block_number=n, block_hash=hex(n+16 if n != 7 else 13),
                       parent_hash=hex(n+15 if n != 8 else 13))
    data[1]["parent_hash"] = data[7]["block_hash"]
    if aliases:
        batch.extend([dict(id=16, jsonrpc="2.0", result=source["alias"]),
                      dict(id=17, jsonrpc="2.0", result=source["value"])])
        gas = dict(price_in_fri="0x5", price_in_wei="0x2")
        for i in (2, 3):
            data[i].update(starknet_version="0.14.4", l1_da_mode="BLOB",
                           timestamp=1780000000, sequencer_address="0x7",
                           l1_gas_price=gas, l2_gas_price=gas, l1_data_gas_price=gas)
    return batch


def check_execution(exe, fixture_exe, path):
    batch = empty_input(fixture_exe, aliases=True)
    for prefix in (batch, batch[::-1]):
        path.write_text(json.dumps(prefix))
        result = subprocess.check_output([exe, "check-execute", "17", path, "0x4"])
        assert json.loads(result)["blockifier_executed"] is True
    for i, key, value in [(17, None, "0x81"), (16, None, batch[5]["result"]),
                          (3, "starknet_version", "0.14.2"), (3, "l1_gas_price", {})]:
        bad = deepcopy(batch)
        if key is None:
            bad[i]["result"] = value
        else:
            bad[i]["result"][key] = value
        path.write_text(json.dumps(bad))
        p = subprocess.run([exe, "check-execute", "17", path], capture_output=True)
        assert p.returncode == 1 and not p.stdout
    print("Blockifier checked both proof paths and the full empty-block capture")


def check_transition(exe, fixture_exe, path):
    def check(batch, expected):
        path.write_text(json.dumps(batch))
        result = subprocess.run([exe, "check-empty", "17", path, "0x4"], capture_output=True)
        assert result.returncode == (0 if expected else 1), (result.returncode, result.stderr)
        if expected:
            assert json.loads(result.stdout)["empty_transition_checked"] is True
        else:
            assert not result.stdout

    valid = empty_input(fixture_exe)
    check(valid, True)
    check(valid[::-1], True)

    def check_state(batch, expected):
        path.write_text(json.dumps(batch))
        result = subprocess.run([exe, "check-state", "17", path, "0x4"], capture_output=True)
        assert result.returncode == (0 if expected else 1), (result.returncode, result.stderr)
        if expected:
            assert json.loads(result.stdout)["delta_checked"] is True
            assert b"0 proof requests in 0 batches, 1 embedded" in result.stderr
        else:
            assert not result.stdout

    check_state(valid, True)
    check_state(empty_input(fixture_exe, aliases=True)[::-1], True)
    bad = deepcopy(valid)
    bad[4]["result"]["state_diff"]["storage_diffs"][0]["address"] = "0x7"
    check_state(bad, False)  # Missing additional accounts cannot silently read as zero.
    bad = deepcopy(valid)
    bad[5]["result"]["contracts_storage_proofs"][0][0]["node"]["child"] = "0xc"
    check_state(bad, False)
    bad = deepcopy(valid)
    bad[4]["result"]["state_diff"]["storage_diffs"] *= 2
    check_state(bad, False)
    for key, value in [("key", "0x8"), ("value", "0xf")]:
        bad = deepcopy(valid)
        bad[4]["result"]["state_diff"]["storage_diffs"][0]["storage_entries"][0][key] = value
        check(bad, False)
        check_state(bad, False)
    bad = deepcopy(valid)
    bad[4]["result"]["state_diff"]["nonces"].append({"contract_address": "0x2", "nonce": "0x1"})
    check(bad, False)
    bad = deepcopy(valid)
    bad[5]["result"]["contracts_storage_proofs"] = []
    check(bad, False)
    check_state(bad, False)
    print("Parent proof to buffered-block-hash transition passed")


def proof_fixture(fixture_exe):
    """Two accounts and a deletion requiring a second, expanded parent proof."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests"))
    try:
        from curve import combine, parse, P, VECTORS
    finally:
        sys.path.pop(0)
    _, points, _, _ = parse(VECTORS)

    def pair(x, y):
        point = points[0]
        split = 1 << 248
        for base, scalar in zip(points[1:], (x % split, x // split, y % split, y // split)):
            point = combine(point, base, scalar)
        return point[0]

    def edge(child, path, length):
        return (pair(child, path) + length) % P

    def branch_node(left, right):
        return dict(node_hash=hex(pair(left, right)), node=dict(left=hex(left), right=hex(right)))

    def edge_node(child, path, length):
        return dict(node_hash=hex(edge(child, path, length)),
                    node=dict(child=hex(child), path=hex(path), length=length))

    def leaf(storage):
        return pair(pair(pair(0, storage), 0), 0)

    # The two system addresses share 249 leading zeroes. Before the update
    # contract 1 has slot 6, and contract 2 has slots 0 and 8.
    a = edge(11, 6, 251)
    left, right = edge(179, 0, 3), edge(41, 0, 3)
    b = edge(pair(left, right), 0, 247)
    ca, cb = edge(leaf(a), 1, 1), edge(leaf(b), 0, 1)
    old = edge(pair(ca, cb), 0, 249)
    # Update slot 6 and insert slot 7 under 1. Removing 2[0] collapses
    # the enclosing branch into a single edge to the surviving 2[8].
    a2, b2 = edge(pair(12, 13), 3, 250), edge(41, 8, 251)
    new = edge(pair(edge(leaf(a2), 1, 1), edge(leaf(b2), 0, 1)), 0, 249)

    def rpc(index, storage, path, slots):
        nodes = [edge_node(pair(ca, cb), 0, 249), branch_node(ca, cb),
                 edge_node(leaf(storage), path, 1)]
        result = dict(classes_proof=[], contracts_storage_proofs=[slots],
                      contracts_proof=dict(nodes=nodes, contract_leaves_data=[
                          dict(class_hash="0x0", nonce="0x0", storage_root=hex(storage))]),
                      global_roots=dict(block_hash="0x3", classes_tree_root="0x5",
                                        contracts_tree_root=hex(old)))
        return dict(id=index, jsonrpc="2.0", result=result)

    first = rpc(1, a, 1, [edge_node(11, 6, 251)])
    slots = [edge_node(pair(left, right), 0, 247), branch_node(left, right), edge_node(179, 0, 3)]
    second = rpc(2, b, 0, slots)
    repair = rpc(1, b, 0, slots + [edge_node(41, 0, 3)])
    old_root, new_root = state_root(old, 5), state_root(new, 5)
    doc = dict(schema="snos-parent-proofs-v1", height=17, block_hash="0x4", parent_hash="0x3",
               old_root=old_root, new_root=new_root, batch_limit=16, batches=[[second, first], [repair]])
    block = empty_input(fixture_exe)
    block[1]["result"]["new_root"] = old_root
    for i in (2, 3):
        block[i]["result"]["new_root"] = new_root
    update = block[4]["result"]
    update.update(old_root=old_root, new_root=new_root)
    groups = update["state_diff"]["storage_diffs"]
    groups[0]["storage_entries"].append(dict(key="0x6", value="0xc"))
    groups.append(dict(address="0x2", storage_entries=[dict(key="0x0", value="0x0")]))
    block[5]["result"] = first["result"]
    block[6]["result"]["global_roots"]["contracts_tree_root"] = hex(new)
    return block, doc


def check_proofs(exe, fixture_exe, path):
    proofs = path.with_suffix(".proofs.json")
    args = [exe, "check-state", "17", path, "0x4", "--proofs", proofs]

    def run(block, doc, ok=False):
        path.write_text(json.dumps(block))
        proofs.write_bytes(doc if isinstance(doc, bytes) else json.dumps(doc).encode())
        result = subprocess.run(args, capture_output=True, timeout=10)
        assert result.returncode == (0 if ok else 1), (result.returncode, result.stderr)
        if ok:
            assert json.loads(result.stdout)["delta_checked"]
            assert b"0 proof requests in 0 batches" in result.stderr
        else:
            assert not result.stdout

    block, doc = proof_fixture(fixture_exe)
    run(block, doc, True)
    assert subprocess.run(args[:5], capture_output=True).returncode == 1
    # Captures must remain usable across binaries with a different batch size.
    b, a = doc["batches"][0]
    repair = doc["batches"][1]
    run(block, dict(doc, batch_limit=1, batches=[[a], [dict(b, id=1)], repair]), True)
    for name, value in [("schema", "unknown"), ("height", 18), ("block_hash", "0x3"),
                        ("parent_hash", "0x4"), ("old_root", "0x5"), ("new_root", "0x6"),
                        ("batch_limit", 0), ("batch_limit", 17), ("batch_limit", 1.0),
                        ("extra", 0)]:
        run(block, dict(doc, **{name: value}))
    for batches in [[], [[a, b]], [[a], repair], [[a, a], repair],
                    [[b, a], repair, repair], [[a, b], [a]], [repair, [a, b]],
                    [[dict(b, id=1), a], repair], [[b, dict(a, error={})], repair]]:
        run(block, dict(doc, batches=batches))
    changed = deepcopy(doc)
    changed["batches"][1][0]["result"]["contracts_storage_proofs"][0][-1]["node"]["child"] = "0x2a"
    run(block, changed)
    changed = deepcopy(block)
    changed[4]["result"]["state_diff"]["storage_diffs"][0]["storage_entries"][0]["value"] = "0xe"
    run(changed, doc)
    raw = json.dumps(doc).encode()
    for bad in (raw[:-1], raw + b"[]", raw + b"\0", b'{"height":17,' + raw[1:]):
        run(block, bad)
    proofs.unlink()
    assert subprocess.run(args, capture_output=True).returncode == 1
    print("Offline proof batches, deletion repair, root and recording mutations passed")


def main(exe, path):
    def run(data, *, expect=False, pin="0x14", height=20):
        path.write_bytes(data if isinstance(data, bytes) else json.dumps(data).encode())
        result = subprocess.run([exe, "check", str(height), path, pin], capture_output=True)
        assert result.returncode == (0 if expect else 1), (result.returncode, result.stderr)
        if expect:
            out = json.loads(result.stdout)
            assert int(out["block_hash"], 16) == 20 and out["bytes"] == path.stat().st_size
            assert int(out["new_root"], 16) == int(state_root(20, 2), 16)
            return out
        assert not result.stdout

    valid = fixture()
    assert run(valid[::-1], expect=True)["transactions"] == 2
    empty = deepcopy(valid)
    for i in (2, 3):
        empty[i]["result"]["transactions"] = []
    assert run(empty, expect=True)["transactions"] == 0
    run(valid, pin="0x15")
    run(valid, height=21)
    run(valid[:-1])
    raw = json.dumps(valid).encode()
    for bad in (raw[:-1], raw+b"[]", raw+b"\0", raw.replace(b'"id": 0', b'"id":2,"id":0'),
                raw.replace(b'"id": 0', b'"id\\u0000":0')):
        run(bad)
    for key, replacement in [
        ((0, "result"), "0x123"), ((1, "id"), 3), ((1, "id"), 1.0),
        ((2, "result", "status"), "PRE_CONFIRMED"), ((3, "result", "parent_hash"), "0xb"),
        ((4, "result", "new_root"), "0x7"), ((4, "result", "state_diff", "nonces"), {}),
        ((4, "result", "state_diff", "storage_diffs", 0, "storage_entries", 0, "key"), "-5"),
        ((5, "result", "global_roots", "classes_tree_root"), "0x7"),
        ((6, "result", "global_roots", "block_hash"), "0x1"),
        ((6, "result", "global_roots", "contracts_tree_root"), "0x7"),
        ((15, "result", "block_hash"), "0x7"),
        ((3, "result", "transactions", 0, "receipt", "transaction_hash"), "0x22"),
        ((3, "result", "transactions", 1, "transaction", "type"), "DECLARE"),
        ((2, "result", "transactions"), ["0x22", "0x21"]),
    ]:
        bad = deepcopy(valid)
        obj = bad
        for part in key[:-1]:
            obj = obj[part]
        obj[key[-1]] = replacement
        run(bad)
    bad = deepcopy(valid)
    bad[2]["result"]["transactions"][0] = "0x22"
    bad[3]["result"]["transactions"][0]["receipt"]["transaction_hash"] = "0x22"
    run(bad)
    print("SN_MAIN batch, receipt ordering, ancestor and state commitment checks passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        exe = Path(sys.argv[1]).resolve()
        path = Path(directory) / "batch.json"
        main(exe, path)
        if len(sys.argv) == 4:
            check_execution(Path(sys.argv[3]).resolve(), Path(sys.argv[2]).resolve(), path)
        if len(sys.argv) >= 3:
            check_transition(exe, Path(sys.argv[2]).resolve(), path)
            check_proofs(exe, Path(sys.argv[2]).resolve(), path)
