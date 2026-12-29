"""Verify the Blood-only mainnet worker against RPC data, including reverts.

This diagnostic intentionally does not produce a benchmark. A failed block
does not prevent checking subsequent independent parent snapshots. Use
window_compare.py to require the authenticated tree and all three stacks.
"""
import argparse
from collections import Counter
from contextlib import contextmanager
from itertools import islice
import json
from pathlib import Path
import subprocess
import tempfile

from prepare import HEIGHTS, PRIME, ROOT, load, same, unique
from paired_mainnet import window
import window_counters as counters
from window_prepare import ISOLATED_MAGIC, MAGIC, select, selection, snapshots, write_batches

COUNTERS = ("steps", "ec_op", "holes", "syscalls")
FAILED = hex(int.from_bytes(b"ENTRYPOINT_FAILED", "big"))


def felt(word):
    n = int(word, 16)
    if hex(n) != word or not 0 <= n < PRIME:
        raise ValueError("noncanonical result felt")
    return n


def panic_word(word):
    # The pinned transactions use Cairo short strings and scalar values.
    n = felt(word)
    data = n.to_bytes((n.bit_length() + 7) // 8, "big").rstrip(b"\0")
    if all(32 <= c < 127 or c in b"\t\n\f\r" for c in data):
        return f"{word} ('{data.decode('ascii')}')"
    return word


BYTE_ARRAY = "0x46a6158a16a947e5916b2a2ca68501a45e93d7110e81aa2d6438b1c57c879a3"


def panic_items(words):
    """Render complete Cairo ByteArrays and preserve malformed words as scalars."""
    i = 0
    while i < len(words):
        if words[i] == BYTE_ARRAY and i + 4 <= len(words):
            count = felt(words[i + 1])
            end = i + 4 + count
            if end <= len(words):
                pending = felt(words[end - 1])
                if pending <= 31:
                    try:
                        raw = b"".join(felt(w).to_bytes(31, "big") for w in words[i + 2:end - 2])
                        raw += felt(words[end - 2]).to_bytes(pending, "big")
                    except OverflowError:
                        pass
                    else:
                        text = "".join(chr(c) if 32 <= c < 127 or c in b"\t\n\f\r"
                                       else r"\0" if c == 0 else f"\\x{c:02x}" for c in raw)
                        yield '"' + text + '"'
                        i = end
                        continue
        yield panic_word(words[i])
        i += 1


def location(frame):
    a, h, s, _ = frame
    return (f" (contract address: {felt(a):#066x}, class hash: {felt(h):#066x}, "
            f"selector: {felt(s):#066x}):\n")


def panic(frames):
    """Render the observed failure chain, following examples/revert_text.c."""
    if not frames:
        raise ValueError("missing failure stack")
    # A parent can handle or replace an inner panic. Validate even
    # those inner frames omitted from the user-visible reason.
    for address, class_hash, selector, data in frames:
        for word in (address, class_hash, selector, *data):
            felt(word)
    root = frames[0]
    text = ("Transaction execution has failed:\n0: Error in the called contract" +
            location(root) + "Execution failed. Failure reason:\n")
    for i, frame in enumerate(frames):
        words = frame[3]
        if not words or words[-1] != FAILED:
            text += "".join("Error in contract" + location(f) for f in frames[:i + 1])
            break
        if i + 1 == len(frames) or words[:-1] != frames[i + 1][3]:
            # No matching child. Retain the outer panic data in full.
            words = root[3]
            break
    items = list(panic_items(words))
    reason = items[0] if len(items) == 1 else "(" + ", ".join(items) + ")"
    return text + reason + ".\n"


def collect(call, calls, events, messages):
    same(call["is_reverted"], False, "returned call")
    for message in call["messages"]:
        messages.append((message["order"], [call["contract_address"], message["to_address"], message["payload"]]))
    calls.append([call["contract_address"], call["entry_point_selector"], call["result"]])
    for event in call["events"]:
        events.append((event["order"], [call["contract_address"], event["keys"], event["data"]]))
    for child in call["calls"]:
        collect(child, calls, events, messages)


def expected(record, index, delayed=None):
    block = record["block"]
    height = block["block_number"]
    item = block["transactions"][index]
    tx, receipt = item["transaction"], item["receipt"]
    trace = record["traces"][index]
    root = trace["trace_root"]
    tx_hash = receipt["transaction_hash"]
    same(tx_hash, record["hashes"]["transactions"][index], "block transaction hash")
    same(tx_hash, trace["transaction_hash"], "trace transaction hash")
    same((root["type"], receipt["type"]), ("INVOKE", "INVOKE"), "transaction type")
    same(receipt["finality_status"], block["status"], "finality")
    resources = receipt["execution_resources"]
    same(resources, root["execution_resources"], "trace resources")
    l1 = resources["l1_gas"]
    l2, data = resources["l2_gas"], resources["l1_data_gas"]
    fee = (l1 * int(block["l1_gas_price"]["price_in_fri"], 16)
           + l2 * (int(block["l2_gas_price"]["price_in_fri"], 16) + int(tx["tip"], 16))
           + data * int(block["l1_data_gas_price"]["price_in_fri"], 16))
    same(receipt["actual_fee"], {"unit": "FRI", "amount": hex(fee)}, "fee")
    reverted = "revert_reason" in receipt
    same(receipt["execution_status"], "REVERTED" if reverted else "SUCCEEDED", "status")
    calls, events, messages = [], [], []
    for phase in ("validate", "execute", "fee_transfer"):
        invocation = root[phase + "_invocation"]
        if reverted and phase == "execute":
            same(invocation["revert_reason"], receipt["revert_reason"], "failure text")
            continue
        ordered = []
        sent = []
        collect(invocation, calls, ordered, sent)
        for i, (order, message) in enumerate(sorted(sent)):
            same(order, i, phase + " message index")
            messages.append(message)
        for i, (order, event) in enumerate(sorted(ordered)):
            same(order, i, phase + " event index")
            events.append(event)
    same(messages, [[m["from_address"], m["to_address"], m["payload"]] for m in receipt["messages_sent"]],
         "ordered messages")
    same(events, [[e["from_address"], e["keys"], e["data"]] for e in receipt["events"]],
         "ordered events")
    if reverted:
        calls = []  # The worker reports the failure stack instead of results on rollback.
    nonce = int(tx["nonce"], 16) + 1
    changes = window.normalized(root["state_diff"])
    same(changes.pop(("N", tx["sender_address"], "0x0")), hex(nonce), "nonce")
    writes, deployed = [], []
    for (kind, addr, key), value in changes.items():
        if kind == "H":
            deployed.append([addr, value])
        else:
            same(kind, "S", "storage change")
            writes.append([addr, key, value])
    if delayed is not None:
        writes.append(["0x1", hex(height - 10), delayed])
    return dict(**(dict(messages=messages, l1=l1) if messages or l1 else {}),
                height=height, hash=tx_hash, nonce=nonce, fee=fee, l2=l2, data=data,
                reverted=reverted, events=events, calls=calls, writes=sorted(writes),
                deployed=sorted(deployed), reason=receipt.get("revert_reason"))


def verify(row, want, *, last=False):
    names = (set(want) - {"reason"}) | {"failure", *COUNTERS}
    if last or "aliases" in row:
        names.add("aliases")
    same(set(row), names, "transaction fields")
    if not last:
        same(row.get("aliases", []), [], "aliases before block finalization")
    for key in COUNTERS:
        if type(row[key]) is not int or row[key] < 0:
            raise ValueError("invalid counter " + key)
    if row["reverted"]:
        reason = panic(row["failure"])
    else:
        same(row["failure"], [], "unexpected failure stack")
        reason = None
    actual = dict(row, writes=sorted(row["writes"]), deployed=sorted(row["deployed"]), reason=reason)
    errors = []
    for key, value in want.items():
        if json.dumps(actual[key]) != json.dumps(value):
            errors.append(f"{key}={str(actual[key])[:150]} expected {str(value)[:150]}")
    if errors:
        raise ValueError(" / ".join(errors))


def history_of(archive):
    history = {int(k): v for k, v in archive["history.json"]["hashes"].items()}
    history.update({h: archive[f"{h}.json"]["block"]["block_hash"] for h in HEIGHTS})
    return history


@contextmanager
def worker(binary, image, rounds, mode, workers=1):
    command = [binary, "window-sync", image, str(rounds), mode]
    if workers > 1:
        command.append(str(workers))
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        def run(index, size):
            proc.stdin.write(bytes([index]))
            proc.stdin.flush()
            rows = []
            for i in range(size):
                line = proc.stdout.readline()
                if not line:
                    raise ValueError(f"worker ended at batch {index}, transaction {i}")
                row = json.loads(line, object_pairs_hook=unique)
                if "fault" in row:
                    same(row["tx"], i, "failing index")
                    return rows, [], row
                rows.append(row)
            samples = [int(proc.stdout.readline()) for _ in range(rounds)]
            if min(samples) <= 0:
                raise ValueError("invalid timing")
            return rows, samples, None
        try:
            yield run
            proc.stdin.close()
            same(proc.stdout.read(), b"", "unexpected worker output")
            same(proc.wait(), 0, "worker exit")
        finally:
            if proc.poll() is None:
                proc.kill()


def parent_state(archive, anchor):
    data = {(kind, a, k): v for kind, a, k, v in anchor["reads"]}
    for key, value in archive["aliases.json"]["aliases"].items():
        data["S", "0x2", key] = value
    data["S", "0x2", "0x0"] = archive["history.json"]["alias_counter"]
    return data


def allocate(diff, parent):
    # Aliases live at system address 2. Their order is determined by the
    # net block changes only, excluding the delayed hash at address 1.
    aliases = {int(k, 16): int(v, 16) for (kind, a, k), v in parent.items()
               if kind == "S" and a == "0x2" and k != "0x0"}
    counter = int(parent["S", "0x2", "0x0"], 16)
    changes = dict(storage={}, nonces={}, deployed={})
    for kind, address, key, value in diff:
        if int(address, 16) < 16:
            continue
        if kind == "S":
            changes["storage"][int(address, 16), int(key, 16)] = int(value, 16)
        else:
            changes["nonces" if kind == "N" else "deployed"][address] = value
    edits, _ = window.window_roots.allocate([changes], aliases, counter)
    return [["S", hex(a), hex(k), hex(v)] for (a, k), v in edits.items()]


def candidate(height, rows, transactions, parent):
    receipts, changes = [], {}
    for row, item in zip(rows, transactions, strict=True):
        receipt = dict(
            transaction_hash=row["hash"], execution_status="REVERTED" if row["reverted"] else "SUCCEEDED",
            messages_sent=[dict(from_address=a, to_address=b, payload=v) for a, b, v in row.get("messages", [])],
            execution_resources=dict(l1_gas=row.get("l1", 0), l2_gas=row["l2"], l1_data_gas=row["data"]),
            actual_fee=dict(unit="FRI", amount=hex(row["fee"])),
            events=[dict(from_address=a, keys=k, data=v) for a, k, v in row["events"]])
        if row["reverted"]:
            receipt["revert_reason"] = panic(row["failure"])
        receipts.append(receipt)
        changes["N", item["transaction"]["sender_address"], "0x0"] = hex(row["nonce"])
        for address, key, value in row["writes"]:
            changes["S", address, key] = value
        for address, value in row["deployed"]:
            changes["H", address, "0x0"] = value
    diff = [[*key, value] for key, value in changes.items() if parent.get(key) != value]
    aliases = allocate(diff, parent)
    observed = [["S", "0x2", key, value] for key, value in rows[-1]["aliases"]]
    same(sorted(observed), sorted(aliases), f"alias allocation at {height}")
    diff.extend(observed)
    return dict(number=height, receipts=receipts, diff=diff)


def jobs(args, image, archive, anchor, heights):
    # Limit each image to 100 snapshots to bound temporary memory use
    # even when isolating each transaction at a busy height.
    if args.all_isolated:
        indices = [(h, i) for h in heights
                   for i in range(archive[f"{h}.json"]["block"]["transaction_count"])]
        mode = "all"
    else:
        indices = [(h, args.tx) for h in heights]
        mode = args.tx
    stream = snapshots(archive, anchor, heights, mode)
    for start in range(0, len(indices), 100):
        targets = indices[start:start + 100]
        if not args.image:
            batch = list(islice(stream, len(targets)))
            same([h for h, _ in batch], [h for h, _ in targets], "snapshot heights")
            write_batches(image, anchor, batch, args.all_isolated or args.tx is not None)
        with worker(args.blood, image, 1, args.mode) as run:
            for index, (h, tx) in enumerate(targets):
                n = archive[f"{h}.json"]["block"]["transaction_count"] if tx is None else 1
                rows, _, fault = run(index, n)
                yield h, tx, n, rows, fault


def check(args, heights, image):
    path = args.oracle / "fixtures"
    archive, anchor = load(path, "modern"), load(path, "execution")
    history = history_of(archive)
    native = args.tx is None and not args.all_isolated
    if args.image:
        with image.open() as stream:
            magic = int(stream.readline(), 16)
        same(magic, MAGIC if native else ISOLATED_MAGIC, "full block / isolated image mode")
    measured = counters.fixture()
    traces = counters.transactions(args.c_log, archive)
    parent = parent_state(archive, anchor)
    last = HEIGHTS.start
    errors, counts = [], Counter()
    success = verified = attempted = total = batches = 0
    for h, tx, size, rows, fault in jobs(args, image, archive, anchor, heights):
        record = archive[f"{h}.json"]
        first = tx or 0
        total += size
        batches += 1
        attempted += len(rows) + int(fault is not None)
        before = len(errors)
        for i, row in enumerate(rows):
            want = expected(record, first + i, history[h - 10] if i == 0 else None)
            try:
                verify(row, want, last=native and i + 1 == size)
                counters.check_transaction(row, traces, h, first + i)
            except ValueError as e:
                errors.append(dict(height=h, tx=first + i, difference=str(e)))
                counts["diff " + str(e).split("=", 1)[0][:30]] += 1
            else:
                verified += 1
        if fault is not None:
            errors.append(dict(fault, height=h, tx=first + fault["tx"]))
            counts[f"fault {fault['fault']}"] += 1
        if len(errors) != before:
            continue
        if tx is None:
            while last < h:
                parent.update(window.normalized(archive[f"{last}.json"]["update"]["state_diff"]))
                last += 1
            try:
                output = candidate(h, rows, record["block"]["transactions"], parent)
                net = {(k, a, key): val for k, a, key, val in output["diff"]}
                same(net, window.normalized(record["update"]["state_diff"]), f"block {h} net changes")
                counters.check(rows, measured, h)
            except ValueError as e:
                errors.append(dict(height=h, difference=str(e)))
                counts["block diff or counters"] += 1
                continue
        success += 1
    mode = "all" if args.all_isolated else args.tx
    print(f"{success}/{batches} {'snapshots' if mode is not None else 'blocks'}, "
          f"{verified}/{total} transactions verified, {attempted} attempted, {total - attempted} skipped")
    if errors:
        print(", ".join(f"{k}: {v}" for k, v in counts.most_common()))
        if args.details:
            for er in errors:
                print(json.dumps(er, separators=(",", ":")))
    if args.json:
        report = dict(mode=args.mode, heights=heights, isolated=mode, complete=success, aliases=native,
                      transactions=total, attempted=attempted, verified=verified, errors=errors)
        args.json.write_text(json.dumps(report, indent=2) + "\n")
    return int(bool(errors))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("oracle", type=Path, help="root containing fixtures/")
    p.add_argument("--blood", type=Path, default=ROOT / "build/blood-vm")
    p.add_argument("--mode", choices=("fast", "ref"), default="fast")
    p.add_argument("--image", type=Path, help="reuse prebuilt input for the exact selected heights")
    p.add_argument("--details", action="store_true")
    p.add_argument("--json", type=Path)
    p.add_argument("--c-log", type=Path, help="cross-check the persisted work against a C diagnostic log")
    p.add_argument("--all-isolated", action="store_true", help="test each transaction independently")
    selection(p)
    args = p.parse_args()
    if args.all_isolated and (args.tx is not None or args.image):
        p.error("--all-isolated builds all selected parent snapshots and takes no --tx or --image")
    with tempfile.TemporaryDirectory() as tmp:
        raise SystemExit(check(args, select(args), args.image or Path(tmp) / "window.words"))
