"""Replay pinned 0.14.4 blocks through the native candidate API.

Trusted CVM-216 oracle checkout only. Validate class and state openings before
supplying initial reads. No transaction effects are passed to the executor.
"""
import argparse
from collections import Counter
from contextlib import nullcontext
from hashlib import sha256
import json
from pathlib import Path
from statistics import median
import subprocess
from tempfile import TemporaryFile
import sys
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "bench/contracts"))
from frames import check, read_archive
import native
import window_roots
import commitments

FIRST, LAST = 20061000, 20061099


def normalized(diff):
    data = {}
    for group in diff["storage_diffs"]:
        for row in group["storage_entries"]:
            data["S", group["address"], row["key"]] = row["value"]
    for row in diff["nonces"]:
        data["N", row["contract_address"], "0x0"] = row["nonce"]
    for row in diff["deployed_contracts"]:
        data["H", row["address"], "0x0"] = row["class_hash"]
    count = (sum(len(group["storage_entries"]) for group in diff["storage_diffs"]) +
             len(diff["nonces"]) + len(diff["deployed_contracts"]))
    check(len(data) == count, "duplicate expected change")
    check(not any(rows for k, rows in diff.items()
                  if k not in ("storage_diffs", "nonces", "deployed_contracts")), "class updates")
    return data


def compare(height, data, output, tree):
    block, update = data["block"], data["update"]
    check(output["number"] == height == block["block_number"], "height")
    counts = Counter()
    for idx, (row, actual) in enumerate(zip(block["transactions"], output["receipts"], strict=True)):
        receipt = row["receipt"]
        required = {"transaction_hash", "execution_status", "execution_resources",
                    "actual_fee", "messages_sent", "events"}
        if receipt["execution_status"] == "REVERTED":
            required.add("revert_reason")
        check(required <= actual.keys(), (height, idx, "incomplete receipt"))
        for k, v in actual.items():
            check(receipt[k] == v, (height, idx, k, str(receipt[k])[:250], str(v)[:250]))
        counts[actual["execution_status"]] += 1
        counts["events"] += len(actual["events"])
    changes = {(kind, a, k): v for kind, a, k, v in output["diff"]}
    expected = normalized(update["state_diff"])
    check(len(changes) == len(output["diff"]), "duplicate change")
    check(changes == expected, (height, "diff", list(changes.items() ^ expected.items())[:2]))
    check(hex(tree.root()) == update["old_root"], (height, "parent root"))
    writes, nonces, deployed = {}, {}, {}
    for (kind, a, k), value in changes.items():
        if kind == "S":
            writes[int(a, 16), int(k, 16)] = int(value, 16)
        elif kind == "N":
            nonces[a] = int(value, 16)
        else:
            deployed[a] = value
    root = tree.advance(window_roots.diff(writes, nonces, deployed))
    check(root == block["new_root"] == update["new_root"], (height, "state root", root))
    commitments.verify(block, output["receipts"], changes, root, lambda x, y: tree.compute("pair", x, y))
    return counts


def receive(proc, height, stage):
    line = proc.stdout.readline()
    if not line:
        # A killed executor and a wrong receipt are distinct failures. Never
        # advance the parent on EOF, even when the worker exited cleanly.
        try:
            code = proc.wait(timeout=2)
        except subprocess.TimeoutExpired:
            raise ValueError((height, stage, "executor closed its output")) from None
        cause = f"signal {-code}" if code < 0 else f"exit {code}"
        raise ValueError((height, stage, cause))
    try:
        return json.loads(line)
    except json.JSONDecodeError as error:
        raise ValueError((height, stage, "malformed executor output")) from error


def replay(args, table, capture=None):
    full = getattr(args, "full_receipts", False)
    owned = getattr(args, "owned_receipts", False)
    execution_only = getattr(args, "full_execution_only", False)
    observations = []
    path = args.oracle / "fixtures"
    seed = read_archive(path, "execution")
    modern = read_archive(path, "modern")
    window = SimpleNamespace(anchor=seed, modern=modern, table=table)
    verifier = window_roots.Roots(args.oracle, path, window)
    tree = verifier.tree
    first, last = FIRST, LAST
    legacy = []
    expected = (279, 95, 1525)
    if getattr(args, "connected", None):
        import connected

        legacy = connected.extend(args.connected, tree, seed, modern)
        last = connected.followup.LAST
        expected = (505, 119, 2562)
    if getattr(args, "continuation", None):
        import continuation

        continuation.extend(args.continuation, tree, seed, modern)
        last = continuation.LAST
        expected = (391, 104, 1936)
    if getattr(args, "followup", None):
        import followup

        # Start from fresh openings after the mixed block.
        # None of the old parent reads, aliases or nodes enter this run.
        tree, seed, modern = followup.prepare(args.followup, tree, seed["classes"])
        first, last = followup.FIRST, followup.LAST
        expected = (112, 15, 612)
    raw = seed["classes"]
    # Independent V2 hash for every class, verified against the parent trie.
    # Send one class at a time, keeping only the short hash list on disk.
    with TemporaryFile("w+") as results:
        with subprocess.Popen([args.fees, "--class-hash"], stdin=subprocess.PIPE,
                              stdout=results, text=True) as child:
            with child.stdin as stream:
                for row in raw.values():
                    stream.write(json.dumps(row["class"]) + "\n")
        check(child.returncode == 0, "class hash computation")
        results.seek(0)
        hashes = results.read().splitlines()
    compiled = dict(zip(raw, hashes, strict=True))
    tree.check_classes(compiled)
    reads = list(seed["reads"])
    if first == FIRST:
        reads += [["S", "0x2", hex(k), hex(v)] for k, v in verifier.aliases.items()]
        reads.append(["S", "0x2", "0x0", hex(verifier.counter)])
    for a, (cls, _, nonce) in tree.accounts.items():
        reads.extend([["H", a, "0x0", hex(cls)], ["N", a, "0x0", hex(nonce)]])
    for n in range(first-10, last-9):
        v = tree.nodes.read(tree.accounts["0x1"][1], "0x1", n)
        reads.append(["S", "0x1", hex(n), hex(v)])
    classes = [[h, compiled[h], row["version"] >= [1, 7, 0], row["class"], row["version"]] for h, row in raw.items()]
    classes.extend(legacy)
    class_count = len(classes)
    del raw, seed, window, verifier
    init = dict(classes=classes, reads=reads, workers=args.workers, rounds=args.rounds,
                chained=args.chained_os)
    if args.pair:
        if execution_only:
            init["execution_only"] = True
        if full:
            init["full_receipts"] = True
            init["owned_receipts"] = owned
        init["rust_workers"] = args.rust_workers
        init["audit_reads"] = args.audit_reads
    speculative = {}
    history = modern["history.json"]["hashes"].copy()
    total, times, native_times, retries = Counter(), [], [], 0
    command = [args.exe]
    if args.pair:
        command += ["--verify-c", str(args.workers)]
        if args.chained_os:
            command.append("--chained-os")
    if args.capture_dir:
        args.capture_dir.mkdir()
        command += ["--capture-dir", str(args.capture_dir)]
    record = args.record_input.open("x") if args.record_input else nullcontext()
    with record as replay_input, subprocess.Popen(
            command, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        stage = "initialization"
        try:
            streaming = getattr(args, "stream_classes", False)
            if streaming:
                check(not replay_input, "cannot record a streamed input")
                init.update(classes=[], streamed_classes=class_count)
            start = json.dumps(init) + "\n"
            if capture is not None:
                # Keep the original wire records for both timed processes.
                # Classes still arrive one by one in the streamed format.
                capture.append([start])
            proc.stdin.write(start)
            if replay_input:
                replay_input.write(start)
            del start
            if streaming:
                for i, row in enumerate(classes):
                    stage = ("class", i)
                    line = json.dumps(row) + "\n"
                    if capture is not None:
                        capture[0].append(line)
                    proc.stdin.write(line)
                    classes[i] = None
            del init, classes, reads
            for n in range(first, last + 1):
                data = modern[f"{n}.json"]
                block = data["block"]
                check(history[str(n-1)] == block["parent_hash"] and
                      block["block_hash"] == data["update"]["block_hash"], (n, "block linkage"))
                history[str(n)] = block["block_hash"]
                payload = {k: block[k] for k in ("starknet_version", "l1_da_mode", "sequencer_address",
                           "block_number", "timestamp", "l1_gas_price", "l2_gas_price", "l1_data_gas_price")}
                payload.update(delayed=history[str(n-10)], transactions=[t["transaction"]
                               for t in block["transactions"]])
                if args.capture_dir or full:
                    anchor = dict(block_number=n, block_hash=block["block_hash"], state_root=block["new_root"],
                                  parent_hash=block["parent_hash"], parent_state_root=data["update"]["old_root"])
                    payload["anchor"] = anchor
                if args.check_migration and n == first:
                    payload["check_migration"] = True
                request = json.dumps(payload) + "\n"
                stage = ("block", n)
                proc.stdin.write(request)
                proc.stdin.flush()
                output = receive(proc, n, "execution")
                counts = compare(n, data, output, tree)
                check(output.get("execution_only", False) is execution_only, "wrong receipt profile")
                total.update(counts)
                if full:
                    from full_receipts import validate
                    rows = output["full_samples"]
                    check(len(rows) == args.rounds, "missing full capture timings")
                    for i, sample in enumerate(rows):
                        check(sample.get("owned") is owned, "wrong retention policy")
                        validate(sample, len(payload["transactions"]), counts["REVERTED"],
                                 (n + i) % 2 == 0, args.audit_reads)
                        check(sample["c"]["execution_witness_ns"] == output["c_ns"][i] and
                              sample["rust"]["execution_witness_ns"] == output["ns"][i],
                              "clock mismatch")
                    observations.append(dict(height=n, samples=rows))
                else:
                    check(not output.get("full_samples"), "unexpected full receipt timings")
                if capture is not None:
                    capture.append((request, output))
                if args.capture_dir:
                    # The executor cannot release even a fully compared capture until
                    # these independent commitment and root checks have succeeded.
                    order = [tx["receipt"]["transaction_hash"] for tx in block["transactions"]]
                    proc.stdin.write(json.dumps(dict(verified=anchor, order=order)) + "\n")
                    proc.stdin.flush()
                    stored = receive(proc, n, "capture publication")
                    filename = f"{n:020}-{int(anchor['block_hash'], 16):#066x}.capture"
                    manifest = (args.capture_dir / filename).read_bytes()
                    check(stored == dict(stored=n, bytes=len(manifest)), "capture length")
                    check(manifest[:8] == b"PVEXCAP1" and sha256(manifest[40:]).digest() == manifest[8:40],
                          "capture framing")
                    body = json.loads(manifest[40:])
                    check(body["schema"] == "perseverance-execution-capture-v1" and body["anchor"] == anchor,
                          "capture anchor")
                    check([h for h, _ in body["transactions"]] == order, "capture order")
                    if replay_input:
                        replay_input.write(json.dumps(payload) + "\n")
                    total["captures"] += 1
                    total["capture_bytes"] += len(manifest)
                if not args.pair:
                    check("c_ns" not in output, "pass --pair for window_rust")
                check(len(output["ns"]) == args.rounds and min(output["ns"]) > 0, "bad timing")
                times.append(output["ns"])
                if args.pair:
                    check(output["workers"] == args.rust_workers, "wrong Rust worker count")
                    if args.audit_reads:
                        extras = output["speculative"]
                        check(len(extras) == args.rounds and all(
                            len(row) == 4 and all(type(x) is int and x >= 0 for x in row) for row in extras),
                              "missing parallel read check")
                        if any(any(row) for row in extras):
                            speculative[n] = extras
                    check(output["migration_checked"] == (args.check_migration and n == first),
                          "missing or unexpected migration check")
                    check(output["c_workers"] == args.workers and output["chained_os"] == args.chained_os,
                          "wrong comparison profile")
                    check(len(output["c_ns"]) == args.rounds and min(output["c_ns"]) > 0, "bad C timing")
                    native_times.append(output["c_ns"])
                retries += output["retries"]
            proc.stdin.close()
            if full or execution_only:
                check(not proc.stdout.read(), "unexpected executor output")
            code = proc.wait()
            if code:
                cause = f"signal {-code}" if code < 0 else f"exit {code}"
                raise ValueError((last, "executor shutdown", cause))
        except BrokenPipeError as error:
            try:
                code = proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                raise ValueError((stage, "executor closed its input")) from error
            cause = f"signal {-code}" if code < 0 else f"exit {code}"
            raise ValueError((stage, "executor closed its input", cause)) from error
        finally:
            if proc.poll() is None:
                proc.kill()
    check((total["SUCCEEDED"], total["REVERTED"], total["events"]) == expected,
          "unexpected transaction or event counts")
    samples = [sum(run) for run in zip(*times, strict=True)]
    report = dict(first=first, last=last, classes=class_count, **total, root=hex(tree.root()),
                  workers=args.workers, chained_os=args.chained_os)
    if args.pair:
        report.update(rust_workers=args.rust_workers, migration_checked=args.check_migration,
                      rust_ns=samples, rust_ms=median(samples) / 1e6)
        if args.audit_reads:
            report["additional_rust_reads"] = speculative
        samples = [sum(run) for run in zip(*native_times, strict=True)]
        if full:
            from full_receipts import summarize
            check(total["events"] == 1525 and class_count == 75, "wrong window")
            report["full_receipts"] = observations
            report["capture_summary"] = summarize(
                [[block["samples"][r] for block in observations] for r in range(args.rounds)])
            if args.capture_dir:
                report["publication_untimed"] = True
        elif execution_only:
            report["full_execution_only"] = True
            report["full_blocks_ns"] = dict(c=native_times, rust=times)
            report["full_execution_speedup"] = median(report["rust_ns"]) / median(samples)
        elif args.capture_dir:
            # Retention, comparisons, verification, fsync and readback are
            # outside the paired clocks. Never score this as a benchmark.
            report["capture_verification_only"] = True
        else:
            report["speedup"] = median(report["rust_ns"]) / median(samples)
    report["last_round_retries"] = retries
    return dict(**report, candidate_ns=samples, median_ms=median(samples) / 1e6)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("oracle", type=Path)
    p.add_argument("fees", type=Path)
    p.add_argument("exe", type=Path)
    extra = p.add_mutually_exclusive_group()
    extra.add_argument("--continuation", type=Path,
                       help="also execute captured mainnet blocks 20061100 through 20061150")
    extra.add_argument("--followup", type=Path,
                       help="execute a separate window of mainnet blocks 20061152 through 20061199")
    extra.add_argument("--connected", type=Path, nargs=4,
                       metavar=("CONTINUATION", "MIXED", "FOLLOWUP", "PROOFS"),
                       help="replay 200 blocks from one parent with a mixed-class runner")
    p.add_argument("--record-input", type=Path,
                   help="record verified archive inputs in a new JSONL file for check_node.py")
    p.add_argument("--capture-dir", type=Path,
                   help="persist and reopen checked SNOS manifests in a new directory, with --pair --rounds 1")
    p.add_argument("--audit-reads", action="store_true",
                   help="verify Rust-only speculative reads against serial Rust and parent openings")
    p.add_argument("--rust-workers", type=int, default=1, choices=range(1, 65),
                   help="1 for serial Rust, 2-64 for its persistent execute_txs pool")
    p.add_argument("--workers", type=int, default=1, choices=range(1, 65))
    p.add_argument("--rounds", type=int, default=1)
    p.add_argument("--chained-os", action="store_true")
    p.add_argument("--stream-classes", action="store_true",
                   help="load one class at a time with a matching window or window_rust")
    p.add_argument("--pair", action="store_true", help="use window_rust and check both engines each round")
    profiles = p.add_mutually_exclusive_group()
    profiles.add_argument("--full-execution-only", action="store_true",
                          help="time full records and finalization without witness retention or encoding")
    profiles.add_argument("--full-receipts", action="store_true",
                   help="time native records, hydrated witness, retention and PVEXCAP1 encoding on both arms")
    p.add_argument("--owned-receipts", action="store_true", help="move native records on both capture arms")
    p.add_argument("--check-migration", action="store_true",
                   help="also compare a separate V1 fee-token parent on the first block")
    args = p.parse_args()
    if args.connected and args.capture_dir:
        p.error("--connected cannot record SNOS captures")
    if args.stream_classes and args.record_input:
        p.error("--stream-classes cannot record input")
    if args.owned_receipts and not args.full_receipts:
        p.error("--owned-receipts requires --full-receipts")
    if args.full_execution_only and args.capture_dir:
        p.error("--full-execution-only excludes capture")
    if (args.full_receipts or args.full_execution_only) and (
            not args.pair or args.workers != args.rust_workers or
            (args.workers > 1 and not args.audit_reads)):
        p.error("full receipts need --pair and matched workers, plus --audit-reads if parallel")
    if args.record_input and not args.capture_dir:
        p.error("--record-input requires --capture-dir")
    if args.capture_dir and (not args.pair or args.rounds != 1 or
                             (args.rust_workers > 1 and not args.audit_reads)):
        p.error("--capture-dir requires --pair, one round and serial Rust or --audit-reads")
    if args.audit_reads and args.rust_workers <= 1:
        p.error("--audit-reads requires parallel Rust execution")
    if args.rust_workers != 1 and not args.pair:
        p.error("--rust-workers requires --pair")
    if args.check_migration and not args.pair:
        p.error("--check-migration requires --pair")
    check(1 <= args.rounds <= 1000, "rounds")
    table = native.new_table()
    check(table, "Pedersen table")
    try:
        print(json.dumps(replay(args, table), indent=2))
    finally:
        native.free_table(table)


if __name__ == "__main__":
    main()
