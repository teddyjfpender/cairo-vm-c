"""Benchmark authenticated 0.14.4 execution in Perseverance, C and Blood.

Run from the repository root. By default any fault, mismatch, or missing
height prevents a report. --allow-partial is for development only and
includes timings solely for complete blocks accepted in both Blood modes.
It never suppresses a counter, receipt, diff or commitment mismatch.
"""
import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
from statistics import median
import tempfile
from types import SimpleNamespace

from prepare import DIGESTS, HEIGHTS, ROOT, same
from paired_mainnet import profile, summarize, window
from window_check import candidate, expected, history_of, parent_state, verify, worker
import window_counters as counters
from window_prepare import write
from bench import environment


def summary(blocks, capture, warmup):
    stats = summarize(blocks, warmup)
    heights = [block["height"] for block in blocks]
    rows = [row for h in heights for row in capture[h]]
    same(len(rows), stats["transactions"], "transaction count")
    stats.update(heights=heights, reverted=sum(row["reverted"] for row in rows),
                 events=sum(len(row["events"]) for row in rows),
                 deployed=sum(len(row["deployed"]) for row in rows),
                 alias_updates=sum(len(row.get("aliases", [])) for row in rows),
                 storage_updates=sum(block["storage_updates"] for block in blocks),
                 tx_storage_updates=sum(len(row["writes"]) for row in rows),
                 fee_fri=sum(row["fee"] for row in rows), l2_gas=sum(row["l2"] for row in rows),
                 l1_data_gas=sum(row["data"] for row in rows),
                 outputs_sha256=hashlib.sha256(json.dumps(rows, sort_keys=True).encode()).hexdigest(),
                 **counters.total(rows))
    totals = [sum(values) for values in zip(*(b["blood_ns"] for b in blocks), strict=True)][warmup:]
    stats.update(blood_ns=totals, blood_ns_median=median(totals))
    for name in ("blood", "c", "rust"):
        times = [median(b[name + "_ns"][warmup:]) for b in blocks]
        stats[name + "_block_p50_ns"] = median(times)
        stats[name + "_sum_block_p50_ns"] = sum(times)
    return stats


def compare(args, image):
    path = args.oracle / "fixtures"
    archive, anchor = write(path, image)
    parent = parent_state(archive, anchor)
    history = history_of(archive)
    measured = counters.fixture()
    traces = counters.parse(args.c_log, archive) if args.c_log else None
    if traces is not None:
        same(counters.aggregate(traces), measured, "C log vs fixture")
    reference, faults = {}, {}
    capture, elapsed, updates = {}, {}, {}
    with worker(args.blood, image, 1, "ref") as run:
        for index, h in enumerate(HEIGHTS):
            record = archive[f"{h}.json"]
            size = record["block"]["transaction_count"]
            rows, _, fault = run(index, size)
            if fault is not None:
                if not args.allow_partial:
                    raise ValueError(f"Blood reference fault at height {h}: {fault}")
                faults[h] = {"tx": fault["tx"], "fault": fault["fault"]}
            for i, row in enumerate(rows):
                try:
                    verify(row, expected(record, i, history[h - 10] if i == 0 else None), last=i + 1 == size)
                    if traces is not None:
                        for k in counters.METRICS:
                            same(row[k], traces[h][i][k], "C " + k)
                except ValueError as err:
                    raise ValueError(f"Blood reference at {h}, transaction {i}: {err}") from err
            if fault is None:
                counters.check(rows, measured, h)
            reference[h] = rows

    class Synchronized(list):
        # window.replay appends each response after checking its commitments
        # and before requesting the next height. Keep worker order fixed.
        def append(self, record):
            super().append(record)
            if len(record) == 1:
                return  # class registration
            index = len(self) - 2
            h = record[1]["number"]
            same(h, HEIGHTS[index], "worker order")
            rows, samples, fault = run(index, archive[f"{h}.json"]["block"]["transaction_count"])
            if h in faults:
                if fault is None:
                    raise ValueError(f"reference-only failure at {h}")
                same((fault["tx"], fault["fault"]), (faults[h]["tx"], faults[h]["fault"]),
                     f"Blood fault mismatch at {h}")
            elif fault is not None:
                raise ValueError(f"Blood fast fault at {h}: {fault}")
            if rows != reference[h] or json.dumps(rows) != json.dumps(reference[h]):
                raise ValueError(f"Blood modes disagree at {h}")
            if h not in faults:
                capture[h] = rows
                elapsed[h] = samples

    def verify_tree(records, table):
        same(list(capture), [h for h in HEIGHTS if h not in faults], "Blood block set")
        context = SimpleNamespace(table=table, anchor=anchor, modern=archive)
        tree = window.patricia.Roots(path, context).tree
        for h, (_, response) in zip(HEIGHTS, records, strict=True):
            record = archive[f"{h}.json"]
            if h in capture:
                response = candidate(h, capture[h], record["block"]["transactions"], parent)
                updates[h] = sum(kind == "S" for kind, *_ in response["diff"])
            window.compare(h, record, response, tree)
            parent.update(((kind, a, k), v) for kind, a, k, v in response["diff"])

    with worker(args.blood, image, args.warmup + args.rounds, "fast") as run:
        result = profile(args, verify_tree, Synchronized())
    shared = [block for block in result["blocks"] if block["height"] in capture]
    if not shared:
        raise ValueError("no complete common blocks")
    for block in shared:
        h = block["height"]
        block.update(blood_ns=elapsed[h], storage_updates=updates[h])
    singles = [b for b in shared if b["transactions"] == 1]
    mixed = [b for b in shared if b["transactions"] > 1]
    for key, blocks in (("shared", shared), ("singles", singles), ("mixed", mixed)):
        result[key] = summary(blocks, capture, args.warmup) if blocks else None
    if not faults:
        same((len(shared), result["shared"]["transactions"], result["shared"]["reverted"],
              result["shared"]["events"], result["shared"]["deployed"]),
             (100, 374, 95, 1525, 4), "complete mainnet window")
    result["faults"] = faults
    result["environment"] = environment(args.cpu, [args.blood, args.bin / "window_rust", args.bin / "fees"])
    result["environment"].pop("c_flags", None)
    result["environment"]["blood_cpu"] = os.getenv("BLOOD_CPU", "toolchain default")
    result["archive_sha256"] = dict(DIGESTS, openings=window.window_roots.OPENINGS)
    result["description"] = (
        "Rust/C alternate, then Blood executes the same block. In-memory state and classes are "
        "prepared before timing. Verification, roots and JSON export are excluded. Raw block "
        "arrays retain warmup, totals exclude it. All three times are in shared. The all group "
        "retains the independent 100-height C/Rust baseline. " +
        ("The second tree uses peer effects at faulted heights. Only complete Blood blocks count."
         if faults else "The second tree uses Blood receipts and effects at every height."))
    return result


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("oracle", type=Path)
    p.add_argument("bin", type=Path, help="folder with fees and window_rust")
    p.add_argument("--blood", type=Path, default=ROOT / "build/blood-vm")
    p.add_argument("--cpu", type=int, required=True)
    p.add_argument("--rounds", type=int, default=1)
    p.add_argument("--warmup", type=int, default=0)
    p.add_argument("--allow-partial", action="store_true", help="allow matching faults in both modes")
    p.add_argument("--c-log", type=Path, help="also require per-transaction C work counts")
    p.add_argument("--json", type=Path, required=True)
    args = p.parse_args()
    if args.rounds < 1 or args.warmup < 0 or args.rounds + args.warmup > 1000:
        p.error("require 1..1000 rounds including optional warmup")
    if args.cpu not in os.sched_getaffinity(0):
        p.error("choose an allowed Linux CPU")
    os.sched_setaffinity(0, {args.cpu})
    with tempfile.TemporaryDirectory() as tmp:
        report = compare(args, Path(tmp) / "window.words")
    args.json.write_text(json.dumps(report, separators=(",", ":")) + "\n")
    if report["faults"]:
        print("PARTIAL", len(report["faults"]), "blocks excluded",
              Counter(row["fault"] for row in report["faults"].values()))
    for key in ("singles", "mixed", "shared"):
        data = report[key]
        if data:
            print(f"{key:8} {data['blocks']} blocks, {data['transactions']} transactions, "
                  f"{data['reverted']} reverts")
            for peer in ("rust", "c", "blood"):
                print(f"  {peer:8} {data[peer + '_ns_median'] / 1e6:.3f} ms")
