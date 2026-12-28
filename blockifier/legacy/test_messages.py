"""Check Cairo 0 message ranges and typed replay hints."""
import unittest

from compile import KINDS, PRIME, SIGNED_DIVREM, lower, message_ranges


class Ranges(unittest.TestCase):
    def test_ranges(self):
        msg = dict(name="error_message", start_pc=0, end_pc=5)
        for major in (2, 3):
            self.assertEqual(message_ranges(None, 5, major), [])
            self.assertEqual(message_ranges([{"name": "other"}], 5, major), [])
        self.assertEqual(message_ranges([msg], 5, 3), [(0, 5)])
        with self.assertRaisesRegex(ValueError, "ABI 3"):
            message_ranges([msg], 5, 2)
        for bad in ({}, [None], [{}], [dict(msg, name=1)], [dict(msg, start_pc=False)],
                    [dict(msg, end_pc="5")], [dict(msg, start_pc=-1)], [dict(msg, end_pc=6)],
                    [dict(msg, start_pc=5)], [dict(msg, start_pc=6)], [{"name": "error_message"}]):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                message_ranges(bad, 5, 3)


class SignedDivision(unittest.TestCase):
    def test_exact_source_and_output_span(self):
        names = ("value", "div", "bound", "r", "biased_q")
        values = ("fp + (-5)", "fp + (-4)", "fp + (-3)", "[fp + (-6)]", "[fp + (-6)] + 1")
        refs = [dict(value=f"[cast({v}, felt*)]") for v in values]
        flow = dict(reference_ids={key: i for i, key in enumerate(names)})
        hint = dict(code=SIGNED_DIVREM, flow_tracking_data=flow)
        program = dict(data=["0x0"], prime=hex(PRIME), hints={"0": [hint]},
                       builtins=["range_check"], reference_manager=dict(references=refs))
        image = dict(program=program, entry_points_by_type={})
        self.assertEqual(KINDS.index("SIGNED_DIVREM"), 63)
        self.assertEqual(lower(image)[3], [(0, "SIGNED_DIVREM", [
            (1, 1, -5, 0), (1, 1, -4, 0), (1, 1, -3, 0), (2, 1, -6, 0)])])
        for changed in ("[fp + (-6)]", "[fp + (-6)] + 2", "[fp + (-7)] + 1", "fp + (-5)"):
            refs[-1]["value"] = f"[cast({changed}, felt*)]"
            with self.subTest(changed=changed), self.assertRaisesRegex(ValueError, "nonadjacent"):
                lower(image)
        hint["code"] += " "
        with self.assertRaisesRegex(ValueError, "unknown Cairo 0 hint"):
            lower(image)


if __name__ == "__main__":
    unittest.main()
