"""Offline controls for the four Perseverance windows. No executor required."""
from contextlib import redirect_stdout
from io import StringIO
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

import check_speed
import crossed
import four


def timing(c, rust):
    return dict(candidate_ns=[c], rust_ns=[rust], median_ms=c / 1e6,
                rust_ms=rust / 1e6, speedup=rust / c)


def fixtures(trials=3, ratio=11):
    data = {}
    for blocks, expected in four.WINDOWS.items():
        for width in (1, 4):
            for n in range(1, trials + 1):
                t = blocks * 10000 + width * 100 + n
                for stage, c in (("before", 2*t), ("after", t)):
                    row = dict(expected, first=20061000, last=20061000 + blocks - 1,
                               workers=width, rust_workers=width, chained_os=True,
                               migration_checked=width == 1, last_round_retries=0,
                               **timing(c, ratio*t))
                    if width == 4:
                        row.update(last_round_retries=n, additional_rust_reads={"20061009": [[2, 0, 0, 0]]})
                    data[f"{stage}-{blocks}-{width}-{n}.json"] = row
    return data


class Four(unittest.TestCase):
    def test_two_different_medians(self):
        raw = fixtures()
        for n, (old, new) in enumerate(zip([(10, 200), (40, 100), (100, 600)],
                                           [(30, 150), (20, 500), (70, 300)]), 1):
            raw[f"before-100-1-{n}.json"].update(timing(*old))
            raw[f"after-100-1-{n}.json"].update(timing(*new))
        result = four.score(raw, 3)
        rows = result["rows"]
        self.assertEqual(rows["100-1"]["before"]["speedup"], 200/40)
        self.assertEqual(rows["100-1"]["after"]["speedup"], 300/30)
        self.assertEqual(rows["100-1"]["paired_c_speedup"], 100/70)
        self.assertEqual(rows["200-4"]["after"]["median_retries"], 2)
        self.assertEqual(result["mean_speedup"]["after"], 10.75)
        self.assertTrue(result["passed"])
        for key, ratio in (("100-1", 1922340293/407044293), ("100-4", 1744518763/346006363),
                           ("200-1", 2815718240/612676907), ("200-4", 2904596051/571936749)):
            self.assertEqual(rows[key]["published"]["speedup"], ratio)

    def test_targets(self):
        self.assertFalse(four.score(fixtures(ratio=8), 3)["above_8x"])
        result = four.score(fixtures(ratio=10), 3)
        self.assertTrue(result["above_8x"])
        self.assertFalse(result["rows"]["200-4"]["doubled"])
        self.assertFalse(result["passed"])
        raw = fixtures()
        for n in range(1, 4):
            raw[f"after-100-1-{n}.json"].update(timing(n*407044293, 2*n*1922340293))
        self.assertTrue(four.score(raw, 3)["passed"])

    def test_profiles_and_clocks(self):
        row = fixtures()["before-200-1-1.json"]
        for name, bad in (("first", 20061001), ("last", 20061099), ("classes", 81), ("root", "0x0"),
                          ("SUCCEEDED", 504), ("REVERTED", 118), ("events", 2561),
                          ("workers", True), ("rust_workers", 4), ("chained_os", False),
                          ("migration_checked", False), ("additional_rust_reads", {}),
                          ("captures", 200), ("capture_verification_only", True),
                          ("last_round_retries", True), ("last_round_retries", 1),
                          ("candidate_ns", []), ("candidate_ns", [True]), ("rust_ns", [1, 2]),
                          ("rust_ns", [0]), ("median_ms", 0), ("rust_ms", 1), ("speedup", 42)):
            with self.subTest(name=name, value=bad), self.assertRaises(ValueError):
                four.sample({**row, name: bad}, 200, 1)

    def test_parallel_audit(self):
        row = fixtures()["after-100-4-1.json"]
        vector, = row.pop("additional_rust_reads").values()
        with self.assertRaises(ValueError):
            four.sample(row, 100, 4)
        for invalid in (None, [], {"20060999": vector}, {"20061100": vector}, {"020061009": vector},
                        {"20061009": []}, {"20061009": vector * 2}, {"20061009": [[1, 2]]},
                        {"20061009": [[0, 0, 0, 0]]}, {"20061009": [[-1, 0, 0, 0]]},
                        {"20061009": [[True, 0, 0, 0]]}):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                four.sample(dict(row, additional_rust_reads=invalid), 100, 4)

    def test_missing_extra_or_repeated(self):
        with self.assertRaises(ValueError):
            four.score({}, 0)
        raw = fixtures()
        row = raw.pop("after-100-1-3.json")
        with self.assertRaises(ValueError):
            four.score(raw, 3)
        raw["after-100-1-4.json"] = row
        with self.assertRaises(ValueError):
            four.score(raw, 3)
        raw["after-100-1-3.json"] = row
        with self.assertRaises(ValueError):
            four.score(raw, 3)
        del raw["after-100-1-4.json"]
        raw["after-100-1-2.json"] = dict(row)
        with self.assertRaisesRegex(ValueError, "repeated"):
            four.score(raw, 3)

    def test_balanced_order(self):
        names = set(four.stages(True))
        plan = list(crossed.schedule(3))
        self.assertEqual(len(plan), 48)
        for n in (1, 2, 3):
            groups = [[k for k, b, w, t in plan if t == n and (b, w) == row]
                      for row in crossed.ROWS]
            self.assertTrue(all(len(g) == 4 and set(g) == names for g in groups))
            for position in zip(*groups):
                self.assertEqual(set(position), names)
            self.assertEqual({pair for g in groups for pair in zip(g, g[1:])},
                             {(a, b) for a in names for b in names if a != b})

    def test_crossed_builds(self):
        raw = fixtures()
        with self.assertRaises(ValueError):
            four.score(raw, 3, crossed=True)
        for name, row in list(raw.items()):
            if not name.startswith("after-"):
                continue
            c, = row["candidate_ns"]
            for stage, scale in (("vm", 3), ("host", 4)):
                raw[name.replace("after", stage)] = dict(row, **timing(c*scale, c*11))
        out = four.score(raw, 3, crossed=True)
        self.assertEqual(out["mean_speedup"]["host"], 11/4)
        self.assertTrue(out["passed"])
        for row in out["rows"].values():
            self.assertEqual(row["paired_c_speedup"], 2)
            self.assertEqual(row["host_only"], 0.5)
            self.assertEqual(row["vm_only"], 2/3)
            self.assertEqual(row["host_on_new_vm"], 3)
            self.assertEqual(row["vm_on_new_host"], 4)
        raw["vm-200-1-3.json"] = raw["host-200-1-3.json"]
        with self.assertRaisesRegex(ValueError, "repeated"):
            four.score(raw, 3, crossed=True)

    def test_confirmation_is_not_paired_with_a_previous_trial(self):
        reports = {k: v for k, v in fixtures().items() if k.startswith("after-")}
        result = four.score(reports, 3, final_only=True)
        self.assertEqual(set(result["mean_speedup"]), {"after", "published"})
        self.assertTrue(result["passed"])
        for row in result["rows"].values():
            self.assertNotIn("paired_c_speedup", row)
        with self.assertRaises(ValueError):
            four.score(reports, 3, crossed=True, final_only=True)
        with self.assertRaises(ValueError):
            four.score(reports, 3)
        reports.pop("after-200-4-3.json")
        with self.assertRaises(ValueError):
            four.score(reports, 3, final_only=True)

    def test_direct_controls(self):
        # The 190th ordered time is the nearest-rank p95 at 200 blocks.
        def sample(n):
            times = list(range(n, 200 + n))
            return dict(block_ns=times, total_ns=sum(times), retries=0, p95_ns=n + 189)

        data = dict(reference=dict(four.WINDOWS[200], first=20061000, last=20061199,
                                   workers=1, chained_os=True),
                    sha256=dict(baseline="a"*64, candidate="b"*64),
                    interleave=True, rust_baseline=False, stream_classes=True,
                    pairs=[dict(baseline=sample(i), candidate=sample(i+7)) for i in range(1, 8)])
        data["summary"] = {}
        for key in ("total_ns", "p95_ns"):
            a, b = sample(4)[key], sample(11)[key]
            data["summary"][key] = dict(baseline=a, candidate=b, median_ratio=a/b)
        with redirect_stdout(StringIO()):
            check_speed.check_pairs(data, 1, 200)
        with self.assertRaisesRegex(ValueError, "wrong paired window"):
            check_speed.check_pairs(data, 1)
        first = data["pairs"][0]["baseline"]
        for k, v in (("p95_ns", 95), ("p95_ns", 191), ("total_ns", 0), ("retries", 1)):
            data["pairs"][0]["baseline"] = {**first, k: v}
            with self.assertRaises(ValueError):
                check_speed.check_pairs(data, 1, 200)
        data["pairs"][0]["baseline"] = data["pairs"][1]["baseline"]
        with self.assertRaisesRegex(ValueError, "duplicate"):
            check_speed.check_pairs(data, 1, 200)
        data["sha256"]["candidate"] = data["sha256"]["baseline"]
        with self.assertRaisesRegex(ValueError, "distinct"):
            check_speed.check_pairs(data, 1, 200)

    def test_pack_and_rescore(self):
        with TemporaryDirectory() as tmp:
            directory = Path(tmp)
            raw = fixtures(5, ratio=8)
            for name, row in raw.items():
                (directory / name).write_text(json.dumps(row))
            packed = directory / "runs.json"
            cmd = [sys.executable, "-B", four.__file__, "--trials", "5"]
            first = subprocess.run([*cmd, directory, "--pack", packed], capture_output=True)
            self.assertEqual(first.returncode, 1)
            self.assertEqual(four.reports(packed), raw)
            replay = subprocess.run([*cmd, packed], capture_output=True)
            self.assertEqual((replay.returncode, replay.stdout), (1, first.stdout))
            packed.write_text('{"trial":{}, "trial":{}}')
            invalid = subprocess.run([*cmd, packed], capture_output=True)
            self.assertEqual(invalid.returncode, 2)
            self.assertIn(b"duplicate JSON key", invalid.stderr)


if __name__ == "__main__":
    unittest.main()
