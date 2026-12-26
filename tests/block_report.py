"""Reject changes to the workload, controls, clock counts and archived sums."""
from copy import deepcopy
import json
from pathlib import Path
import sys

bench = Path(__file__).resolve().parents[1]/"bench"
sys.path.insert(0, str(bench))
import block_report as report
import peer_report
from contracts.peer import verify


def rejected(function, *args):
    try:
        function(*args)
    except ValueError:
        return
    raise AssertionError("accepted a malformed benchmark")


def check_peers():
    stock = dict(engine="stock", loop="step", pedersen_budget=0)
    fork = dict(engine="perseverance", loop="run_until_pc", pedersen_budget=65536)
    slot = dict(entries=512, bytes=57344, hits=6, misses=2, replacements=0)
    result = dict(peer=fork, reuse_stats=[slot, slot])
    assert verify("perseverance", "matched", result, 2) == slot
    assert verify("stock", "full", dict(peer=stock, reuse_stats=[None]), 1) is None
    off = dict(peer=dict(fork, pedersen_budget=0), reuse_stats=[None])
    assert verify("perseverance", "off", off, 1) is None
    rejected(verify, "stock", "full", result, 2)
    rejected(verify, "perseverance", "matched", off, 1)
    rejected(verify, "perseverance", "matched", dict(result, peer=dict(fork, loop="step")), 2)
    for stats in ([None, None], [slot], [slot, dict(slot, hits=7)], [dict(slot, misses=0)]*2,
                  [dict(slot, bytes=65537)]*2):
        rejected(verify, "perseverance", "matched", dict(result, reuse_stats=stats), 2)


def main():
    check_peers()
    collection = {p: peer_report.read(p) for p in ("matched", "full", "off")}
    peer_report.matrix(collection)
    for name in ("cache", "receipts_sha256", "state_sha256", "peer", "rust_cache"):
        sample = deepcopy(collection)
        data = sample["matched"]
        data["cases"][0][name] = None
        data["meta"]["cases_sha256"] = report.digest(data["cases"])
        rejected(peer_report.matrix, sample)
    sample = deepcopy(collection)
    sample["off"]["meta"]["rust_binary"] = "0"*64
    rejected(peer_report.matrix, sample)
    path = bench/"results/blocks"
    original = json.loads((path/"scaling.json").read_text())
    report.batches(original)
    for field in ("receipt", "shape", "timer", "order", "arm", "identity", "clock"):
        sample = deepcopy(original)
        meta, rows = sample["meta"], sample["cases"]
        row = rows[-1]
        if field == "receipt":
            row["receipts_sha256"] = "0"*64
        elif field == "shape":
            row["calls"] -= 1
        elif field == "timer":
            row["times"]["C_fresh"]["process_ns"].pop()
        elif field == "order":
            rows.reverse()
        elif field == "arm":
            row["times"]["C_repeat"] = row["times"].pop("C_fresh")
        elif field == "identity":
            meta["previous_binaries"] = meta["binaries"]
        else:
            row["times"]["Rust_with_load"]["wall_ns"][0] = 1
        if field != "receipt":
            meta["cases_sha256"] = report.digest(rows)
        rejected(report.batches, sample)
    archive = json.loads((path/"visible.json").read_text())
    report.archive("visible", archive)
    archive["blocks"][0]["untraced"]["c"][0] += 1
    rejected(report.archive, "visible", archive)
    print("block timings, control identity, workload and archive mutations rejected")


if __name__ == "__main__":
    main()
