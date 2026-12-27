"""Negative controls for scoring authenticated executor trials."""
from io import BytesIO
import json
import unittest
from unittest.mock import Mock, patch

import continuation
import rpc

import acceptance
from paired import observable


class Evidence(unittest.TestCase):
    def setUp(self):
        self.row = dict(first=20061000, last=20061099, classes=75, root=acceptance.ROOT,
                        SUCCEEDED=279, REVERTED=95, events=1525, chained_os=True,
                        workers=4, rust_workers=4, migration_checked=False,
                        additional_rust_reads={}, candidate_ns=[100], rust_ns=[1100])

    def test_equal_workers(self):
        self.assertEqual(acceptance.check_window(self.row, True, 4), (100, 1100))
        serial = dict(self.row, workers=1, rust_workers=1, chained_os=False, migration_checked=True)
        del serial["additional_rust_reads"]
        self.assertEqual(acceptance.check_window(serial, False, 1), (100, 1100))

    def test_map_order_only(self):
        first = dict(number=12, receipts=[{"events": [1, 2]}, {"events": []}],
                     diff=[["N", "a", "0", "1"], ["S", "b", "1", "2"]])
        reordered = dict(first, diff=first["diff"][::-1])
        self.assertNotEqual(observable(first), observable(reordered))
        expected = observable(first, unordered=True)
        self.assertEqual(expected, observable(reordered, unordered=True))
        for bad in (dict(first, diff=first["diff"] * 2),
                    dict(first, number=13),
                    dict(first, receipts=first["receipts"][::-1]),
                    dict(first, receipts=[{"events": [2, 1]}, {"events": []}])):
            self.assertNotEqual(expected, observable(bad, unordered=True))

    def test_no_score(self):
        for field, value in (
            ("root", "0"), ("first", 20061001), ("REVERTED", 94), ("events", 0),
            ("chained_os", False), ("workers", 1), ("rust_workers", 1),
            ("capture_verification_only", True), ("captures", 100),
            ("candidate_ns", [1, 1]), ("rust_ns", [False]), ("rust_ns", [0]),
        ):
            with self.subTest(field=field):
                with self.assertRaises(ValueError):
                    acceptance.check_window({**self.row, field: value}, True, 4)
        del self.row["additional_rust_reads"]
        with self.assertRaises(ValueError):
            acceptance.check_window(self.row, True, 4)


class Continuation(unittest.TestCase):
    def test_batch(self):
        rows = [dict(id=i, result=10*i, jsonrpc="2.0") for i in (1, 2)]
        requests = [("getBlockWithReceipts", {}), ("getStateUpdate", {})]

        def simulate(reply):
            with patch.object(rpc, "urlopen", return_value=BytesIO(json.dumps(reply).encode())):
                return rpc.read(requests)

        self.assertEqual(simulate(rows[::-1]), [10, 20])
        for bad in (rows[:1], rows[:1]*2, [rows[0], dict(rows[1], error={})],
                    [rows[0], dict(rows[1], id=3)]):
            with self.assertRaises(ValueError):
                simulate(bad)

    def test_missing_legacy_commitment(self):
        block = dict(block_hash="0xa", transaction_commitment="0x0",
                     transactions=[{"receipt": {"transaction_hash": "0xb"}}])
        alternate = dict(block_hash="0xa", transactions=["0xb"], transaction_commitment="0xc")
        for bad in (dict(alternate, block_hash="0x0"), dict(alternate, transactions=[]),
                    dict(alternate, transaction_commitment="0x0")):
            with patch.object(rpc, "read", return_value=[bad]), self.assertRaises(ValueError):
                rpc.complete_commitment(block, {})
        with patch.object(rpc, "read", return_value=[alternate]):
            rpc.complete_commitment(block, {})
        self.assertEqual(block["transaction_commitment"], "0xc")

    def test_reject_false_openings(self):
        tree = Mock(contracts=1, classes=2, accounts={})
        tree.nodes.add.return_value = 3
        tree.nodes.read.return_value = 4
        tree.leaf.return_value = 5
        proof = dict(global_roots=dict(contracts_tree_root="0x1", classes_tree_root="0x2",
                                        block_hash="0xff"),
                     contracts_proof=dict(nodes=[], contract_leaves_data=[
                         dict(class_hash="0x1", storage_root="0x2", nonce="0x3")]),
                     classes_proof=[], contracts_storage_proofs=[])
        query = ("getStorageProof", {}, [], ["0x1"], [])
        with self.assertRaisesRegex(ValueError, "wrong parent"):
            list(continuation.include(tree, "0xfe", query, proof))
        with self.assertRaisesRegex(ValueError, "unverified contract"):
            list(continuation.include(tree, "0xff", query, proof))
        self.assertEqual(tree.accounts, {})
        node = dict(node_hash="0x4", node=dict(left="0x1", right="0x2"))
        with self.assertRaisesRegex(ValueError, "node hash"):
            continuation.add_nodes(tree.nodes, [node])

    def test_no_mixed_score(self):
        row = dict(first=20061000, last=continuation.LAST, classes=81, root=acceptance.ROOT)
        with self.assertRaisesRegex(ValueError, "wrong archive"):
            acceptance.check_window(row, True, 1)


if __name__ == "__main__":
    unittest.main()
