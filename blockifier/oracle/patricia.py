"""Starknet's state commitment from the opened part of its two trees.

A parent state arrives as nodes of the trees, each stored under its own hash, so
every read below an authenticated root is a proof. The new root of a block comes
from the changes that the executor reported, never from the expected update.
The rules are those of the Starknet specification: height 251, empty subtrees
are 0, a binary node is H(left, right) and an edge is H(child, path) + length.
Contracts and storage use Pedersen, classes use Poseidon.

A subtree in memory is None when empty, an int when only its hash is known, or
(length, path, child): an edge above a leaf or a binary node, length 0 without one.
"""
from functools import lru_cache
import gzip
from hashlib import sha256
import json
from types import SimpleNamespace

P = 2**251 + 17 * 2**192 + 1
HEIGHT = 251
LEAF = int.from_bytes(b"CONTRACT_CLASS_LEAF_V0", "big")
STATE = int.from_bytes(b"STARKNET_STATE_V0", "big")


def check(ok, detail):
    if not ok:
        raise ValueError(detail)


class Missing(ValueError):
    """An unopened node. A proof of `key` in the tree `label` shows it."""

    def __init__(self, label, key):
        super().__init__(f"no opening in {label} for {key:#x}")
        self.label, self.key = label, key


class Nodes:
    def __init__(self, pair, rows=()):
        self.pair, self.rows = pair, {}
        for expected, (length, x, y) in dict(rows).items():
            check(self.add(length, int(x, 16), int(y, 16)) == int(expected, 16), "node hash")

    def add(self, length, x, y):
        """Edge (length, child, path) or binary node (0, left, right)."""
        check(0 <= length <= HEIGHT and 0 <= x < P and 0 <= y < P and x, "malformed node")
        check(y < 1 << length if length else y, "malformed node")
        h = (self.pair(x, y) + length) % P
        check(self.rows.setdefault(h, (length, x, y)) == (length, x, y), "two nodes with one hash")
        return h

    def open(self, sub, height, label, prefix):
        if sub is None or sub == 0:
            return None
        if isinstance(sub, tuple):
            return sub
        if not height:
            return 0, 0, sub
        if sub not in self.rows:
            raise Missing(label, prefix << height)
        length, x, y = self.rows[sub]
        check(length <= height, "edge below the leaves")
        return (length, y, x) if length else (0, 0, sub)

    def halves(self, sub, height, label, prefix):
        length, path, child = sub
        if length:
            rest = length - 1, path & ((1 << (length - 1)) - 1), child
            return (None, rest) if path >> (length - 1) else (rest, None)
        if child not in self.rows:
            raise Missing(label, prefix << height)
        zero, left, right = self.rows[child]
        check(not zero, "edge below an edge")
        return left, right

    def seal(self, sub):
        if sub is None:
            return 0
        if isinstance(sub, int):
            return sub
        length, path, child = sub
        return self.add(length, child, path) if length else child

    def read(self, root, label, key):
        check(0 <= key < 1 << HEIGHT, "key")
        sub, prefix = root, 0
        for height in range(HEIGHT, 0, -1):
            sub = self.open(sub, height, label, prefix)
            if sub is None:
                return 0
            bit = key >> (height - 1) & 1
            sub = self.halves(sub, height, label, prefix)[bit]
            prefix = prefix << 1 | bit
        sub = self.open(sub, 0, label, prefix)
        return sub[2] if sub else 0

    def write(self, root, label, changes):
        check(all(0 <= k < 1 << HEIGHT and 0 <= v < P for k, v in changes.items()), "change")
        return self.seal(self._write(root, HEIGHT, label, 0, sorted(changes.items())))

    def _write(self, sub, height, label, prefix, changes):
        if not changes:
            return sub
        if not height:
            (_, value), = changes
            return (0, 0, value) if value else None
        sub = self.open(sub, height, label, prefix)
        parts = self.halves(sub, height, label, prefix) if sub else (None, None)
        bit = 1 << (height - 1)
        new = [self._write(part, height - 1, label, prefix << 1 | side,
                           [c for c in changes if bool(c[0] & bit) == bool(side)])
               for side, part in enumerate(parts)]
        new = [None if part == 0 else part for part in new]
        if new[0] is not None and new[1] is not None:
            return 0, 0, self.add(0, *map(self.seal, new))
        if new[0] is None and new[1] is None:
            return None
        # One side is left: its edge grows by a bit, so an unopened node has to be known.
        side = int(new[0] is None)
        length, path, child = self.open(new[side], height - 1, label, prefix << 1 | side)
        return length + 1, side << length | path, child


class State:
    """compute(name, *felts) has "ped", "pair" (Poseidon of two) and "poseidon" (of a list)."""

    def __init__(self, compute, proof, root):
        self.compute = compute
        self.nodes = Nodes(lambda x, y: compute("ped", x, y), proof["nodes"])
        self.class_nodes = Nodes(lambda x, y: compute("pair", x, y), proof["class_nodes"])
        self.contracts = int(proof["contracts_root"], 16)
        self.classes = int(proof["classes_root"], 16)
        check(self.root() == int(root, 16), "state commitment of the parent")
        self.accounts = {}
        for address, row in proof["accounts"].items():
            leaf = tuple(int(v, 16) for v in row)
            check(self.nodes.read(self.contracts, "contracts", int(address, 16)) == self.leaf(*leaf),
                  ("contract leaf", address))
            self.accounts[address] = leaf

    def leaf(self, cls, storage, nonce):
        if not (cls or storage or nonce):
            return 0
        ped = lambda x, y: self.compute("ped", x, y)
        return ped(ped(ped(cls, storage), nonce), 0)

    def root(self):
        return self.compute("poseidon", STATE, self.contracts, self.classes)

    def check_reads(self, rows):
        for kind, address, key, value in rows:
            cls, storage, nonce = self.accounts[address]
            actual = (cls if kind == "H" else nonce if kind == "N" else
                      self.nodes.read(storage, address, int(key, 16)))
            check(kind in "HNS" and actual == int(value, 16), ("parent read", kind, address, key))

    def check_classes(self, compiled):
        for h, value in compiled.items():
            leaf = self.compute("pair", LEAF, int(value, 16))
            check(self.class_nodes.read(self.classes, "classes", int(h, 16)) == leaf,
                  ("compiled class", h))

    def advance(self, diff):
        """Apply a state update of storage, nonces and new contracts. Returns the new root."""
        accounts = self.accounts.copy()
        changed = set()
        for row in diff["deployed_contracts"]:
            cls, storage, nonce = accounts[row["address"]]
            check(not cls, "the contract exists")
            accounts[row["address"]] = int(row["class_hash"], 16), storage, nonce
            changed.add(row["address"])
        for row in diff["nonces"]:
            cls, storage, _ = accounts[row["contract_address"]]
            accounts[row["contract_address"]] = cls, storage, int(row["nonce"], 16)
            changed.add(row["contract_address"])
        for group in diff["storage_diffs"]:
            address = group["address"]
            cls, storage, nonce = accounts[address]
            entries = {int(e["key"], 16): int(e["value"], 16) for e in group["storage_entries"]}
            check(len(entries) == len(group["storage_entries"]), "duplicate slot")
            accounts[address] = cls, self.nodes.write(storage, address, entries), nonce
            changed.add(address)
        self.contracts = self.nodes.write(self.contracts, "contracts", {
            int(a, 16): self.leaf(*accounts[a]) for a in changed})
        self.accounts = accounts
        return hex(self.root())


class Roots:
    """The part of bench/contracts/window_roots.py that window.py needs, on State."""

    def __init__(self, path, window):
        import window_roots

        raw = (path / "openings.json.gz").read_bytes()
        check(sha256(raw).hexdigest() == window_roots.OPENINGS, "unrecognized opening archive")
        proof = json.loads(gzip.decompress(raw))
        history, anchor = window.modern["history.json"], window.anchor
        check(proof["height"] == anchor["height"] and history["root"] == anchor["root"] and
              proof["block_hash"] == anchor["parent"] ==
              history["hashes"][str(anchor["height"])], "wrong parent")
        self.aliases = {int(k, 16): int(v, 16)
                        for k, v in window.modern["aliases.json"]["aliases"].items()}
        self.counter = int(history["alias_counter"], 16)
        self.tree = State(hashing(window.table), proof, anchor["root"])
        self.tree.check_reads(anchor["reads"])
        self.tree.check_reads([("S", "0x2", hex(k), hex(v)) for k, v in self.aliases.items()] +
                              [("S", "0x2", "0x0", hex(self.counter))])


def hashing(table):
    """Pedersen and Poseidon of this repository's library, for State."""
    import window_roots

    context = SimpleNamespace(table=table)
    return lru_cache(maxsize=131072)(lambda *args: window_roots.Roots.compute(context, *args))
