"""Check a continuous Blood chain from one authenticated mainnet parent.

    python3 -B blood/stack/modern/chain_check.py ../pvdata --image build/chain.words

Requires the paired oracle's native library and its fees helper for compiled
class hashing. Execution itself runs only the Blood worker. No intermediate
RPC state update feeds the worker, its parent map or the Patricia updater.
"""
import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory, TemporaryFile
from types import SimpleNamespace

from prepare import DIGESTS, HEIGHTS, ROOT, load, same, unique
from paired_mainnet import window
from window_check import candidate, expected, parent_state, verify
from window_prepare import block_words, envelope
import window_counters as counters
import chain

MODES = ("ref", "fast")


def canonical_image(path, archive, anchor, directory):
    # Bind the actual worker input to the same authenticated openings, classes
    # and transaction envelopes used in the independent commitment check.
    rebuilt = directory / "rebuilt.words"
    chain.write_image(chain.inputs(archive, anchor), rebuilt)
    content = path.read_bytes()
    if content != rebuilt.read_bytes():
        raise ValueError("chain image does not match the pinned mainnet inputs")
    return content, rebuilt


def authenticate(path, archive, anchor, fees, table):
    context = SimpleNamespace(table=table, anchor=anchor, modern=archive)
    tree = window.patricia.Roots(path, context).tree
    # Match the paired C/Rust worker's independent compiled V2 class checks.
    classes = anchor["classes"]
    with TemporaryFile("w+") as output:
        with subprocess.Popen([fees, "--class-hash"], stdin=subprocess.PIPE,
                              stdout=output, text=True) as proc:
            with proc.stdin as stream:
                for row in classes.values():
                    stream.write(json.dumps(row["class"]) + "\n")
        same(proc.returncode, 0, "compiled class hash computation")
        output.seek(0)
        tree.check_classes(dict(zip(classes, output.read().splitlines(), strict=True)))
    # All delayed-hash destinations must also open in the authenticated parent.
    tree.check_reads([("S", "0x1", hex(h - 10), "0x0") for h in HEIGHTS])
    return tree


def execute(binary, path, mode, workers=1):
    result = subprocess.run([binary, "chain", path, mode, str(workers)], capture_output=True)
    if result.returncode:
        raise ValueError(f"{mode} worker exited {result.returncode} after {len(result.stdout)} output bytes")
    lines = result.stdout.splitlines()
    same(len(lines), len(HEIGHTS), f"{mode} output heights")
    return [json.loads(line, object_pairs_hook=unique) for line in lines]


def validate(archive, anchor, tree, outputs, log):
    measured = counters.fixture()
    parent = parent_state(archive, anchor)
    history = {int(h): v for h, v in archive["history.json"]["hashes"].items()}
    total = Counter()
    all_rows = []
    for height, rows in zip(HEIGHTS, outputs, strict=True):
        record = archive[f"{height}.json"]
        block = record["block"]
        same(block["parent_hash"], history[height - 1], f"parent at {height}")
        same(block["block_hash"], record["update"]["block_hash"], f"block hash at {height}")
        same(type(rows), list, "per-height transaction array")
        same(len(rows), block["transaction_count"], f"receipt count at {height}")
        for i, row in enumerate(rows):
            try:
                want = expected(record, i, history[height - 10] if i == 0 else None)
                verify(row, want, last=i + 1 == len(rows))
                counters.check_transaction(row, log, height, i)
            except ValueError as exc:
                raise ValueError(f"block {height}, transaction {i}: {exc}") from exc
        counters.check(rows, measured, height)
        response = candidate(height, rows, block["transactions"], parent)
        total.update(window.compare(height, record, response, tree))
        # Advance exclusively from observed Blood effects, after all checks.
        parent.update(((kind, addr, key), v) for kind, addr, key, v in response["diff"])
        history[height] = block["block_hash"]
        all_rows.extend(rows)
    same((len(all_rows), total["SUCCEEDED"], total["REVERTED"], total["events"]),
         (374, 279, 95, 1525), "verified window")
    return dict(blocks=len(HEIGHTS), transactions=len(all_rows), succeeded=total["SUCCEEDED"],
                reverted=total["REVERTED"], events=total["events"], classes=len(anchor["classes"]),
                deployed=sum(len(row["deployed"]) for row in all_rows),
                alias_updates=sum(len(row.get("aliases", [])) for row in all_rows),
                parent_root=anchor["root"], root=hex(tree.root()), **counters.total(all_rows),
                outputs_sha256=sha256(json.dumps(all_rows, sort_keys=True).encode()).hexdigest())


def encoded(words):
    return b"".join(f"{n:#x}\n".encode() for n in words)


def mutations(image, archive, anchor):
    # Mutate the actual wire after image preparation, so invalid envelopes
    # still reach the native reader and admission checks.
    first = archive[f"{HEIGHTS.start}.json"]["block"]["transactions"][0]["transaction"]
    nonces = {int(a, 16): int(v, 16) for kind, a, _, v in anchor["reads"] if kind == "N"}

    def nonce_table():
        return encoded([len(nonces)] + [x for pair in sorted(nonces.items()) for x in pair])

    original = nonce_table()
    same(image.count(original), 1, "initial nonce table")
    nonces[int(first["sender_address"], 16)] += 1
    yield "initial-nonce", image.replace(original, nonce_table())

    # Height two must consume the state of height one. Neither a new
    # binding nor a storage seed may appear in the next envelope.
    second = archive[f"{HEIGHTS[1]}.json"]["block"]
    item, = second["transactions"]
    tx = item["transaction"]
    nonce = {tx["sender_address"]: tx["nonce"]}
    delayed = archive["history.json"]["hashes"][str(HEIGHTS[1] - 10)]

    def body(header, bindings, slots):
        return encoded(block_words(header, [tx], (bindings, nonce, slots), delayed))

    original = body(second, {}, {})
    same(image.count(original), 1, "second block envelope")
    addr, cls = next((a, v) for k, a, _, v in anchor["reads"] if k == "H" and v != "0x0")
    slots = {("0x2", "0x0"): archive["history.json"]["alias_counter"]}
    yield "binding-injection", image.replace(original, body(second, {addr: cls}, {}))
    yield "storage-injection", image.replace(original, body(second, {}, slots))
    duplicate = dict(second, block_number=HEIGHTS[0])
    yield "repeated-height", image.replace(original, body(duplicate, {}, {}))

    height = HEIGHTS[-1]
    block = archive[f"{height}.json"]["block"]
    last = block["transactions"][-1]["transaction"]
    history = archive[f"{height - 10}.json"]["block"]["block_hash"]

    def tail(tx):
        return encoded(envelope(block, tx, tx["nonce"], {}, history))

    original = tail(last)
    if not image.endswith(original):
        raise ValueError("missing final transaction envelope")
    prefix = image[:-len(original)]
    # Corrupt both nonce copies. They agree with one another but must
    # disagree with the state carried through the preceding transactions.
    yield "last-nonce", prefix + tail(dict(last, nonce=hex(int(last["nonce"], 16) + 1)))
    signature = last["signature"].copy()
    signature[0] = hex(int(signature[0], 16) ^ 1)
    yield "last-signature", prefix + tail(dict(last, signature=signature))
    yield "trailing-word", image + b"0x0\n"


def reject_mutations(binary, image, archive, anchor, directory, widths):
    rejected = []
    path = directory / "mutated.words"
    for name, data in mutations(image, archive, anchor):
        path.write_bytes(data)
        for mode, width in [("ref", 1), *(("fast", n) for n in widths)]:
            result = subprocess.run([binary, "chain", path, mode, str(width)], capture_output=True)
            # Require the worker's bad-input exit. Signals and panics fail.
            same(result.returncode, 2, f"{name} {mode} exit")
            same(len(result.stdout), 0, f"{name} {mode} partial output bytes")
        rejected.append(name)
    return rejected


def check(args, directory):
    path = args.oracle / "fixtures"
    archive, anchor = load(path, "modern"), load(path, "execution")
    image, private = canonical_image(args.image, archive, anchor, directory)
    fees = args.fees or args.oracle / "target/release/fees"
    log = counters.transactions(args.c_log, archive)
    table = window.native.new_table()
    window.check(table, "Pedersen table")
    try:
        tree = authenticate(path, archive, anchor, fees, table)
        reference = execute(args.blood, private, "ref")
        widths = sorted({1, *args.workers})
        fast = execute(args.blood, private, "fast")
        for width in widths[1:]:
            concurrent = execute(args.blood, private, "fast", width)
            if json.dumps(concurrent) != json.dumps(fast):
                raise ValueError(f"ordered execution disagrees at width {width}")
        # Compare typed JSON including intermediate results and work
        # counters before applying the common effects to the verified tree.
        for h, x, y in zip(HEIGHTS, reference, fast, strict=True):
            if json.dumps(x, sort_keys=True) != json.dumps(y, sort_keys=True):
                raise ValueError(f"Blood modes disagree at {h}")
        report = validate(archive, anchor, tree, fast, log)
    finally:
        window.native.free_table(table)
    rejected = reject_mutations(args.blood, image, archive, anchor, directory, widths)
    report.update(modes=MODES, fast_workers=widths, rejected_in_both=rejected,
                  archive_sha256=dict(DIGESTS, openings=window.window_roots.OPENINGS),
                  image_sha256=sha256(image).hexdigest(), per_transaction_counters=True)
    return report


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("oracle", type=Path, help="root containing fixtures/")
    p.add_argument("--image", required=True, type=Path, help="existing complete chain.py image")
    p.add_argument("--blood", type=Path, default=ROOT / "build/blood-vm")
    p.add_argument("--fees", type=Path, help="Perseverance fees binary, default ORACLE/target/release/fees")
    p.add_argument("--c-log", type=Path, help="cross-check the persisted work against a C diagnostic log")
    p.add_argument("--workers", type=int, choices=range(1, 9), nargs="+", default=[1, 4],
                   help="also require these fast worker counts to agree and reject corrupt tails")
    p.add_argument("--json", type=Path)
    args = p.parse_args()
    with TemporaryDirectory() as tmp:
        report = check(args, Path(tmp))
    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + "\n")
    print(f"ref and fast verified {report['blocks']} blocks, {report['transactions']} transactions, "
          f"{report['reverted']} reverts, {report['events']} events")
    print(f"{len(report['rejected_in_both'])} invalid batches rejected without output in each mode")
    print("final root", report["root"])
