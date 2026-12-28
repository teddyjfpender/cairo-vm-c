"""Recompute archived timings. Run the differential drivers to check actual VM outputs."""
import json
from pathlib import Path
import re
from statistics import median, quantiles

from check_samples import require, samples, summarize

HERE = Path(__file__).resolve().parent
LABELS = {
    "steps": ("copies", "copies_meter", "mixed", "mixed_meter", "interval", "interval_meter"),
    "contracts": ("arithmetic", "dictionary", "transfer", "hashes", "signature"),
}


def show(label, ratios, n):
    mid = samples(ratios, n)
    low, _, high = quantiles(ratios, method="inclusive")
    print(f"{label:32} {mid:.4f} [{low:.4f}, {high:.4f}]")


def check(data):
    require(data["control"] == "6909ddf24ec320700d362d1dc2024dd1c0180ac5" and
            data["vm"] == "708c6dcf92109118e1f4c2bdd2dc9004001cda03" and
            data["blockifier"] == "9edff6dbe3662e3474759845847a41a5645f9dc5" and
            data["batch_source"] == "7d308a2a21bb2680048b1e8918f904df3b61421d" and
            data["before_literal_fix"] == "2df4bb907a8f4a7351d849e824959d2b37b8c5ad",
            "unexpected revisions")
    profiles = data["cachegrind"]
    require(set(profiles) == {"portable", "tuned"}, "missing profile")
    for profile, rows in profiles.items():
        require(len(rows) == 26, "missing instruction count")
        for name, values in rows.items():
            samples(values, 3)
            stored, _, new = values
            require(new * 100 <= stored * 102, f"{profile} {name} missed instruction budget")
    print("52 instruction budgets passed with compiler allowance")
    for group, names in LABELS.items():
        n = 23 if group == "steps" else 13
        result = data[group]
        for old in ("control", "before_literal_fix"):
            for name, before, after in zip(names, zip(*result[old], strict=True),
                                           zip(*result["candidate"], strict=True), strict=True):
                samples(before, n)
                samples(after, n)
                show(f"{old}/{name}", [a/b for a, b in zip(before, after)], n)
    require(set(data["batches"]) ==
            {"poseidon", "random", "u64", "prepared_left", "prepared_u64", "right_one"},
            "incomplete workloads")
    for case, batches in data["batches"].items():
        require(set(batches) == set(map(str, [*range(1, 18), 31, 32, 33, 64])), "missing width")
        for width, rows in batches.items():
            ratios = []
            first = rows[0][3]
            for i, (single, batch, digest, order) in enumerate(rows):
                require(order in (0, 1) and order == (first+i) % 2, "bad timing order")
                require(re.fullmatch("[0-9a-f]{16}", digest), "bad digest")
                samples([single, batch], 2)
                ratios.append(single / batch)
            show(f"{case}/{width}", ratios, 12)
    probe = []
    for row in data["hash_probe"]:
        require((row["blocks"], row["txs"], row["prepared"], row["width"]) == (100, 374, 343, 8),
                "hash coverage")
        samples([row["scalar_ns"], row["candidate_ns"]], 2)
        probe.append(row["scalar_ns"] / row["candidate_ns"])
    show("transaction hashes", probe, 11)
    blocks = data["ci"]["blocks"]
    require(len(set(blocks["sha256"])) == 2, "identical CI executors")
    for name, n in (("signed", 50), ("profile_1", 1), ("profile_4", 1)):
        pairs = [[samples(side[name], n) for side in trial] for trial in blocks["trials"]]
        require(summarize(pairs) == blocks["summary"][name], "bad CI block summary")
    ci = data["ci"]["components"]
    require(len(set(ci["libraries"])) == 2 and ci["seed"] == 130001 and
            ci["samples"].keys() == data["components"]["samples"].keys(), "wrong CI comparison")
    run = data["components"]
    require(len(set(run["libraries"])) == 2 and run["seed"] == 130001 and len(run["samples"]) == 87,
            "wrong public comparison")
    for name, rows in run["samples"].items():
        result = summarize(rows)
        other = summarize(ci["samples"][name])
        print(f"{name:32} {result['ratio']:.4f} [{result['lower']:.4f}, {result['upper']:.4f}] "
              f"CI {other['ratio']:.4f}")


if __name__ == "__main__":
    check(json.loads((HERE / "kernels.json").read_text()))
