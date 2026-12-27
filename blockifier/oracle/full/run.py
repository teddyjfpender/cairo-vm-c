"""Compare sequential full candidates and gate timing output on exact trace parity."""
import argparse
import ctypes as c
import hashlib
import json
import os
from pathlib import Path
import platform
import shlex
from statistics import median
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SECTIONS = ("diff", "compressed", "os_reads")
WEIGHTS = ("l1_gas", "message_segment_length", "n_events", "state_diff_size",
           "sierra_gas", "n_txs", "proving_gas", "receipt_l2_gas")


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def build(out):
    cc = shlex.split(os.getenv("CC", "cc"))
    flags = shlex.split(os.getenv("CFLAGS", "-O3"))
    subprocess.run([*cc, *flags, "-std=c89", "-pedantic-errors", "-Wall", "-Wextra",
                    "-Werror", "-UNDEBUG", "-Iinclude", "-Iblockifier", "-shared", "-fPIC",
                    HERE / "driver.c", "build/libblockifier.a", "build/libcvm.a",
                    "-lcrypto", "-o", out], cwd=ROOT, check=True)


def child(driver, account, token, count, rounds, *metadata):
    sys.path.insert(0, str(ROOT / "tests"))
    from metered import Ptr, Word, create, destroy, image, release

    costs = [int(x) for x in metadata]
    if len(costs) != 6 or any(Word(x).value != x for x in costs):
        raise ValueError("invalid class metadata")
    lib = c.CDLL(driver)
    run = lib.bf_full
    run.argtypes = [Ptr, Ptr, Ptr, c.POINTER(Word), Word, Word]
    run.restype = c.c_int
    engine = Ptr()
    if create(1, 1, c.byref(engine)):
        raise RuntimeError("engine allocation")
    images = []
    try:
        for path in (account, token):
            images.append(image(engine, json.loads(Path(path).read_bytes())))
        return run(engine, *images, (Word * 6)(*costs), int(count), int(rounds))
    finally:
        for cls in images:
            release(cls)
        destroy(engine)


def sample(command, count, rounds):
    rows = subprocess.check_output(command, cwd=ROOT, text=True).splitlines()
    classes, times, receipts = [], [], []
    leaves = {key: {} for key in SECTIONS}
    weights = None
    for row in rows:
        if row.startswith("{"):
            record = json.loads(row)
            i = len(receipts)
            if record["tx"] != i or record["reverted"] is not (i % 4 == 3):
                raise ValueError(f"invalid receipt at {i}")
            record["hash"] = hex(int(record["hash"], 16))
            receipts.append(record)
            continue
        tag, *fields = row.split()
        values = tuple(int(x, 0) for x in fields)
        if tag == "leaf":
            section, space, address, key, value = values
            if section not in range(3) or space not in range(4):
                raise ValueError(f"invalid leaf {row}")
            target = leaves[SECTIONS[section]]
            index = f"{space}/{address:#x}/{key:#x}"
            if index in target:
                raise ValueError(f"duplicate leaf {row}")
            target[index] = hex(value)
        elif tag == "weight" and weights is None:
            weights = dict(zip(WEIGHTS, values, strict=True))
        elif tag == "ns" and len(values) == 1 and values[0] > 0:
            times.append(values[0])
        elif tag == "class" and len(values) == 4:
            classes.append(values)
        else:
            raise ValueError(f"unexpected record {row}")
    if (len(receipts) != count or len(times) != rounds or not all(leaves.values())
            or not weights or weights["n_txs"] != count):
        raise ValueError(f"incomplete output from {command[0]}")
    return {"receipts": receipts, "weights": weights, **leaves}, classes, times


def verify(expected, actual, label):
    for i, (a, b) in enumerate(zip(expected["receipts"], actual["receipts"], strict=True)):
        if a != b:
            raise ValueError(f"{label} receipt {i} mismatch. Expected {a}, got {b}")
    for section in ("weights", *SECTIONS):
        a, b = expected[section], actual[section]
        for key in sorted(a.keys() | b.keys()):
            if a.get(key) != b.get(key):
                raise ValueError(f"{label} {section} {key} mismatch. "
                                 f"Expected {a.get(key)}, got {b.get(key)}")


def class_metadata(args):
    if not args.check_class_cost:
        return None
    sys.path.insert(0, str(HERE.parent))
    from class_cost import class_cost

    return [(key, *class_cost(json.loads(path.read_bytes())))
            for key, path in ((0x1111, args.account), (0x2222, args.token))]


def compare(args, driver, count, classes):
    samples = {"rust": [], "c": []}
    common = [args.account, args.token, str(count), str(args.rounds)]
    expected = None
    for batch in range(args.batches):
        for label in (["c", "rust"] if batch % 2 else ["rust", "c"]):
            if label == "rust":
                command = [args.oracle, *common]
            else:
                metadata = [str(x) for entry in classes for x in entry[1:]]
                command = [sys.executable, "-B", HERE / "run.py", "--child",
                           driver, *common, *metadata]
            trace, costs, times = sample(command, count, args.rounds)
            if classes is None:
                if [entry[0] for entry in costs] != [0x1111, 0x2222]:
                    raise ValueError("missing class metadata")
                classes = costs
            if costs != (classes if label == "rust" else []):
                raise ValueError(f"{label} class metadata mismatch. Expected {classes}, got {costs}")
            if expected is None:
                expected = trace
            verify(expected, trace, label)
            samples[label].extend(times)
    medians = {k: median(v) for k, v in samples.items()}
    encoded = json.dumps(expected, sort_keys=True, separators=(",", ":")).encode()
    return {"count": count, "paid_reverts": count // 4,
            "leaves": {key: len(expected[key]) for key in SECTIONS},
            "weights": expected["weights"], "trace_sha256": hashlib.sha256(encoded).hexdigest(),
            "samples_ns": samples, "median_ns": medians, "speedup": medians["rust"] / medians["c"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ("oracle", "account", "token"):
        parser.add_argument(field, type=lambda x: Path(x).resolve(strict=True))
    parser.add_argument("--counts", nargs="+", type=int, default=[1, 128, 600])
    parser.add_argument("--batches", type=int, default=2)
    parser.add_argument("--rounds", type=int, default=5)
    parser.add_argument("--cpu", type=int, help="pin both engines to one logical CPU on Linux")
    parser.add_argument("--undeployed", action="store_true",
                        help="target an undeployed contract on every fourth Invoke")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--check-class-cost", action="store_true", default=True,
                       help="verify the C class resource estimator against Rust (default)")
    group.add_argument("--use-rust-costs", action="store_false", dest="check_class_cost",
                       help="supply static CASM hash costs from the Rust resolver")
    args = parser.parse_args()
    if not (1 <= args.rounds <= 10000 and args.batches >= 1
            and all(1 <= n <= 600 for n in args.counts)):
        parser.error("invalid batch, round or transaction count")
    if args.cpu is not None:
        os.sched_setaffinity(0, {args.cpu})
    os.environ.pop("BF_TEST_UNDEPLOYED", None)
    if args.undeployed:
        os.environ["BF_TEST_UNDEPLOYED"] = "1"
    classes = class_metadata(args)
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as tmp:
        driver = Path(tmp) / "full.so"
        build(driver)
        print(json.dumps({
            "host": platform.machine(), "cpu": args.cpu, "rounds": args.rounds,
            "batches": args.batches, "account_sha256": digest(args.account),
            "token_sha256": digest(args.token), "oracle_sha256": digest(args.oracle),
            "driver_sha256": digest(driver),
            "c_sha256": digest(ROOT / "build/libblockifier.a"),
            "vm_sha256": digest(ROOT / "build/libcvm.a"),
            "checked_class_cost": args.check_class_cost,
            "undeployed": args.undeployed,
            "cases": [compare(args, driver, n, classes) for n in args.counts],
        }, indent=2))


if __name__ == "__main__":
    if sys.argv[1:2] == ["--child"]:
        raise SystemExit(child(*sys.argv[2:]))
    main()
