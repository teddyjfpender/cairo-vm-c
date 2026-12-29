"""Check original SN_MAIN blocks 0..99 in C, Blood and optionally Perseverance.

Each process verifies one untimed replay, warms up, then times whole blocks.
Summaries use medians per process and paired ratios across processes. Use
--json to retain the original nanosecond measurements for every block.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import statistics
import subprocess
import sys
import tempfile

import c_peer
from c_peer import BF, engine, expected_diff, legacy
from prepare import ROOT, load, write

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / "blood"))
from bench import BUILD, environment, interval

HEIGHTS = range(100)
CHECKS = ("blocks", "transactions", "traced_transactions", "steps", "calls", "messages",
          "roots", "final_hash", "final_root")


def expected_blocks(archive, details):
    """RPC traces omit selectors and steps. Take only these two fields from C."""
    tx_index = 0
    expected = []
    for height in HEIGHTS:
        record = archive[f"{height:04}.json"]
        block = record["block"]
        txs, calls, messages, classes = [], [], [], [legacy.GENESIS_CLASS]
        rows = zip(block["transactions"], record["hashes"]["transactions"],
                   record["traces"], strict=True)
        for item, tx_hash, trace in rows:
            steps, selectors = details[tx_index]
            tx_index += 1
            base = len(calls)
            txs.append([tx_hash, base, len(messages), steps])
            deploy = item["transaction"]["type"] == "DEPLOY"
            if deploy:
                classes.append(item["receipt"]["contract_address"])
            key = "constructor_invocation" if deploy else "execute_invocation"
            tree, sent = [], []
            legacy.flatten(tree, sent, trace["trace_root"][key])
            for (parent, address, caller, args, result), selector in zip(tree, selectors, strict=True):
                calls.append([-1 if parent == -1 else base + parent, address, caller, selector,
                              args, result])
            for msg in sorted(sent, key=lambda m: m["order"]):
                messages.append([msg["from_address"], msg["to_address"], msg["payload"]])
        writes = [[a, k, v] for kind, a, k, v in expected_diff(record) if kind == 0]
        expected.append(dict(txs=txs, calls=calls, messages=messages, classes=classes, writes=writes))
    legacy.same(tx_index, len(details), "C transaction count")
    return expected


def check_block(actual, expected, label):
    legacy.same(set(actual), set(expected), label + " output fields")
    if not isinstance(actual["writes"], list):
        raise ValueError(label + " writes must be a list")
    actual["writes"].sort()
    for key, items in expected.items():
        got = actual[key]
        if not isinstance(got, list) or len(got) != len(items):
            raise ValueError(f"{label} expected {len(items)} {key}")
        # Preserve integer vs boolean and integer vs float distinctions.
        for i, (a, b) in enumerate(zip(got, items, strict=True)):
            if json.dumps(a) != json.dumps(b):
                raise ValueError(f"{label} {key}[{i}] {a!r} != {b!r}")


def check_commitments(archive, observed):
    with engine() as (lib, handle):
        check = legacy.commitments(legacy.pedersen(lib, handle))
        for height, output in enumerate(observed):
            record = archive[f"{height:04}.json"]
            class_hash, *deployed = output["classes"]
            diff = [(0, a, k, value) for a, k, value in output["writes"]]
            diff.extend((2, address, "", class_hash) for address in deployed)
            legacy.same(sorted(diff), expected_diff(record), f"block {height} diff")
            tx_hashes = [tx[0] for tx in output["txs"]]
            check(dict(record, hashes={"transactions": tx_hashes}), diff)


def durations(blocks, rounds):
    if len(blocks) != rounds:
        raise ValueError("wrong number of timed replays")
    for batch in blocks:
        if len(batch) != len(HEIGHTS) or any(type(n) is not int or n <= 0 for n in batch):
            raise ValueError("expected positive nanosecond durations for every block")
    return dict(samples_ns=list(map(sum, blocks)), blocks_ns=blocks)


def blood_peer(binary, image, mode, archive, expected, rounds=0, warmup=0):
    cmd = [binary, "genesis", image, str(rounds + warmup), mode]
    raw = subprocess.check_output(cmd, cwd=ROOT)
    rows = [json.loads(line, object_pairs_hook=legacy.unique) for line in raw.splitlines()]
    n = len(HEIGHTS)
    legacy.same(len(rows), n * (1 + warmup + rounds), f"Blood {mode} response length")
    for i in HEIGHTS:
        check_block(rows[i], expected[i], f"Blood {mode} block {i}")
    if not rounds:  # Later processes have to reproduce the same verified data.
        check_commitments(archive, rows[:n])
    blocks = []
    for r in range(1, 1 + warmup + rounds):
        batch = []
        for height in HEIGHTS:
            row = rows[r * n + height]
            if (set(row) != {"round", "height", "ns"} or type(row["round"]) is not int
                    or type(row["height"]) is not int or (row["round"], row["height"]) != (r, height)):
                raise ValueError(f"Blood {mode} unexpected timing row {row}")
            batch.append(row["ns"])
        blocks.append(batch)
    durations(blocks[:warmup], warmup)
    return durations(blocks[warmup:], rounds)

def native_peer(name, command, archive_path, verified, rounds, warmup):
    cmd = [*command, archive_path, "--rounds", str(rounds), "--warmup", str(warmup)]
    row = json.loads(subprocess.check_output(cmd, cwd=ROOT), object_pairs_hook=legacy.unique)
    for key in CHECKS:
        legacy.same(row[key], verified[key], f"{name} {key}")
    legacy.same((row["rounds"], row["warmup"]), (rounds, warmup), f"{name} rounds")
    result = durations(row["blocks_ns"], rounds)
    legacy.same(result["samples_ns"], row["samples_ns"], f"{name} totals")
    return result


def summary(runs, transactions):
    times = {name: [statistics.median(group[name]["samples_ns"]) for group in runs]
             for name in runs[0]}
    result = {}
    for name, medians in times.items():
        lo, mid, hi = statistics.quantiles(medians, n=4, method="inclusive")
        # Each height gets one median per process, then one median over the groups.
        blocks = [statistics.median(statistics.median(row[i] for row in group[name]["blocks_ns"])
                                    for group in runs) for i in HEIGHTS]
        stats = dict(replay_ns_p25=lo, replay_ns_p50=mid, replay_ns_p75=hi,
                     tx_per_second=transactions * 1e9 / mid, block_ns_by_height=blocks,
                     block_ns_p50=statistics.median(blocks),
                     block_ns_p95=statistics.quantiles(blocks, n=100, method="inclusive")[94])
        for other in ("c", "rust"):
            if other not in times:
                continue
            ratios = [x / y for x, y in zip(times[other], medians, strict=True)]
            stats[f"speedup_over_{other}"] = statistics.median(ratios)
            stats[f"speedup_over_{other}_ci95"] = interval(ratios)
        result[name] = stats
    return result


def compare(args, path, image):
    archive = load(path)
    write(archive, image)
    details = []
    c_result = c_peer.run(path, 0, 0, details)
    verified = {key: c_result[key] for key in CHECKS}
    expected = expected_blocks(archive, details)
    verified.update(deploys=sum(len(r["classes"]) - 1 for r in expected),
                    storage_updates=sum(len(r["writes"]) for r in expected),
                    transactions_by_height=[len(r["txs"]) for r in expected],
                    outputs_sha256=hashlib.sha256(json.dumps(expected, sort_keys=True).encode()).hexdigest())
    for mode in ("fast", "ref"):
        blood_peer(args.blood, image, mode, archive, expected)
    commands = {"c": [sys.executable, "-B", HERE / "c_peer.py"]}
    if args.rust:
        commands["rust"] = [args.rust]
        native_peer("rust", commands["rust"], path, verified, 0, 0)
    order = [*commands, "blood"]
    print(f"Verified {verified['transactions']} transactions, {verified['calls']} calls, "
          f"{verified['messages']} messages, {verified['steps']} steps and {verified['roots']} roots "
          f"across {', '.join(order)} and Blood ref.", file=sys.stderr)
    runs = []
    # Rotate pairs. Every six samples cover all orders for three peers.
    for i in range(args.samples):
        group = {}
        for name in (order if i % 2 == 0 else reversed(order)):
            if name == "blood":
                group[name] = blood_peer(args.blood, image, "fast", archive, expected,
                                         args.rounds, args.warmup)
            else:
                group[name] = native_peer(name, commands[name], path, verified,
                                          args.rounds, args.warmup)
        runs.append(group)
        if i % 2:
            order = order[1:] + order[:1]
    return dict(verified=verified, summary=summary(runs, verified["transactions"]) if runs else {},
                runs=runs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, help="pinned genesis.json.gz")
    parser.add_argument("--blood", type=Path, default=BUILD / "blood-vm")
    parser.add_argument("--rust", type=Path, nargs="?", const=HERE / "perseverance/build/genesis",
                        help="also time the Perseverance peer, optionally at a custom path")
    parser.add_argument("--samples", type=int, default=6, help="paired process groups")
    parser.add_argument("--rounds", type=int, default=3, help="timed full replays per process")
    parser.add_argument("--warmup", type=int, default=1, help="extra untimed replays per process")
    parser.add_argument("--cpu", type=int, help="pin all peers to this logical CPU on Linux")
    parser.add_argument("--check-only", action="store_true")
    parser.add_argument("--json", type=Path, help="save metrics, raw timings and environment")
    args = parser.parse_args()
    if args.samples < 2 or args.rounds < 1 or args.warmup < 0 or args.warmup + args.rounds > 10000:
        parser.error("need at least two samples and 1..10000 rounds including any warmup")
    if args.check_only:
        args.samples = args.rounds = args.warmup = 0
    if args.cpu is not None:
        if not hasattr(os, "sched_getaffinity") or args.cpu not in os.sched_getaffinity(0):
            parser.error("choose an allowed Linux CPU")
        os.sched_setaffinity(0, {args.cpu})
    args.blood = args.blood.resolve(strict=True)
    artifacts = [args.blood, BF / "build/genesis.so"]
    if args.rust:
        args.rust = args.rust.resolve(strict=True)
        artifacts.append(args.rust)
    report = environment(args.cpu, artifacts)
    report.update(c_worker="reused across heights and timed passes", chain="SN_MAIN", heights=[0, 99], archive_sha256=legacy.SHA256,
                  kernel=platform.release(), python=platform.python_version(),
                  samples=args.samples, rounds_per_sample=args.rounds, warmup=args.warmup,
                  c_flags=(BF / "build/cvm/.installed").read_text().splitlines(),
                  c_driver=[os.getenv("CC", "cc"), os.getenv("CFLAGS", "-O3")],
                  blood_cpu=os.getenv("BLOOD_CPU", "toolchain default"),
                  timing="sum of native block execution intervals on fresh replay state, "
                         "excluding input decoding, class preparation, verification and roots")
    with tempfile.TemporaryDirectory() as tmp:
        report.update(compare(args, args.archive.resolve(strict=True), Path(tmp) / "genesis.words"))
    for name, stats in report["summary"].items():
        ratios = "  ".join(f"{stats['speedup_over_' + other]:.3f}x {other}"
                            for other in ("c", "rust") if other in report["summary"])
        print(f"{name:6} {stats['replay_ns_p50'] / 1e6:9.3f} ms/100 blocks  "
              f"{stats['tx_per_second']:8.1f} tx/s  {ratios}")
    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
