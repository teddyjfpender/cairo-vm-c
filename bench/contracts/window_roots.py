"""Bind a live execution journal to sparse RPC openings and 100 state roots.

Use the repository's pinned oracle Patricia updater with C Pedersen and
Poseidon. Only generated deltas, the delayed block hash and derived alias
writes advance the trie. Expected state updates never drive the updater.
"""
from collections import defaultdict
import ctypes as c
from functools import lru_cache
import gzip
from hashlib import sha256
from pathlib import Path
import json
import sys

import envelope
from frames import check, vm

OPENINGS = "cbf239e88de22670d04e64d2e423c938e92c159f42cb6320e947ead918845838"
pedersen = vm.bind("pedersen_fast", c.c_int, c.POINTER(vm.Felt), c.POINTER(vm.Felt), vm.Ptr)


def diff(storage, nonces, deployed):
    groups = defaultdict(list)
    for (address, key), value in sorted(storage.items()):
        groups[hex(address)].append(dict(key=hex(key), value=hex(value)))
    return dict(storage_diffs=[dict(address=a, storage_entries=entries) for a, entries in groups.items()],
                nonces=[dict(contract_address=a, nonce=hex(n)) for a, n in sorted(nonces.items())],
                deployed_contracts=[dict(address=a, class_hash=h) for a, h in sorted(deployed.items())])


def allocate(rows, aliases, counter):
    """Spec.aliasCandidates orders owners, then each owner's slots before its address."""
    owners = defaultdict(set)
    for row in rows:
        for a, k in row["storage"]:
            owners[a].add(k)
        for name in ("nonces", "deployed"):
            for key in row[name]:
                owners[int(key, 16)]
    edits = {}
    for owner in sorted(owners):
        check(owner >= 16, "reserved storage address")
        for key in [*sorted(owners[owner]), owner]:
            if key < 128:
                continue
            alias = aliases[key]
            if alias:
                check(128 <= alias < counter, "invalid alias")
            else:
                aliases[key] = edits[2, key] = counter
                counter += 1
    if edits:
        edits[2, 0] = counter
    return edits, counter


class Roots:
    def __init__(self, oracle, path, window):
        # Use the trusted CVM-216 checkout, not Python in the fixture directory.
        updater = oracle.resolve() / "state.py"
        check(sha256(updater.read_bytes()).hexdigest() ==
              "6f02b3133790735ebb329f4f35e59a57d0d4eb5ffe3cc2a83649b40b5c0b40bc",
              "unexpected Patricia updater")
        sys.path.insert(0, str(oracle.resolve()))
        try:
            import state
            check(updater == Path(state.__file__), "wrong oracle module")
        finally:
            sys.path.pop(0)
        raw = (path / "openings.json.gz").read_bytes()
        check(sha256(raw).hexdigest() == OPENINGS, "unrecognized opening archive")
        proof = json.loads(gzip.decompress(raw))
        history, anchor = window.modern["history.json"], window.anchor
        check(proof["height"] == anchor["height"] == 20060999 and
              proof["block_hash"] == anchor["parent"] == history["hashes"]["20060999"]
              and history["root"] == anchor["root"], "wrong prestate")
        self.parent = anchor["parent"]
        self.aliases = {int(k, 16): int(v, 16)
                        for k, v in window.modern["aliases.json"]["aliases"].items()}
        self.counter = int(history["alias_counter"], 16)
        self.table = window.table
        self.tree = state.State(lru_cache(maxsize=131072)(self.compute), proof, anchor["root"])
        self.tree.check_reads(anchor["reads"])
        self.tree.check_reads([("S", "0x2", hex(k), hex(v)) for k, v in self.aliases.items()] +
                              [("S", "0x2", "0x0", hex(self.counter))])

    def compute(self, operation, *args):
        if operation == "poseidon":
            return envelope.digest(args)
        a, b = (vm.Felt.parse(str(x)) for x in args)
        if operation == "ped":
            out = vm.Felt()
            check(pedersen(c.byref(out), (vm.Felt * 2)(a, b), self.table), "Pedersen")
            return int(out)
        check(operation == "pair", operation)
        cells = (vm.Felt * 3)(a, b, vm.Felt.parse("2"))
        check(envelope.poseidon(cells, cells), "Poseidon")
        return int(cells[0])

    def block(self, data, rows, delayed):
        block = data["block"]
        h = block["block_number"]
        expected = data["update"]
        check(block["parent_hash"] == self.parent and expected["block_hash"] == block["block_hash"]
              and hex(self.tree.root()) == expected["old_root"], (h, "block linkage"))
        self.tree.advance(diff({(1, h-10): delayed}, {}, {}))
        checkpoints = []
        for row in rows:
            before = hex(self.tree.root())
            after = self.tree.advance(diff(**row))
            checkpoints.append([before, after])
        edits, self.counter = allocate(rows, self.aliases, self.counter)
        after = self.tree.advance(diff(edits, {}, {}))
        check(after == expected["new_root"] == block["new_root"], (h, "state root", after))
        self.parent = block["block_hash"]
        return dict(block=h, final_root=after, transaction_roots=checkpoints)
