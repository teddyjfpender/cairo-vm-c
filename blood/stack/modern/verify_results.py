"""Require the entire authenticated cohort before publishing any timings.

Works offline on the small JSON reports. This checks internal consistency,
not authenticity of the reports. Rerun both verifiers against the pinned
archives to check the data independently.
"""
import argparse
import json
from pathlib import Path

from prepare import DIGESTS, HEIGHTS, same, unique
from report import comparable, group

REJECTIONS = ("initial-nonce", "binding-injection", "storage-injection", "repeated-height",
              "last-nonce", "last-signature", "trailing-word")


def validate(chain, run):
    same(chain["per_transaction_counters"], True, "transaction work checks")
    same(chain["modes"], ["ref", "fast"], "independent chain modes")
    same(sorted(chain["rejected_in_both"]), sorted(REJECTIONS), "rejected batches")
    same(run["faults"], {}, "partial execution")
    same(run["archive_sha256"], chain["archive_sha256"], "initial inputs")
    for archive, expected in DIGESTS.items():
        same(run["archive_sha256"][archive], expected, "archive " + archive)
    verified, shared = run["verification"], run["shared"]
    width = run.get("blood_workers", 1)
    if type(width) is not int or not 1 <= width <= 8 or width not in chain.get("fast_workers", [1]):
        raise ValueError("worker count missing from continuous validation")
    same((verified["workers"], verified["rust_workers"]), (width, width), "worker budgets")
    same(verified["root"], chain["root"], "final Patricia root")
    same([verified[k] for k in ("first", "last", "classes", "SUCCEEDED", "REVERTED", "events")],
         [HEIGHTS[0], HEIGHTS[-1], 75, 279, 95, 1525], "commitments")
    same(shared["heights"], list(HEIGHTS), "full ordered window")
    same((shared["blocks"], shared["transactions"], shared["deployed"], shared["alias_updates"]),
         (100, 374, 4, 99), "executed window")
    for key in ("outputs_sha256", "blocks", "transactions", "events", "reverted", "steps", "holes",
                "ec_op", "syscalls", "alias_updates", "deployed"):
        same(shared[key], chain[key], "continuous vs independent " + key)
    for key, single in (("singles", True), ("mixed", False)):
        heights = [b["height"] for b in run["blocks"] if (b["transactions"] == 1) == single]
        same(run[key]["heights"], heights, key + " coverage")
    for key, name in (("rust_ns", "rust_ns"), ("candidate_ns", "c_ns")):
        same(verified[key][run["warmup"]:], shared[name], name + " peer timing")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("chain", type=Path)
    p.add_argument("windows", type=Path, nargs="+")
    args = p.parse_args()
    receipt = json.loads(args.chain.read_bytes(), object_pairs_hook=unique)
    runs = [json.loads(path.read_bytes(), object_pairs_hook=unique) for path in args.windows]
    for result in runs:
        validate(receipt, result)
        same(comparable(result), comparable(runs[0]), "comparable trials")
    for label in ("singles", "mixed", "shared"):
        group(runs, label)
