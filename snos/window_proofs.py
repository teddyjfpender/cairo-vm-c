"""Project a pinned archive of shared Patricia nodes into account RPC proofs.

This test adapter only selects paths. snos_account_open must still validate
the hashes, leaf commitments and parent root before any execution.
"""


def _path(nodes, root, key, selected):
    """Collect the compact path, stopping at a leaf or divergent edge."""
    height = 251
    if not 0 <= key < 1 << height:
        raise ValueError("out-of-range Patricia key")
    while height and int(root, 16):
        length, first, second = nodes[root]
        if not 0 <= length <= height:
            raise ValueError("invalid Patricia edge length")
        if length:
            selected[root] = dict(child=first, path=second, length=length)
            height -= length
            if (key >> height) & ((1 << length) - 1) != int(second, 16):
                return "0x0"
            root = first
        else:
            selected[root] = dict(left=first, right=second)
            height -= 1
            root = second if (key >> height) & 1 else first
    return root


def _rows(selected):
    return [dict(node_hash=h, node=n) for h, n in selected.items()]


def _deletion_edges(nodes, root, deleted, slots, selected):
    """Open the surviving edge when a complete sibling subtree can disappear.

    Two deleted keys may be each other's closest sibling. Walk up from
    both leaves until a fork with a surviving side is found. The pinned
    archive deduplicates nodes across accounts, so its original request
    for this address may omit an edge already supplied by another proof.
    """
    def visit(cursor, height, keys):
        if not keys or not int(cursor, 16):
            return False
        if not height:
            return True
        length, left, right = nodes[cursor]
        if length:
            height -= length
            if height < 0:
                raise ValueError("invalid deletion edge")
            matching = [k for k in keys if (k >> height) & ((1 << length)-1) == int(right, 16)]
            return visit(left, height, matching)
        height -= 1
        gone_left = visit(left, height, [k for k in keys if not (k >> height) & 1])
        gone_right = visit(right, height, [k for k in keys if (k >> height) & 1])
        survivor = right if gone_left else left
        if height and gone_left != gone_right and survivor not in selected:
            length, _, path = nodes[survivor]
            if not 0 < length <= height:
                raise ValueError("missing survivor path in archive")
            # Diverge immediately at the edge, requesting only that node.
            prefix = ((keys[0] >> (height+1)) << 1) | int(gone_left)
            opposite = 1 ^ (int(path, 16) >> (length-1))
            probe = (prefix << height) | (opposite << (height-1))
            _path(nodes, root, probe, selected)
            slots.add(probe)
        return gone_left and gone_right

    visit(root, 251, sorted(deleted))


def account_proofs(seed, modern, proof, *, include_absent=False):
    """Yield an exact, sorted opening for each existing parent account.

    Union the archive's requests, including deletion siblings and the system
    addresses. Check coverage against initial reads and the first block's
    writes without using any execution traces. Absence requires a divergent edge or empty root.
    """
    height = seed["height"] + 1
    first = modern[f"{height}.json"]
    if (proof["height"] != height - 1 or modern["aliases.json"]["height"] != height - 1
            or first["block"]["parent_hash"] != proof["block_hash"]
            or seed["parent"] != proof["block_hash"]
            or first["update"]["old_root"] != seed["root"]):
        raise ValueError("window parent mismatch")
    accounts = proof["accounts"]
    keys = {a: set() for a in accounts}
    for batch in proof["queries"]:
        for address, slots in batch:
            keys[address].update(int(k, 16) for k in slots)

    # The full window needs deletion openings for later blocks as well.
    deleted = {}
    if include_absent:
        for name, snapshot in modern.items():
            if not name.removesuffix(".json").isdigit():
                continue
            for group in snapshot["update"]["state_diff"]["storage_diffs"]:
                for entry in group["storage_entries"]:
                    if not int(entry["value"], 16):
                        deleted.setdefault(group["address"], set()).add(int(entry["key"], 16))

    expected = {a: {} for a in accounts}
    for kind, address, key, value in seed["reads"]:
        if kind == "S":
            expected[address][int(key, 16)] = value
        elif kind not in ("H", "N") or accounts[address][0 if kind == "H" else 2] != value:
            raise ValueError(f"unexpected account read at {address}")
    if height - 10 not in keys["0x1"]:
        raise ValueError("missing historical block hash slot")
    for key, value in modern["aliases.json"]["aliases"].items():
        expected["0x2"][int(key, 16)] = value
    expected["0x2"][0] = modern["history.json"]["alias_counter"]
    diff = first["update"]["state_diff"]
    written = {entry["contract_address"] for entry in diff["nonces"]}
    for entry in diff["storage_diffs"]:
        address = entry["address"]
        written.add(address)
        if any(int(x["key"], 16) not in keys[address] for x in entry["storage_entries"]):
            raise ValueError(f"uncovered write at {address}")
    if written - accounts.keys():
        raise ValueError("missing changed account")

    roots = dict(block_hash=proof["block_hash"], contracts_tree_root=proof["contracts_root"],
                 classes_tree_root=proof["classes_root"])
    for address in sorted(accounts, key=lambda x: int(x, 16)):
        nodes, storage = {}, {}
        leaf = _path(proof["nodes"], proof["contracts_root"], int(address, 16), nodes)
        class_hash, root, nonce = accounts[address]
        if leaf == "0x0":
            if (address in written or any(int(x, 16) for x in accounts[address])
                    or any(int(x, 16) for x in expected[address].values())):
                raise ValueError(f"absent account required at {address}")
            if include_absent:
                rpc = dict(global_roots=roots, classes_proof=[], contracts_storage_proofs=[],
                           contracts_proof=dict(nodes=_rows(nodes), contract_leaves_data=[]))
                yield dict(address=address, keys=[hex(k) for k in sorted(keys[address])],
                           proof=rpc, absent=True)
            continue
        slots = sorted(keys[address])
        if not slots or expected[address].keys() - keys[address]:
            raise ValueError(f"uncovered storage reads at {address}")
        for key in slots:
            value = _path(proof["nodes"], root, key, storage)
            if key in expected[address] and value != expected[address][key]:
                raise ValueError(f"storage read mismatch at {address} {key:#x}")
        if address in deleted:
            _deletion_edges(proof["nodes"], root, deleted[address], keys[address], storage)
            slots = sorted(keys[address])
        data = dict(class_hash=class_hash, storage_root=root, nonce=nonce)
        rpc = dict(global_roots=roots, classes_proof=[],
                   contracts_proof=dict(nodes=_rows(nodes), contract_leaves_data=[data]),
                   contracts_storage_proofs=[_rows(storage)])
        yield dict(address=address, keys=[hex(k) for k in slots], proof=rpc)
