"""Negative controls. Only temporary copies of the Blood sources are changed."""

from contextlib import redirect_stdout
import io
from pathlib import Path
import shutil
import tempfile
import unittest

from check import HERE, verify
import chain
import fees
import journal
import metering
import transaction


class Controls(unittest.TestCase):
    def mutation(self, file, old, new, suite, error):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            path = root / "blood"
            path.mkdir()
            (root / "blockifier").mkdir()
            for name in ("schedules.h", "constants.h"):
                shutil.copy(HERE.parents[1] / "blockifier" / name, root / "blockifier" / name)
            for source in HERE.parent.glob("*.blood"):
                shutil.copy(source, path)
            source = path / file
            text = source.read_text()
            self.assertIn(old, text)
            source.write_text(text.replace(old, new, 1))
            with self.assertRaisesRegex(ValueError, error), redirect_stdout(io.StringIO()):
                for name, declarations, cases in suite.proofs(path):
                    verify(name, declarations, cases, None)

    def test_omitted_guard_operand(self):
        self.mutation("charges.blood", "u.vm.ec |", "", fees, "guard.*got sat")

    def test_changed_resource_rate(self):
        self.mutation("charges.blood", "vm.ec * 256", "vm.ec * 255", fees, "l2.*got sat")

    def test_intermediate_overflow(self):
        self.mutation("charges.blood", "113 * words", "4294967296 * words",
                      fees, "intermediates.*got sat")

    def test_missing_upper_limb(self):
        self.mutation("field.blood", " | (x.d ^ y.d)", "", journal, "full equality.*got sat")

    def test_missing_write_undo(self):
        self.mutation("calls.blood", "h.storage[j].value = h.writes[i].old", "",
                      journal, "review restore")

    def test_wrong_compatibility_cap(self):
        self.mutation("window_info.blood", "tx.tip <= 0x746a5288000", "tx.tip <= 0x746a5288001",
                      transaction, "tip threshold.*got sat")

    def test_missing_sierra_charge(self):
        self.mutation("settlement.blood", "vm + s.sierra +", "vm +", fees,
                      "window-price.*l2.*got sat")

    def test_wrong_keccak_charge(self):
        self.mutation("window_calls.blood", "rounds * 165137", "rounds * 165136",
                      metering, "gas per full block.*got sat")

    def test_incomplete_overlay(self):
        self.mutation("registry.blood", "observed: [u64; 512]", "observed: [u64; 64]",
                      chain, "observation bitmap")

    def test_wrong_message_charge(self):
        self.mutation("settlement.blood", "1380 * payload", "1379 * payload",
                      fees, "window-price.*l1.*got sat")

    def test_bad_deployment_debit(self):
        self.mutation("window_calls.blood", "137120 + 4850", "137120 + 4851", metering,
                      "syscalls.*Deploy.*got sat")

    def test_skipping_a_group(self):
        self.mutation("system.blood", "remaining -= n", "remaining -= 1", metering, "review execute_span")

    def test_wrong_nonce_increment(self):
        self.mutation("settlement.blood", "s.run.host.nonce += 1", "s.run.host.nonce += 2",
                      transaction, "review admit")

    def test_double_charge_on_repeated_write(self):
        self.mutation("settlement.blood", "if touched[w.index] { continue }", "",
                      journal, "review window_price storage walk")

    def test_accept_stale_read(self):
        self.mutation("scheduler.blood", "!eqf(item.initial,", "eqf(item.initial,",
                      chain, "review unchanged")

    def test_omit_fee_precondition(self):
        self.mutation("scheduler.blood", "coverage(s.run.host, e.token, next.payer, next.maximum)?", "",
                      chain, "review ordered_tx")

    def test_missing_previous_nonce_check(self):
        self.mutation("chain.blood", "if value != tx.previous { fail .Transaction }", "",
                      chain, "review check_nonce")

    def test_cache_omits_second_input(self):
        self.mutation("memo.blood", " && eqf(y, entry.y)", "", chain, "both operands.*got sat")

    def test_rejected_inconsistent_premises(self):
        with self.assertRaisesRegex(ValueError, "precondition.*got unsat"):
            verify("empty", "", [("vacuous", "false", "false")], None)


if __name__ == "__main__":
    unittest.main()
