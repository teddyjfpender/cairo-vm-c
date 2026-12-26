"""Offline round trip, clock and negative controls for the class-loop report."""
from copy import deepcopy
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "bench"))
import loop_report as report


def rejected(test, *args):
    try:
        test(*args)
    except ValueError:
        return
    raise AssertionError("accepted a corrupted result")


def main():
    # At these timings, median(R/C) = 3 while median(R)/median(C) = 1.
    # Compute validation and execution within each signed pair too.
    pairs = [(1, 10), (10, 1), (100, 300)]
    row = report.timing_row("control", pairs)
    if "| 3.000× | 0.100–10.000× |" not in row:
        raise AssertionError("lost sample pairing")
    stages = [(31, 11, 43, 9), (17, 5, 27, 1)]
    if (report.paired(stages, "validate") != [(11, 9), (5, 1)] or
            report.paired(stages, "execute") != [(20, 34), (12, 26)]):
        raise AssertionError("stage mismatch")
    control = {key: dict(totals=dict(steps=1),
                         samples=pairs if key == "window" else stages)
               for key in report.PROFILES}
    if not report.budget([control])[2].endswith("| 1.00 | 70.0% |"):
        raise AssertionError("incorrect 10x budget")
    # Three pairs per batch makes a missed restart of the alternation visible.
    orders = report.by_order([[control, control]]*2)
    if not orders[2].endswith("| 6.500× | 0.100× |"):
        raise AssertionError("incorrect alternation")
    data = report.load(report.RESULTS / "loop.json")
    table = report.table(data)
    if table not in (report.RESULTS / "loop.md").read_text():
        raise AssertionError("stale timing table")
    refs = report.references()
    raw = report.validate(data)[1][0]
    rejected(report.validate, dict(data, unmeasured={}))
    with TemporaryDirectory() as tmp:
        duplicate = Path(tmp) / "duplicate.json"
        duplicate.write_text('{"cpu": 6, "cpu": 6}')
        rejected(report.load, duplicate)
    # Validate full reports, even when an altered source supplies its
    # own new digest. Each field is otherwise dropped during packing.
    for key, path in [
        ("window", ("blocks", 70, "roots", "block")),
        ("window", ("blocks", 98, "evidence", "journal_sha256")),
        ("window", ("blocks", 0, "evidence", "c_cache", "hits")),
        ("window", ("prepayment", "vectors")),
        ("window", ("samples", 0, 1)),
        ("window", ("paired_median",)),
        ("window", ("rust_sha256",)),
        ("window", ("meter_sha256",)),
        ("signed", ("digests", "controls")),
        ("signed", ("digests", "c")),
        ("signed", ("flags", 2)),
        ("signed", ("journal",)),
        ("signed", ("cpu",)),
        ("signed", ("median_ratio",)),
    ]:
        altered = deepcopy(raw[key])
        cursor = altered
        for name in path[:-1]:
            cursor = cursor[name]
        cursor[path[-1]] = None
        item = deepcopy(data["after"])
        item["batches"][0]["sha256"][key] = report.digest(altered)
        rejected(report.unpack, item, data["cpu"], refs)
    for path, change in [
        (("before", "library"), data["after"]["library"]),
        (("after", "commit"), report.BASE),
        (("after", "batches", 0, "blocks", 0, 0, 0), True),
        (("after", "batches", 0, "blocks", 2), [[1, 1]]),
        (("after", "batches", 0, "swaps", 1, 1), 0),
        (("after", "batches", 0, "swaps", 2, 3), 2**64),
        (("cpu",), -1),
        (("after", "batches"), []),
        (("after", "batches", 0, "library"), data["before"]["library"]),
        (("after", "batches", 0, "blocks", 0, 0, 1), 0),
    ]:
        invalid = deepcopy(data)
        cursor = invalid
        for name in path[:-1]:
            cursor = cursor[name]
        cursor[path[-1]] = change
        rejected(report.validate, invalid)
    if "native" in data:
        other = data["native"]
        rejected(report.expand, other["row"], data["cpu"], refs)
        for key in ("library", "commit"):
            crossed = deepcopy(data)
            crossed["native"]["row"][key] = data["before"][key]
            rejected(report.validate, crossed)
        crossed = deepcopy(data)
        crossed["native"]["clock"] = "0"*64
        rejected(report.validate, crossed)
        crossed = deepcopy(data)
        crossed["native"]["row"]["unmeasured"] = []
        rejected(report.validate, crossed)
    print("Class loop reports and corruption controls passed")


if __name__ == "__main__":
    main()
