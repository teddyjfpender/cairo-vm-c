"""Keep Python message lowering aligned with the Rust Cairo 0 loader."""
import unittest

from compile import message_ranges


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


if __name__ == "__main__":
    unittest.main()
