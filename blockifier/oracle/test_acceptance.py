"""Negative controls for scoring authenticated executor trials."""
from io import BytesIO, StringIO
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import Mock, patch

import continuation
import followup
import rpc

import acceptance
from build import vm_override
from paired import observable, send
from full_receipts import summarize, validate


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

    def test_vm_override(self):
        self.assertEqual(vm_override({}), [])
        with TemporaryDirectory() as tmp:
            path = Path(tmp) / "two words"
            env = {"CAIRO_VM_C": str(path)}
            path.mkdir()
            with self.assertRaises(FileNotFoundError):
                vm_override(env)
            binding = path / "bindings/rust"
            binding.mkdir(parents=True)
            self.assertEqual(vm_override(env),
                             ["--config", "paths=" + json.dumps([str(binding.resolve())])])
            self.assertEqual(env["CAIRO_VM_C"], str(path.resolve()))

    def test_send(self):
        rows = ['{"streamed_classes":2}\n', '["a"]\n', '["b"]\n']
        child = Mock(stdin=StringIO())
        send(child, "candidate", "classes", rows)
        self.assertEqual(child.stdin.getvalue(), "".join(rows))
        child = Mock()
        child.stdin.writelines.side_effect = BrokenPipeError
        child.wait.return_value = -9
        with self.assertRaisesRegex(RuntimeError, "baseline.*100.*signal 9"):
            send(child, "baseline", 100, rows)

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
            ("full_receipts", []), ("capture_summary", {}), ("full_execution_only", True),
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
        for bad in (rows[:1], rows[:1]*2, [dict(rows[0], id=True), rows[1]],
                    [rows[0], dict(rows[1], error={})],
                    [rows[0], dict(rows[1], id=3)]):
            with self.assertRaises(ValueError):
                simulate(bad)

    def test_duplicate_rpc_key(self):
        bad = b'[{"id":1, "jsonrpc":"2.0", "result":{}, "result":{}}]'
        with patch.object(rpc, "urlopen", return_value=BytesIO(bad)):
            with self.assertRaisesRegex(ValueError, "duplicate JSON key"):
                rpc.read([("chainId",)])

    def test_trace_capture(self):
        timeout = [dict(id=1, jsonrpc="2.0", error=dict(
            code=-32603, data={"error": "Timed out fetching block traces from the feeder gateway"}))]
        with patch.object(rpc, "urlopen", return_value=BytesIO(json.dumps(timeout).encode())):
            with self.assertRaises(rpc.TraceTimeout):
                rpc.read([("traceBlockTransactions", {"block_number": 100})])
        with TemporaryDirectory() as tmp:
            directory = Path(tmp)
            rows = [dict(transaction_hash=h) for h in ("0xa", "0xb")]
            block = dict(transactions=[dict(receipt=row) for row in rows])
            (directory / "100.json").write_text(json.dumps(dict(block=block)))
            path = directory / "traces-100.json"
            for bad in ([], rows[::-1], rows + rows):
                with patch.object(rpc, "read", return_value=[bad]), self.assertRaises(ValueError):
                    rpc.capture_traces(directory, 100, 100)
                self.assertFalse(path.exists())
            with patch.object(rpc, "read", side_effect=TimeoutError), self.assertRaises(TimeoutError):
                rpc.capture_traces(directory, 100, 100)
            self.assertFalse(path.exists())
            with patch.object(rpc, "read", side_effect=[TimeoutError, [rows]]) as read:
                rpc.capture_traces(directory, 100, 100)
                rpc.capture_traces(directory, 100, 100)
                self.assertEqual(read.call_count, 2)
            self.assertEqual(continuation.load(path), rows)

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

    def test_noncanonical_openings(self):
        for value in ("0x00", "0xA", "-0x1", hex(2**251 + 17 * 2**192 + 1)):
            with self.assertRaisesRegex(ValueError, "noncanonical"):
                continuation.felt(value)
        for length in (0, True, 252):
            edge = dict(node_hash="0x1", node=dict(length=length, child="0x2", path="0x0"))
            with self.assertRaisesRegex(ValueError, "edge length"):
                continuation.add_nodes(Mock(), [edge])

    def test_deletion_siblings_are_verifier_only(self):
        tree = Mock(contracts=1, classes=2, accounts={"0x3": (4, 5, 6)})
        tree.nodes.read.return_value = 7
        proof = dict(global_roots=dict(contracts_tree_root="0x1", classes_tree_root="0x2",
                                        block_hash="0xff"),
                     contracts_proof=dict(nodes=[], contract_leaves_data=[]),
                     classes_proof=[], contracts_storage_proofs=[[]])
        keys = [dict(contract_address="0x3", storage_keys=["0x4"])]
        query = ("getStorageProof", {}, [], [], keys)
        with self.assertRaisesRegex(ValueError, "storage proof groups"):
            bad = dict(proof, contracts_storage_proofs=[])
            list(continuation.include(tree, "0xff", query, bad))
        self.assertEqual(list(continuation.include(tree, "0xff", query, proof)), [])
        tree.nodes.read.assert_called_once_with(5, "0x3", 4)
        tree.nodes.read.side_effect = ValueError("missing path")
        with self.assertRaisesRegex(ValueError, "missing path"):
            list(continuation.include(tree, "0xff", query, proof))

    def test_unrecognized_casm(self):
        fake = dict(bytecode=["0x0"], hints=[])
        altered = dict(fake, hints=[[0, ["altered"]]])
        self.assertNotEqual(continuation.digest(fake), continuation.digest(altered))
        with TemporaryDirectory() as tmp, patch.object(continuation, "FIRST", 1), \
                patch.object(continuation, "LAST", 1), patch.object(continuation, "FINAL", "0xf"), \
                patch.object(continuation, "CLASSES", {"0x1": ([1, 7, 0], continuation.digest(fake))}):
            directory = Path(tmp)
            row = dict(block=dict(block_number=1, starknet_version="0.14.4",
                                  block_hash="0xf", transactions=[]))
            (directory / "1.json").write_text(json.dumps(row))
            (directory / "0x1.casm.json").write_text(json.dumps(altered))
            with self.assertRaisesRegex(ValueError, "unrecognized class"):
                continuation.extend(directory, Mock(), {"classes": {}}, {})

    def test_block_profile(self):
        row = dict(transaction=dict(type="INVOKE", version="0x3"), receipt=dict(type="INVOKE"))
        block = dict(block_number=1, starknet_version="0.14.4", block_hash="0xf", transactions=[row])
        invalid = [dict(block, block_number=2), dict(block, starknet_version="0.13.0"),
                   dict(block, block_hash="0x0"), dict(block, transactions=[
                       dict(row, receipt=dict(type="DEPLOY"))])]
        for bad in invalid:
            with patch.object(continuation, "load", return_value=dict(block=bad)), \
                    self.assertRaises(ValueError):
                continuation.blocks(Path(), {}, 1, 1, "0xf")

    def test_independent_openings(self):
        spec = followup.keys()
        queries = [q for _, q in followup.requests(spec)]
        self.assertEqual(set(followup.HISTORY), {str(i) for i in range(followup.FIRST-10, followup.FIRST)})
        self.assertEqual(followup.HISTORY[str(continuation.LAST)], continuation.FINAL)
        self.assertNotEqual(followup.PARENT, continuation.PARENT)
        self.assertEqual([h for q in queries for h in q[2]], spec["classes"])
        self.assertEqual(len(set(spec["classes"])), len(spec["classes"]))
        self.assertIn("0x0", spec["reads"]["0x2"])  # Fresh alias counter.
        self.assertTrue(all(q[1] == {"block_number": followup.PARENT} for q in queries))
        paths = [(g["contract_address"], k) for q in queries if q[3]
                 for g in q[4] for k in g["storage_keys"]]
        self.assertEqual(len(set(paths)), len(paths))
        delayed = [int(k, 16) for a, k in paths if a == "0x1"]
        self.assertEqual(delayed, list(range(followup.FIRST-10, followup.LAST-9)))

    def test_no_mixed_score(self):
        for first, last in ((20061000, continuation.LAST), (followup.FIRST, followup.LAST)):
            row = dict(first=first, last=last, classes=75, root=acceptance.ROOT)
            with self.assertRaisesRegex(ValueError, "wrong archive"):
                acceptance.check_window(row, True, 1)


class FullReceipts(unittest.TestCase):
    def setUp(self):
        arm = dict(execution_witness_ns=40, retain_ns=30, encode_ns=20, total_ns=90, bytes=410)
        self.row = dict(c=arm, rust={**arm, "execution_witness_ns": 130, "total_ns": 180},
                        transactions=4, paid_reverts=1, rust_first=True,
                        additional_rust_capture_reads=[0] * 4)

    def test_totals_and_parallel_extras(self):
        validate(self.row, 4, 1, True)
        trial = [self.row, self.row]
        result = summarize([trial, trial])
        self.assertEqual(result["full_speedup"], 2)
        self.assertEqual(result["rust"]["total_ns"], [360, 360])
        audited = dict(self.row, additional_rust_capture_reads=[1, 0, 0, 0])
        validate(audited, 4, 1, True, audit=True)
        self.assertNotIn("full_speedup", summarize([trial, [audited]]))
        with self.assertRaises(ValueError):
            validate(audited, 4, 1, True)

    def test_missing_work(self):
        for field, value in (("transactions", 3), ("paid_reverts", 0), ("rust_first", False),
                             ("additional_rust_capture_reads", [False] * 4)):
            with self.assertRaises(ValueError):
                validate({**self.row, field: value}, 4, 1, True)
        for k, v in (("total_ns", 80), ("bytes", 401), ("retain_ns", 0),
                     ("execution_witness_ns", True), ("encode_ns", -1)):
            with self.assertRaises(ValueError):
                validate(dict(self.row, c={**self.row["c"], k: v}), 4, 1, True)


if __name__ == "__main__":
    unittest.main()
