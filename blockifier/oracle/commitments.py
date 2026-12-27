"""Independent Starknet 0.14.4 commitments for the pinned Invoke V3 corpus."""
from collections import defaultdict

from envelope import digest, word
from frames import check, hexes, vm
from routes import permute


def tag(name):
    return int.from_bytes(name.encode("ascii"), "big")


def starknet_keccak(text):
    data = bytearray(text.encode("utf8") + b"\x01")
    data.extend(bytes(-len(data) % 136))
    data[-1] ^= 128
    state = bytearray(200)
    for start in range(0, len(data), 136):
        for i, byte in enumerate(data[start:start + 136]):
            state[i] ^= byte
        lanes = (vm.Felt * 8)(*(vm.Felt.parse(str(int.from_bytes(state[i:i+25], "little")))
                                for i in range(0, 200, 25)))
        check(permute(lanes, lanes), "Keccak permutation")
        state[:] = b"".join(int(x).to_bytes(25, "little") for x in lanes)
    return int.from_bytes(state[:32], "big") & ((1 << 250) - 1)


def indexed(values, pair):
    """Compressed height-64 Patricia tree of contiguous, zero-based indices."""
    def node(first, count, height):
        if not height:
            return values[first]
        bits = (count - 1).bit_length()
        if bits < height:
            # Each right subtree also begins at its own relative index zero.
            return (pair(node(first, count, bits), 0) + height - bits) % vm.P
        half = 1 << (bits - 1)
        return pair(node(first, half, bits - 1), node(first + half, count - half, bits - 1))

    return node(0, len(values), 64) if values else 0


def entries(groups):
    yield len(groups)
    for key in sorted(groups):
        yield key
        yield groups[key]


def diff_hash(changes):
    storage, deployments, nonces = defaultdict(dict), {}, {}
    for (kind, addr, key), value in changes.items():
        a = word(addr)
        if kind == "S":
            storage[a][word(key)] = word(value)
        elif kind == "H":
            deployments[a] = word(value)
        else:
            check(kind == "N", "unknown diff namespace")
            nonces[a] = word(value)
    # No declarations, replacements or migrations in this window.
    words = [tag("STARKNET_STATE_DIFF0"), *entries(deployments), 0, 0, 1, 0, len(storage)]
    for a in sorted(storage):
        words.extend([a, *entries(storage[a])])
    return digest([*words, *entries(nonces)])


def verify(block, receipts, changes, root, pair):
    height = block["block_number"]
    txs, events, outputs = [], [], []
    for tx, r in zip(block["transactions"], receipts, strict=True):
        h = word(r["transaction_hash"])
        txs.append(digest([h, *hexes(tx["transaction"]["signature"])]))
        for e in r["events"]:
            keys, data = hexes(e["keys"]), hexes(e["data"])
            events.append(digest([word(e["from_address"]), h, len(keys), *keys, len(data), *data]))
        check(r["messages_sent"] == [], (height, "unexpected outbound message"))
        reason = starknet_keccak(r["revert_reason"]) if r["execution_status"] == "REVERTED" else 0
        gas = r["execution_resources"]
        outputs.append(digest([h, word(r["actual_fee"]["amount"]), digest([0]), reason,
                               0, gas["l1_gas"], gas["l1_data_gas"]]))
    counts = len(txs), len(events), len(changes)
    check(counts == (block["transaction_count"], block["event_count"], block["state_diff_length"]),
          (height, "header counts", counts))
    check(block["l1_da_mode"] == "BLOB", "unexpected DA mode")
    packed = sum(n << shift for n, shift in zip(counts, [192, 128, 64])) + (1 << 63)
    commitments = [diff_hash(changes), indexed(txs, pair), indexed(events, pair), indexed(outputs, pair)]
    for name, value in zip(["state_diff", "transaction", "event", "receipt"], commitments):
        check(hex(value) == block[name + "_commitment"], (height, name, hex(value)))
    prices = [word(block[key + "_price"][unit]) for key in ("l1_gas", "l1_data_gas", "l2_gas")
              for unit in ("price_in_wei", "price_in_fri")]
    h = digest([tag("STARKNET_BLOCK_HASH1"), height, word(root), word(block["sequencer_address"]),
                block["timestamp"], packed, *commitments, digest([tag("STARKNET_GAS_PRICES0"), *prices]),
                tag(block["starknet_version"]), 0, word(block["parent_hash"])])
    check(hex(h) == block["block_hash"], (height, "block hash", hex(h)))
