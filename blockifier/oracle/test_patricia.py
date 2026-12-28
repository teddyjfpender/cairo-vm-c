"""The sparse trees of patricia.py against a plain recursive definition."""
import random
import unittest

from patricia import HEIGHT, Missing, Nodes, P, State


def pair(x, y):
    # Any injective-looking function serves here. The real hashes are checked on real roots.
    return (pow(x + 3, 3, P) * 5 + pow(y + 7, 5, P) * 11 + 1) % P


def plain(leaves, height=HEIGHT):
    """(hash, length, path) of the compressed tree over {key: value}."""
    leaves = {k: v for k, v in leaves.items() if v}

    def node(rows, h):
        if not rows:
            return None
        if not h:
            return 0, 0, rows[0][1]
        bit = 1 << (h - 1)
        left = node([r for r in rows if not r[0] & bit], h - 1)
        right = node([r for r in rows if r[0] & bit], h - 1)
        if left and right:
            return 0, 0, pair(seal(left), seal(right))
        side = int(not left)
        length, path, child = left or right
        return length + 1, side << length | path, child

    def seal(sub):
        length, path, child = sub
        return (pair(child, path) + length) % P if length else child

    top = node(sorted(leaves.items()), height)
    return seal(top) if top else 0


class Trees(unittest.TestCase):
    def test_random_updates(self):
        rng = random.Random(1)
        for _ in range(40):
            nodes, root, model = Nodes(pair), 0, {}
            for _ in range(12):
                near = rng.getrandbits(HEIGHT)
                changes = {}
                for _ in range(rng.randrange(1, 8)):
                    key = rng.choice([rng.getrandbits(HEIGHT), near ^ rng.getrandbits(3),
                                      *list(model)[:4]])
                    changes[key] = rng.choice([0, 0, rng.randrange(1, P)])
                root = nodes.write(root, "t", changes)
                model.update(changes)
                self.assertEqual(root, plain(model))
                for key in [*model, near ^ 9]:
                    self.assertEqual(nodes.read(root, "t", key), model.get(key, 0))

    def test_unopened_nodes(self):
        full = Nodes(pair)
        # Two leaves below one branch, a third far away.
        leaves = {5: 7, 4: 8, 1 << 250: 9}
        root = full.write(0, "t", leaves)
        far, = (h for h, (n, child, _) in full.rows.items() if child == 9)
        sparse = Nodes(pair)
        sparse.rows = {h: row for h, row in full.rows.items() if h != far}
        self.assertEqual(sparse.read(root, "t", 5), 7)
        with self.assertRaises(Missing) as caught:
            sparse.read(root, "t", 1 << 250)
        self.assertEqual(caught.exception.key >> 250, 1)
        # A write beside the unopened node works. A deletion that needs it says which.
        self.assertEqual(sparse.write(root, "t", {4: 1}), plain({**leaves, 4: 1}))
        with self.assertRaises(Missing) as caught:
            sparse.write(root, "t", {4: 0, 5: 0})
        self.assertEqual((caught.exception.label, caught.exception.key), ("t", 1 << 250))
        sparse.rows[far] = full.rows[far]
        self.assertEqual(sparse.write(root, "t", {4: 0, 5: 0}), plain({1 << 250: 9}))

    def test_rejects(self):
        nodes = Nodes(pair)
        for bad in ((0, 0, 1), (0, 1, 0), (1, 1, 2), (252, 1, 0), (-1, 1, 1), (0, P, 1)):
            with self.assertRaises(ValueError):
                nodes.add(*bad)
        good = pair(1, 2)
        Nodes(pair, {hex(good): (0, "0x1", "0x2")})
        with self.assertRaises(ValueError):
            Nodes(pair, {hex(good): (0, "0x2", "0x1")})

    def test_state(self):
        def compute(name, *args):
            out = {"ped": 1, "pair": 2, "poseidon": 3}[name]
            for x in args:
                out = pair(out, x)
            return out

        empty = dict(nodes={}, class_nodes={}, accounts={"0x1": ["0x0"] * 3, "0x9": ["0x0"] * 3},
                     contracts_root="0x0", classes_root="0x0")
        root = hex(compute("poseidon", int.from_bytes(b"STARKNET_STATE_V0", "big"), 0, 0))
        with self.assertRaises(ValueError):
            State(compute, empty, "0x1")
        state = State(compute, empty, root)
        edit = lambda v: dict(storage_diffs=[dict(address="0x1", storage_entries=[
            dict(key="0x3", value=v)])], nonces=[], deployed_contracts=[])
        self.assertNotEqual(state.advance(edit("0x4")), root)
        state.check_reads([["S", "0x1", "0x3", "0x4"], ["S", "0x1", "0x2", "0x0"]])
        with self.assertRaises(ValueError):
            state.check_reads([["S", "0x1", "0x3", "0x5"]])
        # An account without class, storage and nonce has no leaf: the old root again.
        self.assertEqual(state.advance(edit("0x0")), root)
        deployed = dict(storage_diffs=[], nonces=[dict(contract_address="0x9", nonce="0x1")],
                        deployed_contracts=[dict(address="0x9", class_hash="0x5")])
        state.advance(deployed)
        state.check_reads([["H", "0x9", "0x0", "0x5"], ["N", "0x9", "0x0", "0x1"]])
        with self.assertRaises(ValueError):
            state.advance(deployed)


if __name__ == "__main__":
    unittest.main()
