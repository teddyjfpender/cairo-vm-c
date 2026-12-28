"""Check the 31 complete single-transaction SN_MAIN blocks in the 0.14.4 window.

Compare the reference and fast Blood paths to RPC receipts, state diffs and
traces. RPC does not publish raw Cairo steps or EC_OP counts here. Compare
these counters to C VM measurements. Also compare the system block-hash write. No Patricia roots are computed by this benchmark.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import statistics
import subprocess
import tempfile

from prepare import ACCOUNT, CLASSES, DIGESTS, HEIGHTS, ROOT, same, unique, write
from bench import BUILD, environment

# Every one of these 31 transactions has the same resource counts in the C
# replay. CvmCall.own.steps in blockifier/call.c:copy_calls covers validate,
# execute, its child and fee transfer. Only validate uses CVM_EC_OP.
C_STEPS = 429 + 384 + 534 + 371
C_EC_OP = 3
# C's step-metered validate / execute / child own holes are 9, 13
# and either 19 or 20. Exclude the gas-metered fee transfer.
EXTRA_HOLE = {20061002, 20061004, 20061005, 20061008, 20061017, 20061021, 20061028,
              20061040, 20061044, 20061045, 20061050, 20061056, 20061063, 20061065, 20061069}


def collect(call, calls, events):
    address = call["contract_address"]
    same(call["class_hash"], CLASSES[address], "trace class")
    same((call["call_type"], call["entry_point_type"], call["is_reverted"], call["messages"]),
         ("CALL", "EXTERNAL", False, []), "successful call")
    calls.append([address, call["entry_point_selector"], call["result"]])
    for event in call["events"]:
        events.append((event["order"], [address, event["keys"], event["data"]]))
    for child in call["calls"]:
        collect(child, calls, events)


def storage(diff, nonce):
    for key, rows in diff.items():
        if key not in ("storage_diffs", "nonces"):
            same(rows, [], "unexpected " + key)
    same(diff["nonces"], [{"contract_address": ACCOUNT, "nonce": hex(nonce)}], "nonce")
    return sorted([row["address"], entry["key"], entry["value"]]
                  for row in diff["storage_diffs"] for entry in row["storage_entries"])


def expected(record, history, index=None):
    block = record["block"]
    height = block["block_number"]
    if index is None:
        same(len(block["transactions"]), 1, "single transaction")
    at = index or 0
    item = block["transactions"][at]
    tx, receipt = item["transaction"], item["receipt"]
    trace = record["traces"][at]
    root = trace["trace_root"]
    tx_hash = receipt["transaction_hash"]
    same(record["hashes"]["transactions"][at], tx_hash, "block transaction")
    same(trace["transaction_hash"], tx_hash, "trace hash")
    same((root["type"], receipt["type"], receipt["execution_status"], receipt["messages_sent"]),
         ("INVOKE", "INVOKE", "SUCCEEDED", []), "receipt")
    same(receipt["finality_status"], block["status"], "finality")
    resources = receipt["execution_resources"]
    same(resources, root["execution_resources"], "trace resources")
    same(resources["l1_gas"], 0, "L1 gas")
    l2, data = resources["l2_gas"], resources["l1_data_gas"]
    fee = (l2 * (int(block["l2_gas_price"]["price_in_fri"], 16) + int(tx["tip"], 16))
           + data * int(block["l1_data_gas_price"]["price_in_fri"], 16))
    same(receipt["actual_fee"], {"unit": "FRI", "amount": hex(fee)}, "fee")

    calls, events = [], []
    for phase in ("validate", "execute", "fee_transfer"):
        ordered = []
        collect(root[phase + "_invocation"], calls, ordered)
        for i, (order, event) in enumerate(sorted(ordered)):
            same(order, i, phase + " event index")
            events.append(event)
    if index is None:
        same(len(events), block["event_count"], "event count")
    same(events, [[e["from_address"], e["keys"], e["data"]] for e in receipt["events"]],
         "ordered events")

    nonce = int(tx["nonce"], 16) + 1
    writes = storage(root["state_diff"], nonce)
    # The protocol also stores the hash from ten blocks earlier at address 1.
    # This is a block-level system update and is absent from the Invoke trace.
    system = ["0x1", hex(height - 10), history[height - 10]]
    if index is None:
        same(storage(record["update"]["state_diff"], nonce), sorted([*writes, system]), "block writes")
    return dict(height=height, hash=tx_hash, nonce=nonce, fee=fee, l2=l2, data=data,
                events=events, calls=calls, writes=sorted([*writes, system]), steps=C_STEPS,
                ec_op=C_EC_OP, holes=41 + (height in EXTRA_HOLE), syscalls=21)


def verify(actual, want):
    height = want["height"]
    same(set(actual), set(want), f"block {height} fields")
    if not isinstance(actual["writes"], list):
        raise ValueError(f"block {height} writes")
    actual["writes"].sort()
    for key, value in want.items():
        if json.dumps(actual[key]) != json.dumps(value):
            raise ValueError(f"block {height} {key}: {actual[key]!r} != {value!r}")
    return [actual["steps"], actual["ec_op"]]


def invoke(binary, image, records, mode, rounds=0, warmup=0, repeat=False, capture=None):
    raw = subprocess.check_output([binary, "modern-repeat" if repeat else "modern", image, str(rounds + warmup), mode], cwd=ROOT)
    rows = [json.loads(line, object_pairs_hook=unique) for line in raw.splitlines()]
    n = len(records)
    same(len(rows), (1 + rounds + warmup) * n, mode + " output length")
    counters = [verify(rows[i], want) for i, want in enumerate(records)]
    if capture is not None:
        capture.update((row["height"], row) for row in rows[:n])
    times = []
    for r in range(1, rounds + warmup + 1):
        batch = []
        for i, want in enumerate(records):
            row = rows[r * n + i]
            if (set(row) != {"round", "height", "ns"} or any(type(x) != int for x in row.values())
                    or row["round"] != r or row["height"] != want["height"] or row["ns"] <= 0):
                raise ValueError(f"unexpected {mode} timing {row}")
            batch.append(row["ns"])
        if r > warmup:
            times.append(batch)
    return counters, dict(samples_ns=list(map(sum, times)), blocks_ns=times)


def measure(args, image):
    archive, heights = write(args.fixtures, image)
    history = {int(k): h for k, h in archive["history.json"]["hashes"].items()}
    history.update({h: archive[f"{h}.json"]["block"]["block_hash"] for h in HEIGHTS})
    records = [expected(archive[f"{h}.json"], history) for h in heights]
    reference, _ = invoke(args.blood, image, records, "ref")
    fast, _ = invoke(args.blood, image, records, "fast")
    same(fast, reference, "steps and EC_OP per block")
    verified = dict(blocks=len(records), transactions=len(records), heights=heights,
                    steps=sum(a for a, _ in fast), ec_op=sum(b for _, b in fast),
                    steps_and_ec_op=fast, fee_fri=sum(r["fee"] for r in records),
                    l2_gas=sum(r["l2"] for r in records), l1_data_gas=sum(r["data"] for r in records),
                    calls=sum(len(r["calls"]) for r in records),
                    events=sum(len(r["events"]) for r in records),
                    storage_updates=sum(len(r["writes"]) for r in records),
                    outputs_sha256=hashlib.sha256(json.dumps(records, sort_keys=True).encode()).hexdigest())
    print(f"Verified {len(records)} full single-transaction blocks, {verified['calls']} calls, "
          f"{verified['events']} events, {verified['steps']} steps and {verified['ec_op']} EC_OP.")
    runs = []
    for _ in range(args.samples):
        counter, sample = invoke(args.blood, image, records, "fast", args.rounds, args.warmup, args.repeat)
        same(counter, reference, "timed peer counters")
        runs.append(sample)
    summary = {}
    if runs:
        times = (runs[0]["samples_ns"] if len(runs) == 1
                 else [statistics.median(r["samples_ns"]) for r in runs])
        lo, mid, hi = (statistics.quantiles(times, n=4, method="inclusive")
                       if len(times) > 1 else times * 3)
        blocks = [statistics.median(statistics.median(row[i] for row in run["blocks_ns"])
                                    for run in runs) for i in range(len(records))]
        summary = dict(replay_ns_p25=lo, replay_ns_p50=mid, replay_ns_p75=hi,
                       tx_per_second=len(records) * 1e9 / mid, block_ns_by_height=blocks,
                       block_ns_p50=statistics.median(blocks),
                       block_ns_p95=statistics.quantiles(blocks, n=100, method="inclusive")[94])
        print(f"Blood {mid/1e6:.3f} ms/{len(records)} blocks, {summary['tx_per_second']:.1f} tx/s")
    return dict(verified=verified, summary=summary, runs=runs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixtures", type=Path, help="directory with modern.json.gz and execution.json.gz")
    parser.add_argument("--blood", type=Path, default=BUILD / "blood-vm")
    parser.add_argument("--repeat", action="store_true",
                        help="repeat each height as in the paired Perseverance/C benchmark")
    parser.add_argument("--samples", type=int, default=1,
                        help="processes, one by default as in the paired oracle")
    parser.add_argument("--rounds", type=int, default=16)
    parser.add_argument("--warmup", type=int, default=2)
    parser.add_argument("--cpu", type=int)
    parser.add_argument("--check-only", action="store_true")
    parser.add_argument("--json", type=Path)
    args = parser.parse_args()
    if args.samples < 1 or args.rounds < 1 or args.warmup < 0 or args.rounds + args.warmup > 10000:
        parser.error("need at least one sample and 1..10000 rounds including any warmup")
    if args.check_only:
        args.samples = args.rounds = args.warmup = 0
    if args.cpu is not None:
        if not hasattr(os, "sched_getaffinity") or args.cpu not in os.sched_getaffinity(0):
            parser.error("choose an allowed Linux CPU")
        os.sched_setaffinity(0, {args.cpu})
    args.blood = args.blood.resolve(strict=True)
    report = environment(args.cpu, [args.blood])
    report.pop("c_flags", None)
    report.update(chain="SN_MAIN", protocol="0.14.4", repeat_per_height=args.repeat, archive_sha256=DIGESTS, samples=args.samples,
                  rounds_per_sample=args.rounds, warmup=args.warmup,
                  blood_cpu=os.getenv("BLOOD_CPU", "toolchain default"),
                  timing="sum of block execution times, excluding input decoding, pre-state setup, "
                         "output verification and roots",
                  statistic="median of rounds" if args.samples <= 1 else "median of process medians")
    with tempfile.TemporaryDirectory() as tmp:
        report.update(measure(args, Path(tmp) / "modern.words"))
    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
