"""Check and time complete single- and multi-transaction blocks on SN_MAIN.

Run from the repository root. Verify each Blood transaction against its RPC
trace before folding the writes into a block diff. Replay the entire window
again using those blocks and the checked C/Rust results everywhere else.
"""
import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
from statistics import median
import subprocess
import tempfile
from types import SimpleNamespace

import check as blood
from multi_prepare import write
from paired_mainnet import profile, summarize, window
from prepare import DIGESTS, HEIGHTS, ROOT, load, same, unique


# Measured separately from CvmCall.own in blockifier/call.c:copy_calls.
# RPC omits raw VM counters. Sum all steps and syscalls, builtin 7 for EC_OP,
# and holes only before the Sierra-metered fee transfer. These assertions
# are used after execution and never enter either executor's input.
COUNTERS = ("steps", "ec_op", "holes", "syscalls")
C_RESOURCES = json.loads(Path(__file__).with_name("c-resources.json").read_text(),
                         object_pairs_hook=unique)


def collect(call, classes, calls, events):
    address = call["contract_address"]
    same(call["class_hash"], classes[address], "trace class")
    same((call["call_type"], call["entry_point_type"], call["is_reverted"], call["messages"]),
         ("CALL", "EXTERNAL", False, []), "successful call")
    calls.append([address, call["entry_point_selector"], call["result"]])
    for event in call["events"]:
        events.append((event["order"], [address, event["keys"], event["data"]]))
    for child in call["calls"]:
        collect(child, classes, calls, events)


def expected(record, history, classes):
    block = record["block"]
    height = block["block_number"]
    if block["transaction_count"] == 1:
        # Includes independent C measurements for the original 31 blocks.
        return [blood.expected(record, history)]
    rows = []
    for i, (item, trace, tx_hash) in enumerate(zip(block["transactions"], record["traces"],
                                                  record["hashes"]["transactions"], strict=True)):
        tx, receipt, root = item["transaction"], item["receipt"], trace["trace_root"]
        sender = tx["sender_address"]
        same(trace["transaction_hash"], tx_hash, "trace hash")
        same(receipt["transaction_hash"], tx_hash, "receipt hash")
        same((root["type"], receipt["type"], receipt["execution_status"], receipt["messages_sent"]),
             ("INVOKE", "INVOKE", "SUCCEEDED", []), "receipt")
        same(receipt["finality_status"], block["status"], "finality")
        resources = root["execution_resources"]
        same(resources, receipt["execution_resources"], "trace resources")
        same(resources["l1_gas"], 0, "L1 gas")
        l2, data = resources["l2_gas"], resources["l1_data_gas"]
        fee = (l2 * (int(block["l2_gas_price"]["price_in_fri"], 16) + int(tx["tip"], 16))
               + data * int(block["l1_data_gas_price"]["price_in_fri"], 16))
        same(receipt["actual_fee"], {"unit": "FRI", "amount": hex(fee)}, "fee")

        calls, events = [], []
        for phase in ("validate", "execute", "fee_transfer"):
            invocation = root[phase + "_invocation"]
            if phase != "fee_transfer":
                same(invocation["contract_address"], sender, phase + " sender")
            ordered = []
            collect(invocation, classes, calls, ordered)
            for index, (order, event) in enumerate(sorted(ordered)):
                same(order, index, phase + " event index")
                events.append(event)
        same(events, [[e["from_address"], e["keys"], e["data"]] for e in receipt["events"]],
             "ordered events")

        nonce = int(tx["nonce"], 16) + 1
        diff = window.normalized(root["state_diff"])
        same(diff.pop(("N", sender, "0x0")), hex(nonce), "post-transaction nonce")
        writes = []
        for (kind, address, key), value in diff.items():
            same(kind, "S", "unexpected trace change")
            writes.append([address, key, value])
        if i == 0:
            # The protocol writes the delayed hash once, outside the Invoke traces.
            writes.append(["0x1", hex(height - 10), history[height - 10]])
        rows.append(dict(height=height, hash=tx_hash, nonce=nonce, fee=fee, l2=l2, data=data,
                         calls=calls, events=events, writes=sorted(writes)))
    same(sum(len(row["events"]) for row in rows), block["event_count"], "event count")
    return rows


def candidate(rows, parent):
    receipts, changes = [], {}
    for row in rows:
        receipts.append(dict(
            transaction_hash=row["hash"], execution_status="SUCCEEDED", messages_sent=[],
            execution_resources=dict(l1_gas=0, l2_gas=row["l2"], l1_data_gas=row["data"]),
            actual_fee=dict(unit="FRI", amount=hex(row["fee"])),
            events=[dict(from_address=a, keys=k, data=v) for a, k, v in row["events"]]))
        # The first call is the sender's verified validate invocation.
        changes["N", row["calls"][0][0], "0x0"] = hex(row["nonce"])
        for address, key, value in row["writes"]:
            changes["S", address, key] = value
    # Both transactions credit the same sequencer. Keep only the last value
    # of each slot and omit any slot restored to the parent value.
    diff = [[*key, value] for key, value in changes.items() if parent.get(key) != value]
    return dict(number=rows[0]["height"], receipts=receipts, diff=diff)


@contextmanager
def worker(binary, image, rounds, mode):
    command = [binary, "multi-sync", image, str(rounds), mode]
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        def run(index, wanted):
            proc.stdin.write(bytes([index]))
            proc.stdin.flush()
            rows = []
            for want in wanted:
                row = json.loads(proc.stdout.readline(), object_pairs_hook=unique)
                blood.verify(row, want)
                rows.append(row)
            samples = [int(proc.stdout.readline()) for _ in range(rounds)]
            if min(samples) <= 0:
                raise ValueError(f"invalid timing at {rows[0]['height']}")
            return rows, samples

        try:
            yield run
            proc.stdin.close()
            same(proc.stdout.read(), b"", "unexpected worker output")
            same(proc.wait(), 0, "worker exit")
        finally:
            if proc.poll() is None:
                proc.kill()


def summary(blocks, capture, warmup):
    stats = summarize(blocks, warmup)
    heights = [block["height"] for block in blocks]
    rows = [row for h in heights for row in capture[h]]
    same(len(rows), stats["transactions"], "shared transaction count")
    stats.update(heights=heights, calls=sum(len(row["calls"]) for row in rows),
                 events=sum(len(row["events"]) for row in rows),
                 storage_updates=sum(block["storage_updates"] for block in blocks),
                 tx_storage_updates=sum(len(row["writes"]) for row in rows),
                 fee_fri=sum(row["fee"] for row in rows), l2_gas=sum(row["l2"] for row in rows),
                 l1_data_gas=sum(row["data"] for row in rows),
                 outputs_sha256=hashlib.sha256(json.dumps(rows, sort_keys=True).encode()).hexdigest())
    for key in COUNTERS:
        stats[key] = sum(row[key] for row in rows)
    totals = [sum(values) for values in zip(*(b["blood_ns"] for b in blocks), strict=True)][warmup:]
    stats.update(blood_ns=totals, blood_ns_median=median(totals))
    for name in ("blood", "c", "rust"):
        times = [median(b[name + "_ns"][warmup:]) for b in blocks]
        stats[name + "_block_p50_ns"] = median(times)
        stats[name + "_sum_block_p50_ns"] = sum(times)
    return stats


def compare(args, image):
    path = args.oracle / "fixtures"
    archive, heights = write(path, image)
    anchor = load(path, "execution")
    parent = {(kind, a, k): v for kind, a, k, v in anchor["reads"]}
    classes = {a: v for (kind, a, k), v in parent.items() if kind == "H"}
    history = {int(k): v for k, v in archive["history.json"]["hashes"].items()}
    history.update({h: archive[f"{h}.json"]["block"]["block_hash"] for h in HEIGHTS})
    reference, capture, elapsed, updates = {}, {}, {}, {}
    same([int(h) for h in C_RESOURCES], heights, "C measurements cover the same heights")
    with worker(args.blood, image, 1, "ref") as run:
        for index, height in enumerate(heights):
            wanted = expected(archive[f"{height}.json"], history, classes)
            for row, counts in zip(wanted, C_RESOURCES[str(height)], strict=True):
                same(set(counts), set(COUNTERS), "C measurements")
                for key in COUNTERS:
                    same(row.setdefault(key, counts[key]), counts[key], "C " + key)
            reference[height], _ = run(index, wanted)

    class Synchronized(list):
        # window.replay calls append after checking both peers and before
        # requesting the next height. Run Blood at this same height now.
        def append(self, record):
            super().append(record)
            if len(record) == 1:
                return  # class registration
            height = record[1]["number"]
            if height in reference:
                index = len(capture)
                same(heights[index], height, "worker order")
                capture[height], elapsed[height] = run(index, reference[height])

    def verify(records, table):
        same(list(capture), heights, "Blood contributions to the second tree")
        context = SimpleNamespace(table=table, anchor=anchor, modern=archive)
        tree = window.patricia.Roots(path, context).tree
        for height, (_, response) in zip(HEIGHTS, records, strict=True):
            if height in capture:
                response = candidate(capture[height], parent)
                updates[height] = sum(kind == "S" for kind, *_ in response["diff"])
            window.compare(height, archive[f"{height}.json"], response, tree)
            parent.update(((kind, a, k), v) for kind, a, k, v in response["diff"])

    with worker(args.blood, image, args.rounds + args.warmup, "fast") as run:
        result = profile(args, verify, Synchronized())
    shared = [b for b in result["blocks"] if b["height"] in capture]
    same([b["height"] for b in shared], heights, "same benchmark heights")
    for block in shared:
        h = block["height"]
        block.update(blood_ns=elapsed[h], storage_updates=updates[h])
    singles = [b for b in shared if b["transactions"] == 1]
    mixed = [b for b in shared if b["transactions"] > 1]
    same(len(singles), result["singles"]["blocks"], "single-transaction coverage")
    for key, blocks in (("shared", shared), ("singles", singles), ("mixed", mixed)):
        result[key] = summary(blocks, capture, args.warmup)
    binaries = [args.blood, args.bin / "window_rust", args.bin / "fees"]
    result["environment"] = blood.environment(args.cpu, binaries)
    result["environment"].pop("c_flags", None)
    result["environment"]["blood_cpu"] = os.getenv("BLOOD_CPU", "toolchain default")
    result["archive_sha256"] = DIGESTS
    result["description"] = (
        "One worker per engine. C and Perseverance alternate at each height, followed "
        "by Blood on shared heights. Every round starts from the same block pre-state. "
        "Execution excludes class loading, JSON and roots. Raw arrays include warmup, "
        "summaries exclude it. The second tree uses verified peer effects outside "
        "the shared heights. Raw VM counters compare both Blood modes to a separate C call capture.")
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
    if args.cpu not in os.sched_getaffinity(0):
        parser.error("choose an allowed Linux CPU")
    os.sched_setaffinity(0, {args.cpu})
    with tempfile.TemporaryDirectory() as tmp:
        report = compare(args, Path(tmp) / "multi.words")
    args.json.write_text(json.dumps(report, indent=2) + "\n")
    for group in ("singles", "mixed", "shared"):
        data = report[group]
        print(f"{group:8} {data['blocks']} blocks, {data['transactions']} transactions")
        for engine in ("rust", "c", "blood"):
            print(f"  {engine:8} {data[engine + '_ns_median'] / 1e6:.3f} ms")
    print(f"Checked both trees across {len(HEIGHTS)} heights with {data['blocks']} Blood blocks.")
