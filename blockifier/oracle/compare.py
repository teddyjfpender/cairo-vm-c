"""Compare complete Invoke batches before reporting process-local timings."""
import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import platform
from statistics import median
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def sample(command, count, rounds, signed):
    output = subprocess.run(command, cwd=ROOT, check=True, stdout=subprocess.PIPE)
    records = [json.loads(line) for line in output.stdout.splitlines()]
    if len(records) != count + 1 + rounds:
        raise ValueError(f"wrong record count from {command[0]}")
    for i, record in enumerate(records[:count]):
        reverted = i == 2 if signed else i % 4 == 3
        if record["tx"] != i or record["reverted"] is not reverted:
            raise ValueError(f"unexpected disposition at {i}")
        record["hash"] = hex(int(record["hash"], 16))
    if records[count]["nonce"] != count:
        raise ValueError("wrong final nonce")
    times = []
    for i, record in enumerate(records[count + 1:], start=1):
        if record["round"] != i or record["ns"] <= 0:
            raise ValueError("invalid measurement")
        times.append(record["ns"])
    return records[:count + 1], times


def compare(args, count):
    samples = {"c": [], "rust": []}
    programs = {"c": [sys.executable, "-B", ROOT / "blockifier/oracle/run.py"],
                "rust": [args.oracle]}
    if args.signed:
        folder = ROOT / "blockifier/signed"
        programs = {"c": [sys.executable, "-B", folder / "run.py", "--built",
                          "--json", "--rounds", str(args.rounds)],
                    "rust": [args.oracle, "--signed", args.account, args.token,
                             folder / "vectors.h", str(args.rounds)]}
    else:
        for command in programs.values():
            command.extend([args.account, args.token, str(count), str(args.rounds)])
    expected = None
    for batch in range(args.batches):
        for label in (["rust", "c"] if batch % 2 else ["c", "rust"]):
            trace, times = sample(programs[label], count, args.rounds, args.signed)
            if expected is None:
                expected = trace
            for i, (actual, wanted) in enumerate(zip(trace, expected, strict=True)):
                if actual != wanted:
                    raise ValueError(f"{label} mismatch at {i}: {actual} vs {wanted}")
            samples[label].extend(times)
    summary = {k: median(v) for k, v in samples.items()}
    encoded = json.dumps(expected, sort_keys=True, separators=(",", ":")).encode()
    return {"count": count, "paid_reverts": 1 if args.signed else count // 4, "state": expected[-1],
            "trace_sha256": hashlib.sha256(encoded).hexdigest(),
            "samples_ns": samples, "median_ns": summary,
            "speedup": summary["rust"] / summary["c"]}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("oracle", type=lambda x: Path(x).resolve(strict=True))
    p.add_argument("--undeployed", action="store_true",
                   help="target an undeployed contract in every fourth Invoke")
    p.add_argument("--signed", action="store_true", help="use the bundled signed trace")
    for field in ("account", "token"):
        p.add_argument(field, nargs="?", type=lambda x: Path(x).resolve(strict=True))
    p.add_argument("--counts", nargs="+", type=int, default=[1, 32, 128])
    p.add_argument("--rounds", type=int, default=5)
    p.add_argument("--batches", type=int, default=2)
    p.add_argument("--cpu", type=int, help="pin both programs to one logical CPU (Linux)")
    args = p.parse_args()
    if not (1 <= args.rounds <= 10000 and args.batches >= 1
            and all(1 <= n <= 100000 for n in args.counts)):
        p.error("invalid batch or round count")
    os.environ.pop("BF_TEST_UNDEPLOYED", None)
    if args.undeployed:
        if args.signed:
            p.error("the undeployed case requires the dummy account")
        os.environ["BF_TEST_UNDEPLOYED"] = "1"
    if args.cpu is not None:
        os.sched_setaffinity(0, {args.cpu})
    if args.signed:
        if args.token or args.account:
            p.error("signed mode uses the two pinned classes")
        args.counts = [3]
        with tempfile.TemporaryDirectory() as directory:
            for name in ("account", "token"):
                path = Path(directory) / (name + ".casm.json")
                data = ROOT / "blockifier/signed" / (path.name + ".gz")
                path.write_bytes(gzip.decompress(data.read_bytes()))
                setattr(args, name, path)
            report(args)
    else:
        if not args.token or not args.account:
            p.error("supply both CASM paths or use --signed")
        report(args)


def report(args):
    print(json.dumps({
        "signed": args.signed, "undeployed": args.undeployed,
        "host": platform.machine(), "cpu": args.cpu, "rounds": args.rounds,
        "batches": args.batches, "account_sha256": digest(args.account),
        "token_sha256": digest(args.token), "oracle_sha256": digest(args.oracle),
        "c_sha256": digest(ROOT / ("build/libblockifier.a" if args.signed else "build/bf-oracle.so")),
        "vm_sha256": digest(ROOT / "build/libcvm.a"),
        "cases": [compare(args, n) for n in args.counts],
    }, indent=2))


if __name__ == "__main__":
    main()
