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
        main(Path(sys.argv[1]).resolve(), Path(directory) / "batch.json")
