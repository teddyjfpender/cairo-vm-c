"""The driver for public windows, with a node made of rows, and the sums of matrix.py."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

import continuation
import matrix
import rpc
import span


class Windows(unittest.TestCase):
    manifest = dict(first=100, last=101, parent_root="0x1", root="0x2", counts=[1, 0, 3],
                    hashes={"99": "0x9", "100": "0xa", "101": "0xb"},
                    classes={"0xc": [[1, 7, 0], "aa"]}, reads={"0x5": ["0x1", "0x2"], "0x6": []},
                    history=["0x4"], siblings=[["contracts", "0x8"], ["0x5", "0x3"]])

    def test_queries(self):
        rows = dict(span.queries(self.manifest))
        self.assertEqual(list(rows), ["proof-0.json", "history.json", "sibling-0.json", "sibling-1.json"])
        _, at, classes, contracts, storage = rows["proof-0.json"]
        self.assertEqual((at, classes, contracts), ({"block_number": 99}, ["0xc"], ["0x5", "0x6", "0x1"]))
        # The system's block hashes ten blocks back belong to every window.
        self.assertEqual(storage[-1], dict(contract_address="0x1", storage_keys=["0x5a", "0x5b"]))
        self.assertEqual(rows["history.json"][2:],
                         ([], ["0x1"], [dict(contract_address="0x1", storage_keys=["0x4"])]))
        self.assertEqual(rows["sibling-0.json"][2:], ([], ["0x8"], []))
        self.assertEqual(rows["sibling-1.json"][2:],
                         ([], [], [dict(contract_address="0x5", storage_keys=["0x3"])]))

    def test_manifest_file(self):
        with TemporaryDirectory() as folder:
            path = Path(folder) / "m.json"
            span.write(path, self.manifest)
            self.assertEqual(span.load(path), self.manifest)
            with self.assertRaises(FileExistsError):
                span.write(path, self.manifest)

    def test_missing_contract(self):
        def read(batch):
            if any(q == "absent" for q in batch):
                raise ValueError("invalid RPC reply 1: {'code': 20, 'message': 'Contract not found'}")
            return [q.upper() for q in batch]

        with patch.object(rpc, "read", read):
            self.assertEqual(span.answers(["a", "absent", "b"]), ["A", "0x0", "B"])
        with patch.object(rpc, "read", side_effect=ValueError("{'code': 24}")):
            with self.assertRaises(ValueError):
                span.answers(["a", "b"])

    def test_pinned_image(self):
        good, bad = dict(bytecode=[1]), dict(bytecode=[2])
        replies = [dict(sierra_program=["0x1", "0x7", "0x0", "0x5"]), bad | dict(bytecode_segment_lengths=[1]),
                   dict(sierra_program=["0x1", "0x7", "0x0", "0x5"]),
                   good | dict(bytecode_segment_lengths=[0])]
        with TemporaryDirectory() as folder, patch.object(rpc, "read", lambda _: [replies.pop(0)]):
            pin = [[1, 7, 0], continuation.digest(good)]
            self.assertEqual(span.image(Path(folder), "0xc", 99, pin), [good, [1, 7, 0]])
            # Again from the file, without the node. Another pin is refused after ten tries.
            self.assertEqual(span.image(Path(folder), "0xc", 99, pin), [good, [1, 7, 0]])
            replies = [dict(sierra_program=["0x1", "0x7", "0x0"]), bad] * 10
            with self.assertRaises(ValueError):
                span.image(Path(folder), "0xc", 99, [[1, 7, 0], "other"])

    def test_calls_of_failed_transactions(self):
        inner = dict(contract_address="0x2", class_hash="0xb", calls=[])
        traces = [dict(trace_root=dict(
            validate_invocation=dict(contract_address="0x1", class_hash="0xa", calls=[inner]),
            execute_invocation=dict(revert_reason="no"), fee_transfer_invocation=None, type="INVOKE"))]
        self.assertEqual(list(span.called(traces)), [("0x1", "0xa"), ("0x2", "0xb")])

    def test_class_of_an_untraced_contract(self):
        """Discovery stops where the executor needs a class that it was not given."""
        script = ("#!/usr/bin/env python3\nimport json\ninput(), input()\n"
                  "print(json.dumps(dict(missing=[['S', '0x5', '0x1'], ['H', '0x5', '0x0']])))\ninput()\n"
                  "print(json.dumps(dict(missing=[['C', '0xd', '0x0']])))\ninput()\n"
                  "print(json.dumps(dict(receipts=[])))\n")
        node = {("S", "0x5", "0x1"): "0x3", ("H", "0x5", "0x0"): "0xc"}
        data = [dict(block=dict(block_number=100, transactions=[]))]
        with TemporaryDirectory() as folder:
            exe = Path(folder) / "exe"
            exe.write_text(script)
            exe.chmod(0o755)
            for known, wanted, asked in (([], {"0xc"}, 2), (["0xc"], {"0xc", "0xd"}, 2),
                                         (["0xc", "0xd"], {"0xc", "0xd"}, 2)):
                values, classes = {}, set(known)
                ask = lambda rows: values.update((tuple(r), node[tuple(r)]) for r in rows)
                images = {h: [{}, None] for h in known}
                self.assertEqual(span.run(exe, data, {"90": "0x1"}, images, values, classes, ask), asked)
                self.assertEqual((classes, values), (wanted, node))


class Sums(unittest.TestCase):
    def test_turns(self):
        rows = [matrix.turns(["a", "b", "c"], i) for i in range(3)]
        self.assertEqual([list(x) for x in zip(*rows)], [["a", "b", "c"], ["b", "c", "a"], ["c", "a", "b"]])

    def test_summary(self):
        row = lambda *ns: dict(block_ns=[[n, n - 1, n - 3] for n in ns], retries=1, cpu_ns=8, rss=4)
        out = matrix.compact(row(10, 30, 20), [2, 3])
        self.assertEqual((out["ns_2"], out["ns_3"], out["p95_3"], out["again_3"]), (40, 60, 30, 54))
        once = matrix.compact(dict(row(), block_ns=[[5]]), [1])
        self.assertNotIn("again_1", once)
        rounds = [dict(a=matrix.compact(row(n), [1]), b=matrix.compact(row(10), [1])) for n in (20, 5, 30)]
        got = matrix.summary(dict(rounds=rounds), "a")
        self.assertEqual(got["b"]["ns_1"], dict(median=10, low=10, high=10, ratio=2, wins=2))
        self.assertEqual(got["a"]["ns_1"]["median"], 20)


if __name__ == "__main__":
    unittest.main()
