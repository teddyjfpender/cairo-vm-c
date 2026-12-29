"""Public tests for the full-cohort reporting gate, using aggregate metrics only."""
from copy import deepcopy
import json
from pathlib import Path
from unittest import TestCase, main

from report import verify_rotation
from verify_results import validate


class Reports(TestCase):
    def test_rotation_requires_each_position_once(self):
        order = {}
        widths = [1, 4, 8]
        for trial in range(1, 7, 2):
            for offset, group in enumerate((widths, widths[::-1])):
                for width in group:
                    order[width, "first", trial + offset] = len(order) + 1
            widths = widths[1:] + widths[:1]
        for i, width in enumerate(widths + widths[::-1]):
            order[width, "repeated", 1 + i // 3] = 19 + i
        verify_rotation(order)
        for invalid in (1, 3, 25, 2.0, True):
            with self.assertRaisesRegex(ValueError, "invalid width rotation"):
                verify_rotation({**order, (4, "first", 1): invalid})
        order.pop((8, "repeated", 2))
        with self.assertRaisesRegex(ValueError, "incomplete width rotation"):
            verify_rotation(order)

    def test_reject_partial_and_different_work(self):
        folder = Path(__file__).resolve().parents[2] / "results/window"
        chain = json.loads((folder / "chain.json").read_bytes())
        trial = json.loads((folder / "full-1.json").read_bytes())
        validate(chain, trial)
        for keys, value in (
            (("verification", "workers"), 4),
            (("verification", "rust_workers"), 4),
            (("faults",), {"20061099": {"fault": 1}}),
            (("shared", "heights"), trial["shared"]["heights"][:-1]),
            (("shared", "outputs_sha256"), "0" * 64),
            (("verification", "root"), "0x0"),
            (("shared", "reverted"), 0),
            (("shared", "syscalls"), trial["shared"]["syscalls"] - 1),
            (("mixed", "heights"), trial["mixed"]["heights"][::-1]),
            (("verification", "candidate_ns"), [1]),
        ):
            with self.subTest(keys=keys):
                bad = deepcopy(trial)
                target = bad
                for name in keys[:-1]:
                    target = target[name]
                target[keys[-1]] = value
                with self.assertRaises(ValueError):
                    validate(chain, bad)
        with self.assertRaises(ValueError):
            validate(dict(chain, rejected_in_both=[]), trial)
        parallel = deepcopy(trial)
        parallel.update(blood_workers=4)
        parallel["verification"].update(workers=4, rust_workers=4)
        with self.assertRaisesRegex(ValueError, "continuous validation"):
            validate(chain, parallel)
        validate(dict(chain, fast_workers=[1, 4]), parallel)


if __name__ == "__main__":
    main()
