"""Audit the saved workload identities and print paired ns and speed ratios."""
import json
from math import isfinite
from pathlib import Path
from statistics import median, quantiles

HERE = Path(__file__).resolve().parent
DATA = HERE / "data"
REVISIONS = {
    "main": "c977953f8296c739f87ddf3620efc7cce76655d7",
    "stage": "8195d3e6934d675150d127a5cbd0017adc093bee",
    "release": "184cfb10a735dc857326c88eab82e55d06ccb284",
}


def require(condition, detail):
    if not condition:
        raise ValueError(detail)


def read(label):
    return json.loads((DATA / (label+".json")).read_bytes())


def row(name, pairs, count):
    require(len(pairs) == count, (name, len(pairs), count))
    before, after = zip(*pairs, strict=True)
    require(all(isfinite(x) and x > 0 for x in before+after), name)
    ratios = [a/b for a, b in pairs]
    q1, mid, q3 = quantiles(ratios, n=4, method="inclusive")
    print(f"{name:28} {median(before):15.2f} {median(after):15.2f}"
          f" {mid:7.3f}x  [{q1:.3f}, {q3:.3f}]  n={len(pairs)}")
    return mid


def cases(label, count):
    d = read(label)
    print("\n"+label)
    for name, pairs in sorted(d["samples"].items()):
        if pairs[0][0] is None:
            require(name.startswith(("sha3_", "shake", "blake3_")), name)
            require(all(a is None and b > 0 for a, b in pairs) and len(pairs) == count, name)
            continue
        row(name, pairs, count)
    return d


def batches(label):
    d = read(label)
    print("\n"+label)
    require(d["checks"] == 13821 and len(d["results"]) == 11, label)
    for r in d["results"]:
        name = f"{r['algorithm']} {r['input_bytes']} -> {r['output_bytes']}"
        speed = row(name, r["single_many_pairs_ns"], 51)
        require(r["messages"] == 8 and speed == r["speedup"], name)


def window(label, root_passes, base):
    profile = read("ic-"+label)
    for key in ("blocks", "cache", "compiler", "flags", "journal_sha256", "scope",
                "meter_sha256", "profile", "target", "tool_sha256", "work", "workload"):
        require(base[key] == profile[key], (label, key))
    require(profile["commit"] == REVISIONS[label], label)
    print("\n"+label+" 100-block window")
    a, b = (p["estimated_instructions"] for p in (base, profile))
    print(f"VM instructions (estimate) {a:,} -> {b:,}, {100*(1-b/a):.3f}% fewer")
    data = read("window-"+label)
    require(len(data) == 6, label)
    require(len({x["binary"] for pair in data for x in pair}) == 2, "binary count")
    for i, pair in enumerate(data):
        require(len(pair) == 2, label)
        for j, x in enumerate(pair):
            require(x["binary"] == data[0][j]["binary"], (label, i, j))
            require(x["journal"] == base["journal_sha256"] and x["roots"] == (i in root_passes), (label, i, j))
    for key in ("native", "host_cpu", "host_wall"):
        pairs = [[x[key] for x in pair] for pair in data]
        row(key, pairs, len(data))
        if label == "release":
            row(key+" CPU 5", pairs[:3], 3)
            row(key+" CPU 0", pairs[3:], 3)


def main():
    base = read("ic-main")
    require(base["blocks"] == 100 and base["commit"] == REVISIONS["main"], "main")
    print("Medians in ns, paired speedup and inclusive IQR. Higher is faster.")
    print(base["work"])
    stage = cases("stage-call", 31)
    final = cases("release-call", 31)
    require(stage["samples"].keys() == final["samples"].keys(), "case set")
    require(stage["flags"] == final["flags"], "build flags")
    require(stage["libraries"][0] == final["libraries"][0], "baseline")
    for label, suite in (("stage", stage), ("release", final)):
        public = cases(label+"-public", 100)
        require(public["flags"] == suite["flags"] and public["libraries"] == suite["libraries"], label)
        require(set(public["samples"]) == {x for x in suite["samples"] if x.startswith("contract_")}, label)
    previous = None
    for cpu in (0, 6):
        control = cases(f"confirm-{cpu}", 64)
        require(control["flags"] == final["flags"] and control["libraries"] == final["libraries"],
                "control binaries")
        require(set(control["samples"]) == {f"{case}_{clock}" for case in ("hashes", "arithmetic")
                                            for clock in ("cpu", "wall")}, "control workloads")
        require(previous is None or previous == control["receipts"], "control receipts")
        previous = control["receipts"]
    for label in ("sizes-main", "sizes-round2"):
        sizes = cases(label, 25)
        require(sizes["flags"] == stage["flags"], label)
        require(sizes["libraries"][1] == stage["libraries"][1], label)
        if label == "sizes-main":
            require(sizes["libraries"][0] == stage["libraries"][0], label)
    ctrl, scalar = (cases(k, 60) for k in ("controls", "scalar"))
    require(ctrl["libraries"][::2] == scalar["libraries"][::2], "shared libraries")
    for cc in ("clang", "gcc"):
        batches("batch-"+cc)
    window("stage", {0}, base)
    window("release", {0, 3}, base)
    stage_pair = read("window-stage")[0]
    final_pair = read("window-release")[0]
    require(stage_pair[0]["binary"] == final_pair[0]["binary"] == ctrl["libraries"][0],
            "window and control base libraries")
    require(stage_pair[1]["binary"] == ctrl["libraries"][2], "stage library")


if __name__ == "__main__":
    main()
