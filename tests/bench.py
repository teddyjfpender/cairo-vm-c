"""The rules of the public benchmark, checked on made-up times and programs."""
import copy
import json
from pathlib import Path
from random import Random
from statistics import median
import sys
import tempfile
import xml.etree.ElementTree as xml

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "bench/public"))
import cases
import count
import measure
import report


def refuses(words, fn, *args):
    try:
        fn(*args)
    except SystemExit as e:
        assert words in str(e.code), e.code
        return
    raise AssertionError(f"{fn.__name__} accepted bad input")


def made_up(ratio=3.0, drift=1.0, n=24):
    rng = Random(7)

    def near(x):
        return round(x * rng.uniform(0.99, 1.01))
    work = {}
    for i, case in enumerate(cases.cases()):
        rust = 1000000 * ratio * (i + 1)
        work[case.name] = dict(
            label=case.label, steps=100, calls=case.calls,
            noise={s: [[near(1000000 * drift), near(1000000)] for _ in range(n)] for s in ("c", "rust")},
            pairs=[[near(1000000), near(rust), near(rust * 2)] for _ in range(n)])
    flags = dict(cc="cc 1", cflags="-O3", rustc="rustc 1", rustflags="")
    return dict(where="made up", date="2026-01-01", reversed=False, builds={
        "portable": dict(flags, workloads=work), "tuned": dict(flags, workloads=copy.deepcopy(work))},
        machine=dict(cpu="none", core=1, cores=2, system="Linux", kernel="1", load_before=0.0))


def main():
    good = made_up()
    assert json.loads(report.dump(good)) == good
    first = report.summary(good["builds"]["portable"]["workloads"]["arithmetic"])
    assert abs(first["run"] - 3) < 0.05 and abs(first["call"] - 6) < 0.1
    assert first["low"] <= first["run"] <= first["high"]
    assert not any(report.refusals(good).values())
    assert "C ran these calls" in report.text(good)

    # The interval of a known distribution holds the true median about 95% of the time.
    rng, held = Random(3), 0
    for _ in range(200):
        low, high = report.interval([rng.gauss(10, 1) for _ in range(24)], 400)
        held += low <= 10 <= high
    assert 180 <= held <= 199, held

    # 3% between two copies of one program, or too few pairs: no headline and no chart.
    for bad, words in ((made_up(drift=1.03), "differs from itself"), (made_up(drift=0.97), "differs"),
                       (made_up(n=12), "only 12 pairs")):
        assert all(report.refusals(bad).values())
        assert "No headline" in report.text(bad) and "C ran these calls" not in report.text(bad)
        refuses(words, report.chart, bad)

    assert not report.disagreements(good, made_up())
    assert len(report.disagreements(good, made_up(3.1))) == 10

    # The chart is well-formed and its bars are as long as the data says.
    ns = "{http://www.w3.org/2000/svg}"
    svg = xml.fromstring(report.chart(good))
    bars = [p.get("d") for p in svg.iter(ns + "path")]
    ends = [float(d.split("H")[1].split("a")[0]) + 4 for d in bars]
    grid = [float(x.get("x1")) for x in svg.iter(ns + "line") if x.get("class") == "grid"]
    values = sorted((median(r/c for c, r, _ in w["pairs"]) for d in good["builds"].values()
                     for w in d["workloads"].values()))
    unit = grid[1] - grid[0]
    ticks = [int(t.text[:-1]) for t in svg.iter(ns + "text")
             if t.get("class") == "soft" and t.text[:-1].isdigit()]
    unit /= ticks[1] - ticks[0]
    for end, value in zip(sorted(ends), values):
        assert abs((end - grid[0])/unit - value) < 0.02, (end, value)

    # A different answer stops the run before the clock starts.
    case = cases.cases()[0]
    lines = ["steps 5", "syscalls 0", "gas 1", "panicked 0", "result " + hex(case.expect[0]), "end"]
    assert measure.agree(case, {"C": lines, "Rust": list(lines)}) == 5
    for i, line in enumerate(["steps 6", "syscalls 1", "gas 2", "panicked 1", "result 0x1"]):
        other = lines[:i] + [line] + lines[i+1:]
        refuses("disagree", measure.agree, case, {"C": lines, "Rust": other})
    wrong = lines[:4] + ["result 0x1", "end"]
    refuses("unexpected result", measure.agree, case, {"C": wrong, "Rust": wrong})
    refuses("lines", measure.agree, case, {"C": lines, "Rust": lines + ["end"]})

    old = {"portable": {"a": 100000, "b": 100000}}
    assert not count.compare(old, {"portable": {"a": 100099, "b": 50000}})
    assert count.compare(old, {"portable": {"a": 100101, "b": 100000}}) == [("portable", "a")]
    assert not count.compare(old, {"portable": {"a": 101999, "b": 100000}}, count.OTHER_COMPILER)
    refuses("workloads changed", count.compare, old, {"portable": {"a": 1}})

    # The same two points that tests/syscalls.c sees a contract get.
    points = cases.drawn(int.from_bytes(bytes(range(1, 33)), "little"), 2)
    assert points == [(0x1065c6ff67d644f2e49588c1286dec9f445059b26cda01c99c78e451194cdf2,
                       0x3fb551a1d9cd1ba15d3ca059a355469b18b941519c159d794d7e85c95f63721),
                      (0x60a7d73aa77dc0e84c94a25f80797977976d3d1e69c5c6fda061485efb69ab4,
                       0x2ebe0a464297cd6e8a0e4aa86a3dfa6db9533e80cc69f99c433fe183fb413dc)]

    with tempfile.TemporaryDirectory() as tmp:
        cases.write(Path(tmp))
        assert (Path(tmp) / "cases.txt").read_text().startswith("cases\n5\n")
    print("bench: statistics, refusals, chart, points and result checks passed")


if __name__ == "__main__":
    main()
