"""Replay the first 100 mainnet blocks and an optional pinned continuation.

Build with make build/genesis.so in blockifier. No RPC access required.
"""
import argparse
from bisect import bisect_left
from functools import lru_cache
import ctypes as c
import gzip
import hashlib
import json
from pathlib import Path
import time

from compile import Felt, PRIME, Word, compile_class, limbs, number


ROOT = Path(__file__).resolve().parents[1]
SHA256 = "d38605d52b1be7c59842288038ee16d32851c8a53bbac151d21a2b10dd9508e8"
END_HASH = "0x5396835f2725a3a8606aa47aa3d7983ea60d5d333a4538ae7a7ad264d98f771"
PTR, WORDS, COUNT = c.c_void_p, c.POINTER(Felt), c.c_size_t
TRACE = c.CFUNCTYPE(None, COUNT, WORDS, WORDS, WORDS, COUNT, WORDS, COUNT)
MESSAGE = c.CFUNCTYPE(None, WORDS, WORDS, WORDS, COUNT)
VISIT = c.CFUNCTYPE(c.c_int, PTR, c.c_int, WORDS, WORDS, WORDS, WORDS)


def library():
    lib = c.CDLL(str(ROOT / "build/genesis.so"))
    for name, result, *args in [
        ("cvm_abi_version", Word),
        ("cvm_engine_pedersen", c.c_int, PTR, WORDS, WORDS),
        ("cvm_engine_create", c.c_int, Word, Word, c.POINTER(PTR)),
        ("cvm_engine_destroy", None, PTR), ("cvm_class_destroy", None, PTR),
        ("bf_state_create", PTR, PTR, PTR), ("bf_state_destroy", None, PTR),
        ("bf_state_begin", c.c_int, PTR), ("bf_state_commit", c.c_int, PTR),
        ("bf_state_diff", c.c_int, PTR, COUNT, VISIT, PTR),
        ("genesis_block", PTR, PTR, PTR, PTR, Word, Word, c.c_int),
        ("genesis_transaction", c.c_int, PTR, c.c_int, WORDS, COUNT, TRACE, MESSAGE,
         c.POINTER(COUNT)),
        ("bf_destroy", None, PTR),
    ]:
        fn = getattr(lib, name)
        fn.restype, fn.argtypes = result, args
    return lib


def value(p):
    return hex(sum(n << (64 * i) for i, n in enumerate(p)))


def values(p, n):
    return [value(p[i]) for i in range(n)]


def same(actual, expected, label):
    if actual != expected:
        raise ValueError(f"{label}: {actual!r} != {expected!r}")


def flatten(out, messages, call, parent=-1):
    index = len(out)
    out.append((parent, call["contract_address"], call["caller_address"],
                call["calldata"], call["result"]))
    same(call["is_reverted"], False, "reverted trace call")
    same(call["events"], [], "unexpected trace events")
    for message in call["messages"]:
        same(message["from_address"], call["contract_address"], "trace message sender")
        messages.append(message)
    for child in call["calls"]:
        flatten(out, messages, child, index)


def replay_transaction(lib, executor, item, tx_hash, trace, label):
    tx = item["transaction"]
    deploy = tx["type"] == "DEPLOY"
    same(tx["version"], "0x0", label)
    if deploy:
        args = [tx["contract_address_salt"], tx["class_hash"], *tx["constructor_calldata"]]
    else:
        same((tx["type"], tx["max_fee"], tx["signature"]), ("INVOKE", "0x0", []), label)
        args = [tx["contract_address"], tx["entry_point_selector"], *tx["calldata"]]
    inputs = [number(x) for x in [tx_hash, *args]]
    if any(x >= PRIME for x in inputs):
        raise ValueError(label + " noncanonical felt")
    words = (Felt * len(inputs))(*(Felt(*limbs(x)) for x in inputs))
    calls, messages = [], []

    @TRACE
    def record(parent, address, caller, calldata, n, result, k):
        calls.append((parent if parent != COUNT(-1).value else -1, value(address[0]),
                      value(caller[0]), values(calldata, n), values(result, k)))

    @MESSAGE
    def send(sender, to, payload, n):
        messages.append(dict(from_address=value(sender[0]), to_address=value(to[0]),
                             payload=values(payload, n)))

    steps = COUNT()
    same(lib.genesis_transaction(executor, deploy, words, len(words), record, send,
                                 c.byref(steps)), 1, label)
    expected = dict(type=tx["type"], transaction_hash=tx_hash, execution_status="SUCCEEDED",
                    actual_fee={"amount": "0x0", "unit": "WEI"}, events=[], messages_sent=messages,
                    finality_status="ACCEPTED_ON_L1",
                    execution_resources={"l1_data_gas": 0, "l1_gas": 0, "l2_gas": 0})
    if deploy:
        expected["contract_address"] = calls[0][1]
    same(expected, item["receipt"], label + " receipt")
    if trace is not None:
        same(tx_hash, trace["transaction_hash"], label + " trace hash")
        same(tx["type"], trace["trace_root"]["type"], label + " trace type")
        expected_calls, expected_messages = [], []
        key = "constructor_invocation" if deploy else "execute_invocation"
        flatten(expected_calls, expected_messages, trace["trace_root"][key])
        same(calls, expected_calls, label + " calls")
        ordered = sorted(expected_messages, key=lambda row: row["order"])
        same([dict(order=i, **row) for i, row in enumerate(messages)], ordered,
             label + " trace messages")
    return steps.value, len(calls), len(messages)


def compare_diff(lib, state, expected, label):
    actual = []

    @VISIT
    def visit(_, kind, address, key, before, after):
        actual.append((kind, value(address[0]), value(key[0]) if key else "", value(after[0])))
        return 1

    same(lib.bf_state_diff(state, 1, visit, None), 1, label)
    writes = [(0, row["address"], cell["key"], cell["value"])
              for row in expected["storage_diffs"] for cell in row["storage_entries"]]
    classes = [(2, row["address"], "", row["class_hash"]) for row in expected["deployed_contracts"]]
    for name, rows in expected.items():
        if name not in ("storage_diffs", "deployed_contracts"):
            same(rows, [], label + " " + name)
    same(sorted(actual), sorted(writes + classes), label + " state diff")
    return actual


def commitments(lib, engine):
    """Rebuild the pre-0.7.0 Patricia roots from VM writes alone."""
    classes, storage = {}, {}
    previous, root = 0, 0

    @lru_cache(maxsize=32768)
    def pair(left, right):
        inputs = (Felt * 2)(Felt(*limbs(left)), Felt(*limbs(right)))
        out = Felt()
        same(lib.cvm_engine_pedersen(engine, c.pointer(out), inputs),
             1, "Pedersen")
        return sum(n << (64 * i) for i, n in enumerate(out))

    def chain(*items):
        acc = 0
        for item in (*items, len(items)):
            acc = pair(acc, item)
        return acc

    def trie(leaves, bits):
        keys = sorted(k for k, v in leaves.items() if v)

        def walk(lo, hi, remaining):
            if lo == hi:
                return 0
            if not remaining:
                return leaves[keys[lo]]
            # The first and last paths delimit the shared prefix.
            split = (keys[lo] ^ keys[hi-1]).bit_length()
            if split < remaining:
                width = remaining - split
                prefix = (keys[lo] >> split) % (1 << width)
                return (pair(walk(lo, hi, split), prefix) + width) % PRIME
            bit = remaining - 1
            pivot = ((keys[lo] >> bit) + 1) << bit
            mid = bisect_left(keys, pivot, lo, hi)
            return pair(walk(lo, mid, bit), walk(mid, hi, bit))

        return walk(0, len(keys), bits)

    def check(record, diff):
        nonlocal previous, root
        block, update = record["block"], record["update"]
        height = block["block_number"]
        same(hex(previous), block["parent_hash"], f"block {height} parent")
        same(hex(root), update["old_root"], f"block {height} old root")
        for kind, account, key, new in diff:
            if kind == 2:
                classes[number(account)] = number(new)
            else:
                storage.setdefault(number(account), {})[number(key)] = number(new)
        if storage.keys() - classes.keys():
            raise ValueError("write to undeployed contract")
        accounts = {a: pair(pair(pair(k, trie(storage.get(a, {}), 251)), 0), 0)
                    for a, k in classes.items()}
        root = trie(accounts, 251)
        same(hex(root), block["new_root"], f"block {height} state root")
        same(hex(root), update["new_root"], f"block {height} update root")
        hashes = record["hashes"]["transactions"]
        leaves = {i: pair(number(h), chain()) for i, h in enumerate(hashes)}
        tx_root = trie(leaves, 64)
        same(hex(tx_root), block["transaction_commitment"], f"block {height} transactions")
        previous = chain(height, root, 0, 0, len(hashes), tx_root, 0, 0, 0, 0,
                         int.from_bytes(b"SN_MAIN", "big"), previous)
        same(hex(previous), block["block_hash"], f"block {height} hash")
        same(hex(previous), update["block_hash"], f"block {height} update hash")

    return check


def continuation(directory, height, traces):
    # Block 146 adds two other classes. Stop at the last block of this profile.
    record = json.loads((directory / f"{height}.json").read_bytes())
    block = record["block"]
    same(block["status"], "ACCEPTED_ON_L1", "finality")
    same(block["starknet_version"], "", "Starknet version")
    same(block["sequencer_address"], "0x0", "sequencer")
    same(block["event_count"], 0, "events")
    same(block["event_commitment"], "0x0", "event commitment")
    if height == 145:
        same(block["block_hash"], END_HASH, "pinned end of continuation")
    hashes = [item["receipt"]["transaction_hash"] for item in block["transactions"]]
    same(block["transaction_count"], len(hashes), "count")
    # bf_replay recomputes each hash from the transaction and checks it before
    # inclusion. Optional traces are only for comparison after the call.
    expected = [None] * len(hashes)
    if traces:
        expected = json.loads((directory / f"traces-{height}.json").read_bytes())
        same([t["transaction_hash"] for t in expected], hashes, "trace transaction hashes")
    return dict(block=block, update=record["update"], hashes={"transactions": hashes},
                traces=expected)


def run(path, count, direct, extra=None, traces=False):
    raw = path.read_bytes()
    same(hashlib.sha256(raw).hexdigest(), SHA256, "archive sha256")
    archive = json.loads(gzip.decompress(raw))
    if extra is not None:
        same(count, 100, "continuation requires the complete prefix")
        count = 146
    lib = library()
    engine = PTR()
    same(lib.cvm_engine_create(lib.cvm_abi_version(), 1, c.byref(engine)), 0, "create engine")
    image = state = None
    steps = calls = messages = txs = traced = 0
    try:
        image = compile_class(lib, engine, archive["class.json"])
        state = lib.bf_state_create(None, None)
        check_roots = commitments(lib, engine)
        commitment_time = 0
        start = time.perf_counter()
        for height in range(count):
            record = (archive[f"{height:04}.json"] if height < 100
                      else continuation(extra, height, traces))
            block = record["block"]
            same(block["block_number"], height, "height")
            executor = lib.genesis_block(engine, state, image, height, block["timestamp"], direct)
            if not executor:
                raise ValueError("create executor")
            try:
                same(lib.bf_state_begin(state), 1, "begin block")
                rows = zip(block["transactions"], record["hashes"]["transactions"],
                           record["traces"], strict=True)
                for i, (item, tx_hash, trace) in enumerate(rows):
                    s, n, m = replay_transaction(lib, executor, item, tx_hash, trace,
                                                 f"block {height} tx {i}")
                    steps += s
                    calls += n
                    messages += m
                    txs += 1
                    traced += trace is not None
                diff = compare_diff(lib, state, record["update"]["state_diff"], f"block {height}")
                before = time.perf_counter()
                check_roots(record, diff)
                commitment_time += time.perf_counter() - before
                same(lib.bf_state_commit(state), 1, "commit block")
            finally:
                lib.bf_destroy(executor)
        print(json.dumps(dict(blocks=count, transactions=txs, calls=calls, messages=messages,
                              traced_transactions=traced, final_hash=block["block_hash"],
                              final_root=block["new_root"], hashing="direct" if direct else "engine table",
                              steps=steps, roots=count, commitment_seconds=round(commitment_time, 3),
                              replay_seconds=round(time.perf_counter()-start-commitment_time, 3))))
    finally:
        lib.bf_state_destroy(state)
        lib.cvm_class_destroy(image)
        lib.cvm_engine_destroy(engine)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--blocks", type=int, default=100)
    parser.add_argument("--continuation", type=Path, help="also execute captured blocks 100–145")
    parser.add_argument("--traces", action="store_true",
                        help="require a matching RPC call tree for every added transaction")
    parser.add_argument("--direct", action="store_true",
                        help="disable table reuse for transaction hashes and address derivation")
    options = parser.parse_args()
    if not 1 <= options.blocks <= 100:
        parser.error("expected --blocks between 1 and 100")
    if options.traces and not options.continuation:
        parser.error("--traces needs --continuation")
    run(options.archive, options.blocks, options.direct, options.continuation, options.traces)
