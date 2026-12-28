"""Recompute the paired public medians, quartiles and instruction budget.

Use Python 3.11+. These are arithmetic checks on the recorded samples.
The paired drivers check the actual VM results when collecting them.
"""
import json
import math
from pathlib import Path
from statistics import median, quantiles

HERE = Path(__file__).resolve().parent
CONTROL = "fd3085ca7e131eb8c384b7cdbba7da0d4657b367"
HOST = "dbc06afcbce7ee151e10b4ec411ab00ddb7636ae"


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def samples(values, count):
    require(len(values) == count and all(type(x) in (int, float) and x > 0 and
                                         math.isfinite(x) for x in values), "invalid samples")
    return median(values)


def summarize(rows):
    require(len(rows) == 11, "expected eleven pairs")
    before, after = zip(*rows, strict=True)
    old, new = samples(before, 11), samples(after, 11)
    q1, mid, q3 = quantiles([a/b for a, b in rows], method="inclusive")
    return dict(control_ns=old, candidate_ns=new, ratio=mid, lower=q1, upper=q3)


def check(data, candidate):
    require(data["vm"] == [CONTROL, candidate] and data["blockifier"] == HOST, "wrong sources")
    blocks = data["ci"]["blocks"]
    require(len(set(blocks["sha256"])) == 2, "identical block executors")
    stats = {}
    for name, n in (("signed", 50), ("profile_1", 1), ("profile_4", 1)):
        pairs = [[samples(side[name], n) for side in trial] for trial in blocks["trials"]]
        stats[name] = summarize(pairs)
    require(stats == blocks["summary"], "wrong Blockifier summary")
    components = {}
    for label in ("ci", "local"):
        run = data[label]["components"]
        require(run["seed"] == 130001 and len(set(run["libraries"])) == 2, "wrong VM comparison")
        components[label] = {name: summarize(rows) for name, rows in run["samples"].items()}
    require(len(components["ci"]) == 87 and components["ci"].keys() == components["local"].keys(),
            "incomplete component comparison")
    counts = data["cachegrind"]
    require(counts["margin"] == 0.02, "different compiler allowance")
    require(set(counts["counts"]) == {"portable", "tuned"}, "missing instruction profile")
    missed = [0, 0]
    for profile in counts["counts"].values():
        require(len(profile) == 26, "incomplete instruction profile")
        for stored, before, after in profile.values():
            samples((stored, before, after), 3)
            for i, actual in enumerate((before, after)):
                missed[i] += actual > stored * (1 + counts["margin"])
    return stats, components, missed


if __name__ == "__main__":
    for stem, candidate in (("round-two", "34eaf41a1b092030621603568de928ec58a23689"),
                            ("dispatch", "bd47c73cb15915c9971e8a495bb6ff3499a15ae2")):
        stats, components, missed = check(json.loads((HERE / (stem + ".json")).read_text()), candidate)
        print(stem, "missed instruction limits (old, new)", missed)
        for name, values in stats.items():
            print(name, round(values["ratio"], 4))
        print("case CI_ratio second_host_ratio")
        for name in sorted(components["ci"]):
            print(name, *(round(components[label][name]["ratio"], 4) for label in ("ci", "local")))
