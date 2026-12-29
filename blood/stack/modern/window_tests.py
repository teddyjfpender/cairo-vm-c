"""Negative tests for the 0.14.4 verifier. Run from the repository root.

Uses the paired oracle's native dependencies but no mainnet archives.
"""
from collections import Counter
from contextlib import nullcontext
from copy import deepcopy
from unittest import TestCase, main
from unittest.mock import patch

import extended
import window_check as check
import window_counters as counters
import window_prepare as prepare


def empty_diff():
    return dict(storage_diffs=[], nonces=[], deployed_contracts=[])


def change(owner, key, value):
    return dict(address=owner, storage_entries=[dict(key=key, value=value)])


def fixture():
    anchor = dict(height=99, parent="0x63", root="0x10", classes={"0x5": {}},
                  reads=[["N", "0x80", "0x0", "0x0"], ["H", "0x80", "0x0", "0x5"]])
    archive = {"aliases.json": dict(aliases={"0x80": "0x0"}),
               "history.json": dict(hashes={"90": "0x5a", "91": "0x5b"}, alias_counter="0x81")}
    for i, height in enumerate((100, 101)):
        tx = dict(type="INVOKE", version="0x3", sender_address="0x80", nonce=hex(i), tip="0x0",
                  signature=["0x1", "0x2", "0x3"], calldata=[], account_deployment_data=[],
                  paymaster_data=[], nonce_data_availability_mode="L1", fee_data_availability_mode="L1",
                  resource_bounds={k: dict(max_amount="0x1", max_price_per_unit="0x2") for k in prepare.GAS})
        block = dict(block_number=height, parent_hash=hex(height - 1), block_hash=hex(height),
                     new_root=hex(17 + i), starknet_version="0.14.4", l1_da_mode="BLOB",
                     transactions=[dict(transaction=tx)], transaction_count=1, timestamp=10,
                     sequencer_address="0x3", **{k + "_price": dict(price_in_fri="0x1") for k in prepare.GAS})
        diff = empty_diff()
        diff["nonces"].append(dict(contract_address="0x80", nonce=hex(i + 1)))
        diff["storage_diffs"].append(change("0x80", "0x12", hex(i + 1)))
        if not i:
            diff["storage_diffs"].extend([change("0x2", "0x80", "0x81"), change("0x2", "0x0", "0x82")])
        update = dict(block_hash=hex(height), new_root=block["new_root"], old_root=hex(16 + i), state_diff=diff)
        archive[f"{height}.json"] = dict(block=block, update=update)
    return archive, anchor


@patch.object(prepare, "HEIGHTS", range(100, 102))
class Inputs(TestCase):
    def test_parent_only(self):
        # There are no traces or receipts at all in the fixture.
        archive, anchor = fixture()
        original = list(prepare.snapshots(archive, anchor, prepare.HEIGHTS))
        self.assertEqual(original[0][1][-8:], [2, 2, 0, 129, 2, 128, 0, 90])
        self.assertEqual(original[1][1][-11:], [3, 2, 0, 130, 2, 128, 129, 128, 18, 1, 91])
        archive["100.json"]["update"]["state_diff"]["storage_diffs"][1] = change("0x2", "0x80", "0x80")
        updated = list(prepare.snapshots(archive, anchor, prepare.HEIGHTS))
        self.assertEqual(original[0], updated[0])
        self.assertNotEqual(original[1], updated[1])

    def test_stale_nonce(self):
        archive, anchor = fixture()
        archive["101.json"]["block"]["transactions"][0]["transaction"]["nonce"] = "0x0"
        with self.assertRaisesRegex(ValueError, "parent nonce"):
            list(prepare.snapshots(archive, anchor, prepare.HEIGHTS))

    def test_isolation_excludes_system_aliases(self):
        archive, anchor = fixture()
        second, = prepare.snapshots(archive, anchor, [101], 0)
        self.assertEqual(second[1][-5:], [1, 128, 18, 1, 91])

    def test_duplicate_opening(self):
        _, anchor = fixture()
        anchor["reads"].append(anchor["reads"][0])
        with self.assertRaisesRegex(ValueError, "unique initial openings"):
            prepare.initial_state(anchor)


def result():
    return dict(height=100, hash="0x23", nonce=1, fee=1, l2=1, data=0, reverted=False,
                events=[], calls=[], writes=[], deployed=[], failure=[], steps=1, ec_op=0, syscalls=0, holes=0)


class ExtendedCoverage(TestCase):
    def test_fault_categories(self):
        trace = {"calls": [{"class_hash": "0xa", "entry_point_selector": "0x1"}]}
        self.assertEqual(extended.failure({"fault": 4}, trace, set()), "fault 4")
        self.assertEqual(extended.failure({"fault": 4}, trace, {"0xa"}), "missing with legacy class in trace")
        self.assertEqual(extended.failure({"fault": 8}, {}, set()), "unsupported instruction extension")
        self.assertEqual(extended.failure({"fault": 9}, {}, set()), "execution limit")
        for op in (b"Secp256k1Mul", b"Secp256r1Add"):
            self.assertEqual(extended.failure({"fault": 13, "op": op.hex()}, {}, set()),
                             "unsupported curve syscall")

    def test_incomplete_prefix_and_disagreement(self):
        data = {"block": {"transaction_count": 2}, "traces": [{}, {}]}
        height = extended.HEIGHTS.stop
        batch = [(height, [], data, "0x123")]
        counts, failed = Counter(), {}

        def faulty(index, size):
            return [{"hash": "0x1"}], [], {"tx": 1, "fault": 8}

        with patch.object(extended, "write_batches"), patch.object(extended, "expected"), \
                patch.object(extended, "verify") as verify, patch.object(extended, "worker") as worker:
            worker.side_effect = [nullcontext(faulty), nullcontext(faulty)]
            extended.check_group(None, None, {}, batch, set(), 4, counts, failed)
            verify.assert_called_once()
            self.assertEqual(counts["verified_receipts_including_prefixes"], 1)
            self.assertEqual(counts["complete_blocks"], 0)
            self.assertEqual(failed, {height: "unsupported instruction extension"})
            worker.side_effect = [nullcontext(faulty), nullcontext(lambda *_: ([], [], None))]
            with self.assertRaisesRegex(ValueError, "mode disagreement"):
                extended.check_group(None, None, {}, batch, set(), 4, counts, failed)


class Outputs(TestCase):
    def test_panic_byte_arrays_and_scalar_boundaries(self):
        marker = check.BYTE_ARRAY
        full = hex(int.from_bytes(b"a" * 31, "big"))
        encoded = [marker, "0x1", full, "0x620001", "0x3", "0x41"]
        self.assertEqual(list(check.panic_items(encoded)), [
            '"' + "a" * 31 + r'b\0\x01"', "0x41 ('A')"])
        self.assertEqual(list(check.panic_items([marker, "0x0", "0x0", "0x0"])), ['""'])
        for words in (encoded[:3], [marker, "0x0", "0x1", "0x0"],
                      [marker, "0x0", "0x1", "0x20"],
                      [marker, "0x1", hex(1 << 248), "0x0", "0x0"]):
            self.assertEqual(list(check.panic_items(words)), [check.panic_word(w) for w in words])

    def test_alias_squashing(self):
        parent = {("S", "0x2", "0x0"): "0x90", ("S", "0x2", "0x80"): "0x0",
                  ("S", "0x2", "0x81"): "0x0", ("S", "0x80", "0x82"): "0x0"}
        rows = [dict(result(), writes=[["0x80", "0x82", "0x7"]]),
                dict(result(), nonce=2, writes=[["0x80", "0x82", "0x0"], ["0x80", "0x81", "0x1"]],
                     aliases=[["0x81", "0x90"], ["0x80", "0x91"], ["0x0", "0x92"]])]
        txs = [dict(transaction=dict(sender_address="0x80"))] * 2
        actual = check.candidate(100, rows, txs, parent)
        self.assertEqual(len(actual["diff"]), 5)
        self.assertNotIn(["S", "0x80", "0x82", "0x0"], actual["diff"])
        for mutation in ([], rows[-1]["aliases"][:-1], [["0x0", "0x92"]] + rows[-1]["aliases"]):
            with self.assertRaisesRegex(ValueError, "alias allocation"):
                check.candidate(100, [rows[0], dict(rows[1], aliases=mutation)], txs, parent)

    def test_receipt_and_counter_mutations(self):
        row = result()
        want = {k: v for k, v in row.items() if k not in (*check.COUNTERS, "failure")}
        want["reason"] = None
        check.verify(row, want)
        for mutation in (dict(nonce=True), dict(reverted=0), dict(fee=2), dict(aliases=[["0x0", "0x1"]]),
                         dict(writes=[["0x2", "0x0", "0x80"]]), dict(steps=-1), dict(holes=False)):
            with self.assertRaises(ValueError):
                check.verify(dict(row, **mutation), want)
        with self.assertRaises(ValueError):
            check.verify(row, want, last=True)
        measured = {100: dict(transactions=1, **counters.total([row]))}
        counters.check([row], measured, 100)
        with self.assertRaisesRegex(ValueError, "C totals"):
            counters.check([dict(row, ec_op=1)], measured, 100)

    def test_message_fields_and_child_order(self):
        row = dict(result(), l1=26764, messages=[["0x80", "0x2", ["0x1"]]])
        want = {k: v for k, v in row.items() if k not in (*check.COUNTERS, "failure")}
        want["reason"] = None
        check.verify(row, want)
        for mutation in (dict(l1=0), dict(messages=[]), dict(messages=[["0x81", "0x2", ["0x1"]]])):
            with self.assertRaises(ValueError):
                check.verify(dict(row, **mutation), want)
        child = dict(contract_address="0x81", entry_point_selector="0x11", result=[], calls=[],
                     is_reverted=False, events=[], messages=[dict(order=0, to_address="0x3", payload=[])])
        parent = dict(child, contract_address="0x80", calls=[child],
                      messages=[dict(order=1, to_address="0x2", payload=["0x1"])])
        sent = []
        check.collect(parent, [], [], sent)
        self.assertEqual(sorted(sent), [(0, ["0x81", "0x3", []]), (1, ["0x80", "0x2", ["0x1"]])])

    def test_forwarded_panic(self):
        frames = [["0x80", "0x1", "0x2", ["0x626164", check.FAILED]], ["0x81", "0x3", "0x4", ["0x626164"]]]
        message = check.panic(frames)
        self.assertEqual(message.count("Error in contract"), 2)
        self.assertTrue(message.endswith("0x626164 ('bad').\n"))
        mismatched = deepcopy(frames)
        mismatched[1][3][0] = "0x0"
        self.assertNotEqual(check.panic(mismatched), message)
        with self.assertRaises(ValueError):
            check.panic([])
        with self.assertRaises(ValueError):
            check.panic_word("0x00")


class WorkTests(TestCase):
    def test_offsetting_step_errors_do_not_cancel(self):
        records = counters.transactions()
        height = next(h for h, rows in records.items() if len(rows) >= 2)
        rows = deepcopy(records[height])
        rows[0]["steps"] += 1
        rows[1]["steps"] -= 1
        counters.check(rows, counters.fixture(), height)
        for i in (0, 1):
            with self.assertRaisesRegex(ValueError, "C steps"):
                counters.check_transaction(rows[i], records, height, i)


if __name__ == "__main__":
    main()
