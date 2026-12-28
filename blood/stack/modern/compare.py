"""Compare VM + Blockifier on the shared subset, checking all header commitments.

Run from the repository root. Rebuild a second tree with Blood's receipts
and writes at the 31 supported heights and verified peer output elsewhere.
No transaction inputs are inferred from that block's effects.
"""
import argparse
import json
import os
from pathlib import Path
from statistics import median
import sys
import tempfile
from types import SimpleNamespace

import check as blood
from prepare import ACCOUNT, HEIGHTS, ROOT, load, same, write
from paired_mainnet import profile, window


def candidate(row):
    receipt = dict(transaction_hash=row["hash"], execution_status="SUCCEEDED",
                   execution_resources=dict(l1_gas=0, l2_gas=row["l2"], l1_data_gas=row["data"]),
                   actual_fee=dict(unit="FRI", amount=hex(row["fee"])), messages_sent=[],
                   events=[dict(from_address=a, keys=k, data=v) for a, k, v in row["events"]])
    changes = [["N", ACCOUNT, "0x0", hex(row["nonce"])]]
    changes.extend(["S", a, k, v] for a, k, v in row["writes"])
    return dict(number=row["height"], receipts=[receipt], diff=changes)


def compare(args, image):
    path = args.oracle / "fixtures"
    archive, heights = write(path, image)
    history = {int(k): v for k, v in archive["history.json"]["hashes"].items()}
    history.update({h: archive[f"{h}.json"]["block"]["block_hash"] for h in HEIGHTS})
    expected = [blood.expected(archive[f"{h}.json"], history) for h in heights]
    blood.invoke(args.blood, image, expected, "ref")
    capture = {}
    _, first = blood.invoke(args.blood, image, expected, "fast", args.rounds,
                            args.warmup, repeat=True, capture=capture)

    def verify(records, table):
        context = SimpleNamespace(table=table, anchor=load(path, "execution"), modern=archive)
        tree = window.patricia.Roots(path, context).tree
        used = []
        for height, (_, response) in zip(HEIGHTS, records, strict=True):
            if height in capture:
                response = candidate(capture[height])
                used.append(height)
            window.compare(height, archive[f"{height}.json"], response, tree)
        same(used, heights, "Blood contributions to the second tree")

    result = profile(args, verify)
    _, second = blood.invoke(args.blood, image, expected, "fast", args.rounds,
                             args.warmup, repeat=True)
    _, stream = blood.invoke(args.blood, image, expected, "fast", args.rounds,
                             args.warmup, repeat=False)
    shared = [row for row in result["blocks"] if row["transactions"] == 1]
    same([r["height"] for r in shared], heights, "same benchmark heights")
    totals = first["samples_ns"] + second["samples_ns"]
    summary = result["singles"]
    summary.update(heights=heights, blood_ns=totals, blood_ns_median=median(totals),
                   blood_stream_ns_median=median(stream["samples_ns"]),
                   steps=sum(r["steps"] for r in expected), ec_op=sum(r["ec_op"] for r in expected),
                   calls=sum(len(r["calls"]) for r in expected),
                   events=sum(len(r["events"]) for r in expected),
                   storage_updates=sum(len(r["writes"]) for r in expected))
    for name in ("blood", "c", "rust"):
        blocks = ([median(col) for col in zip(*first["blocks_ns"], *second["blocks_ns"], strict=True)]
                  if name == "blood" else [median(r[name + "_ns"][args.warmup:]) for r in shared])
        summary[name + "_block_p50_ns"] = median(blocks)
        summary[name + "_sum_block_p50_ns"] = sum(blocks)
    result["blood"] = dict(before=first, after=second, distinct_heights=stream)
    result["description"] = (
        "Single worker. C and Perseverance alternate within each block. Blood repeats "
        "each height before and after the paired process. Each restarts from the same "
        "pre-state. No timed roots, class loading or JSON. Blood covers 31 heights. "
        "Other heights in the second tree use verified peer effects. The additional "
        "distinct-heights control resets arithmetic caches between complete passes.")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("oracle", type=Path)
    parser.add_argument("bin", type=Path)
    parser.add_argument("--blood", type=Path, default=ROOT / "build/blood-vm")
    parser.add_argument("--cpu", type=int, required=True)
    parser.add_argument("--rounds", type=int, default=16)
    parser.add_argument("--warmup", type=int, default=2)
    parser.add_argument("--json", type=Path, required=True)
    args = parser.parse_args()
    if args.rounds < 1 or args.warmup < 0 or args.rounds + args.warmup > 1000:
        parser.error("require 1..1000 rounds including warmup")
    os.sched_setaffinity(0, {args.cpu})
    with tempfile.TemporaryDirectory() as tmp:
        report = compare(args, Path(tmp) / "modern.words")
    args.json.write_text(json.dumps(report, indent=2) + "\n")
    for engine in ("rust", "c", "blood", "blood_stream"):
        print(f"{engine:12} {report['singles'][engine + '_ns_median'] / 1e6:.3f} ms / 31 blocks")
    print("Checked two trees across all 100 heights with 31 Blood contributions.")
