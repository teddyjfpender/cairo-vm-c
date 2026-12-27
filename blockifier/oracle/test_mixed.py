"""Offline controls for the independent Cairo 0 proxy replay."""
from copy import deepcopy
from pathlib import Path
import sys
import unittest
from unittest.mock import Mock, patch

import connected
import mixed


class Mixed(unittest.TestCase):
    def test_trace_identity(self):
        block = dict(transactions=[
            dict(transaction=dict(sender_address=a, calldata=[]), receipt=dict(transaction_hash=h))
            for a, h in (("0xa", "0x1"), ("0xb", "0x2"))])
        root = {}
        for name, selector in mixed.SELECTORS.items():
            frame = dict(contract_address="0xb", entry_point_selector=selector, is_reverted=False,
                         calldata=[])
            delegate = dict(**frame, class_hash=mixed.IMPLEMENTATION, call_type="DELEGATE", calls=[])
            root[name] = dict(**frame, class_hash=mixed.PROXY, call_type="CALL", calls=[delegate])
        traces = [dict(transaction_hash="0x1", trace_root={}),
                  dict(transaction_hash="0x2", trace_root=root)]
        spec = dict(classes=list(mixed.LEGACY))

        def check(items):
            with patch.object(mixed.continuation, "load", return_value=items):
                mixed.trace_check(Path(), block, spec)

        check(traces)
        with self.assertRaises(ValueError):
            check(traces[::-1])
        for name in ("validate_invocation", "execute_invocation"):
            for field, value in (("call_type", "CALL"), ("contract_address", "0xa"),
                                 ("class_hash", "0x1"), ("entry_point_selector", "0x0"),
                                 ("is_reverted", True), ("calldata", ["0x1"])):
                bad = deepcopy(traces)
                bad[1]["trace_root"][name]["calls"][0][field] = value
                with self.assertRaises(ValueError):
                    check(bad)

    def test_legacy_identity(self):
        h, tree = mixed.PROXY, Mock()
        raw = {"program": {"data": ["0x1"]}}
        tree.class_nodes.read.return_value = 0
        with patch.object(mixed.continuation, "load", return_value=raw), \
                patch.object(mixed.legacy_hash, "class_hash", return_value=h) as verify:
            with self.assertRaises(ValueError):
                mixed.legacy_image(Path(), h, tree)
            with patch.dict(mixed.LEGACY, {h: mixed.continuation.digest(raw)}):
                self.assertEqual(mixed.legacy_image(Path(), h, tree), [h, "0x0", False, raw, None])
                verify.return_value = "0x1"
                with self.assertRaises(ValueError):
                    mixed.legacy_image(Path(), h, tree)
                verify.return_value = h
                tree.class_nodes.read.return_value = 1
                with self.assertRaises(ValueError):
                    mixed.legacy_image(Path(), h, tree)

    def test_connected_parent(self):
        queries = list(connected.requests())
        self.assertEqual(len(queries), len(dict(queries)))
        self.assertTrue(all(q[1] == {"block_number": 20060999} for _, q in queries))
        self.assertEqual([h for _, q in queries for h in q[2]], list(mixed.LEGACY))
        slots = [int(slot, 16) for _, q in queries for path in q[4]
                 if path["contract_address"] == "0x1" for slot in path["storage_keys"]]
        self.assertEqual(slots, list(range(mixed.HEIGHT - 10, connected.followup.LAST - 9)))

    def test_openings(self):
        spec = mixed.keys()
        self.assertEqual(len(set(spec["classes"])), 9)
        self.assertTrue(set(mixed.LEGACY) <= set(spec["classes"]))
        queries = [q for _, q in mixed.requests(spec)]
        self.assertTrue(all(q[1] == {"block_number": mixed.HEIGHT - 1} for q in queries))
        self.assertEqual([h for q in queries for h in q[2]], spec["classes"])
        self.assertIn(mixed.SLOT, [key for keys in spec["reads"].values() for key in keys])


def check_images(directory):
    """Exercise the real class hash independently of the whole-file digest."""
    from types import SimpleNamespace
    import window

    table = window.native.new_table()
    window.check(table, "Pedersen table")
    context = SimpleNamespace(table=table)

    def compute(*args):
        return window.window_roots.Roots.compute(context, *args)

    try:
        for h in mixed.LEGACY:
            image = mixed.continuation.load(directory / f"{h}.decoded.json")
            window.check(mixed.legacy_hash.class_hash(image, compute) == h, "original class")
            for field in ("hint", "abi", "word", "builtins", "selector", "offset", "version"):
                changed = deepcopy(image)
                program = changed["program"]
                if field == "hint":
                    program["hints"]["0"][0]["code"] += " "
                elif field == "abi":
                    changed["abi"][0]["name"] += "0"
                elif field == "word":
                    program["data"][1] = hex(int(program["data"][1], 16) ^ 1)
                elif field == "builtins":
                    program["builtins"].reverse()
                elif field == "version":
                    program["compiler_version"] = "0.10.2"
                else:
                    entry = changed["entry_points_by_type"]["EXTERNAL"][0]
                    entry[field] = hex(int(entry[field], 16) ^ 1)
                try:
                    actual = mixed.legacy_hash.class_hash(changed, compute)
                except ValueError:
                    if field != "version":
                        raise
                else:
                    window.check(field != "version" and actual != h, ("missed change", field))
            print(f"{h} passed seven class identity controls")
    finally:
        window.native.free_table(table)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--images":
        check_images(Path(sys.argv[2]))
    else:
        unittest.main()
