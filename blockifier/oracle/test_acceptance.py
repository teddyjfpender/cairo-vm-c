"""Negative controls for scoring authenticated executor trials."""
import unittest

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


if __name__ == "__main__":
    unittest.main()
