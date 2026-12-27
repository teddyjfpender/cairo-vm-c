"""Negative controls for scoring authenticated executor trials."""
import unittest

import acceptance
from paired import observable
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
