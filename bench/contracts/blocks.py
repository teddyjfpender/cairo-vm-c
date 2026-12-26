"""Compare matched serial blocks with the previous C engine and live Rust v4."""
import argparse
from contextlib import contextmanager, ExitStack
from datetime import datetime, timezone
from hashlib import file_digest
import json
import os
from pathlib import Path
import platform
from statistics import median
import subprocess
import sys

# Load each revision's own C objects, class handles and ABI adapters in a
# separate process. Only immutable workload hashes and measurements cross
# this boundary. The controller and the peer run the same block driver.
if sys.argv[1:2] == ["--worker"]:
    # Import the older routes/trades/frames from the checkout being
    # measured, but keep one common workload and timing driver.
    import importlib
    previous = Path(sys.argv[2]).resolve()
    sys.path.insert(0, str(previous / "bench/contracts"))
    for module in ("frames", "routes", "trades"):
        path = Path(importlib.import_module(module).__file__).resolve()
        if path.parent != previous / "bench/contracts":
            raise ImportError(f"wrong control module {path}")
    sys.path.remove(str(previous / "bench/contracts"))

from blockhost import Block, FIELDS, host
from blockwork import CAPACITY, KINDS, block, digest, prepare
from frames import ROOT, check
from routes import DIGEST
from peer import PROFILES, verify
import trades


def hashed(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def binaries(directory):
    return {name: hashed(directory/"build"/name) for name in ("libcvm.so", "routes.so", "block.so")}


def metadata(chain):
    build = ROOT / "build"
    ledger = sorted((a, k, v) for a, state in chain.state.items() for k, v in state.items() if v)
    return dict(snapshot=digest(ledger), slots=len(ledger), flags=(build/".flags").read_text().splitlines(),
                binaries=binaries(ROOT), cpu=sorted(os.sched_getaffinity(0)),
                classes=DIGEST)


def configurations(args):
    for k in args.kinds:
        for n in args.sizes:
            yield k, n


@contextmanager
def case(chain, args, kind, n):
    txs, swaps = block(chain, kind, n)
    calls = [chain.envelope(tx) for tx in txs]
    with ExitStack() as scope:
        jobs = {}
        pairs, parts = PROFILES[args.cache]
        labels = ["fresh", "plain"] if args.unshared else [args.primary]
        for label in labels:
            engine = host(chain, label == "fresh", pairs, parts)
            scope.callback(engine.close)
            job = Block(engine, calls, chain.account)
            job.perform(capture=True)
            jobs[label] = job
        first = jobs[args.primary]
        for job in jobs.values():
            check(job.receipts == first.receipts, "cache changed receipt")
        totals = dict(zip(FIELDS, map(sum, zip(*first.expected, strict=True)), strict=True))
        check(totals["calls"] == sum(len(r["results"]) for r in first.receipts), "return count")
        row = dict(kind=kind, transactions=n, swaps=swaps, account=chain.account,
                   calls_sha256=digest(calls), receipts_sha256=digest(first.receipts),
                   state_sha256=digest(sorted((a, k, v) for (a, k), v in first.state.items())),
                   touched=len(first.state), **totals)
        yield row, jobs, calls


def send(value, pipe):
    print(json.dumps(value, separators=(",", ":")), file=pipe, flush=True)


def peer(chain, args):
    send(metadata(chain), sys.stdout)
    for kind, n in configurations(args):
        with case(chain, args, kind, n) as (row, jobs, _):
            send([row, jobs[args.primary].cache], sys.stdout)
            for _ in range(len(jobs)*args.samples):
                name = json.loads(input())
                send(jobs[name].perform(), sys.stdout)
            # Remain parked on this core until the final rotation ends.
            # Even teardown would otherwise compete with the last timer.
            check(json.loads(input()) == "release", "bad timing barrier")


@contextmanager
def control(args, meta):
    if not args.previous:
        yield None
        return
    # The old executable receives exactly the controller's options. No
    # measured interval includes pipe synchronization, parsing or setup.
    command = [sys.executable, "-B", str(Path(__file__).resolve()),
               "--worker", str(args.previous.resolve()), *sys.argv[1:]]
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as proc:
        try:
            before = json.loads(proc.stdout.readline())
            for k in ("snapshot", "slots", "flags", "cpu", "classes"):
                check(before[k] == meta[k], ("control mismatch", k))
            meta["previous_binaries"] = before["binaries"]
            check(before["binaries"]["block.so"] == meta["binaries"]["block.so"],
                  "mismatched block driver")
            yield proc
            proc.stdin.close()
            check(not proc.stdout.read() and proc.wait() == 0, "control process failed")
            check(binaries(args.previous) == meta["previous_binaries"], "control binaries changed")
        finally:
            if proc.poll() is None:
                proc.kill()


def measure(chain, args, proc, row, jobs, calls):
    previous_cache = None
    if proc:
        before, previous_cache = json.loads(proc.stdout.readline())
        check(before == row, ("different control execution", row["kind"], row["transactions"]))
    peers = {"Rust": None}
    timings = {}

    def install(name, label, previous):
        measurements = timings[name] = dict(wall_ns=[], process_ns=[])

        def sample():
            if previous:
                send(label, proc.stdin)
                result = json.loads(proc.stdout.readline())
            else:
                result = jobs[label].perform()
            for field, time_ns in zip(measurements, result, strict=True):
                measurements[field].append(time_ns)
        peers[name] = sample

    for label in jobs:
        if proc:
            install("previous_" + label, label, True)
        install("C_" + label, label, False)
    rust = trades.rust_run(args.live, chain, chain.state, calls, args.samples, peers=peers)
    stats = verify(args.peer, args.cache, rust, args.samples)
    timings.update(trades.compare_receipts(rust, jobs[args.primary].receipts))
    row.update(order=list(peers), cache=jobs[args.primary].cache,
               peer=rust["peer"], rust_cache=stats,
               previous_cache=previous_cache, times=timings)
    def ratios(k):
        vals = timings[k]["wall_ns"]
        return median(a/b for a, b in zip(vals, timings["C_" + args.primary]["wall_ns"], strict=True))
    print(row["kind"], row["transactions"], row["steps"], "steps",
          round(median(timings["C_" + args.primary]["wall_ns"])/1e6, 3), "ms",
          "Rust/C", round(ratios("Rust"), 3),
          "previous/C", round(ratios("previous_" + args.primary), 3) if proc else "-", flush=True)


def run(chain, args):
    def now():
        return datetime.now(timezone.utc).isoformat()
    meta = metadata(chain)
    processor = next((x.split(":", 1)[1].strip() for x in
                      Path("/proc/cpuinfo").read_text().splitlines() if x.startswith("model name")), "")
    pairs, parts = PROFILES[args.cache]
    meta.update(version=2, cache=args.cache, peer=args.peer, seed=args.seed,
                samples=args.samples, start=now(), processor=processor,
                machine=platform.machine(), rust_binary=hashed(args.live),
                lock=hashed(args.rust_lock) if args.rust_lock else None, capacity=CAPACITY,
                compiler=subprocess.check_output([meta["flags"][0], "--version"], text=True).splitlines()[0],
                component_entries=parts, pair_entries=pairs, kinds=args.kinds, sizes=args.sizes)
    results = []
    with control(args, meta) as proc:
        for kind, n in configurations(args):
            with case(chain, args, kind, n) as (row, jobs, calls):
                measure(chain, args, proc, row, jobs, calls)
                if proc:
                    send("release", proc.stdin)
                results.append(row)
    check(hashed(args.live) == meta["rust_binary"] and metadata(chain)["binaries"] == meta["binaries"],
          "executables changed during run")
    meta.update(end=now(), cases_sha256=digest(results))
    with args.json.open("x") as stream:
        print(json.dumps(dict(meta=meta, cases=results), separators=(",", ":")), file=stream)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("artifacts", type=Path)
    p.add_argument("openzeppelin", type=Path)
    p.add_argument("account", type=Path)
    p.add_argument("--seed", type=int, default=218)
    p.add_argument("--sizes", type=int, nargs="+", default=[8, 32, 128])
    p.add_argument("--kinds", choices=KINDS, nargs="+", default=list(KINDS))
    p.add_argument("--cpu", type=int, required=True)
    p.add_argument("--samples", type=int, default=9)
    p.add_argument("--cache", choices=PROFILES, default="full",
                   help="cross-frame Pedersen reuse: off, 512 pairs per engine, or C's full tables")
    p.add_argument("--peer", choices=("stock", "perseverance"), default="stock",
                   help="expected Rust engine and runner (checked against live)")
    p.add_argument("--rust-lock", type=Path, help="Cargo.lock used to build --live")
    p.add_argument("--unshared", action="store_true", help="also measure without shared results")
    p.add_argument("--previous", type=Path, help="previous cairo-vm-c directory with batch driver")
    p.add_argument("--worker", type=Path, help=argparse.SUPPRESS)
    target = Path(os.environ.get("CARGO_TARGET_DIR", ROOT / "bench/rust/target"))
    p.add_argument("--live", type=Path, default=target/"release/live")
    p.add_argument("--json", type=Path, required=True)
    args = p.parse_args()
    if args.cache == "matched" and args.peer != "perseverance":
        p.error("matched tables require --peer perseverance")
    if args.cache == "off" and args.unshared:
        p.error("--cache off already measures the unshared arm")
    args.primary = "plain" if args.cache == "off" else "fresh"
    if args.peer == "stock" and not args.rust_lock:
        args.rust_lock = ROOT / "bench/rust/Cargo.lock"
    if args.cache == "off":
        os.environ["CVM_NO_REUSE"] = "1"
    elif args.peer == "perseverance" and "CVM_NO_REUSE" in os.environ:
        p.error("unset CVM_NO_REUSE or choose --cache off")
    if args.peer == "perseverance" and "CVM_STEPWISE" in os.environ:
        p.error("unset CVM_STEPWISE for the node runner")
    if args.worker:
        check(args.worker.resolve() == ROOT.resolve(), "incorrect control root")
    elif args.previous and (args.previous.resolve() == ROOT.resolve() or
                            not (args.previous/"build/block.so").is_file()):
        p.error("use a separate checkout built with the same block driver")
    if args.cpu not in os.sched_getaffinity(0):
        p.error("choose an allowed CPU")
    if args.sizes != sorted(set(args.sizes)) or not 1 <= min(args.sizes) <= max(args.sizes) <= CAPACITY:
        p.error("expected increasing distinct sizes in 1..128")
    if not 1 <= args.samples <= 1000 or len(set(args.kinds)) != len(args.kinds):
        p.error("expected 1..1000 samples and distinct workloads")
    if args.json.exists() or trades.count_heap or trades.variant != "default":
        p.error("use an unused output file and an uninstrumented build")
    os.sched_setaffinity(0, {args.cpu})
    chain = prepare(args)
    try:
        if args.worker:
            peer(chain, args)
        else:
            run(chain, args)
    finally:
        chain.close()


if __name__ == "__main__":
    main()
