"""Compare two C executor builds on the same authenticated 100-block window.

Use the Rust binding's window example for both executables. The reference
is checked against the archive and Patricia openings before scoring. On
every timed pass require exactly the same receipts and changes per height.
Start a new process, session and parent for each traversal.
"""
import argparse
import gc
from contextlib import ExitStack
from hashlib import sha256
import json
from pathlib import Path
from statistics import median
import subprocess
from types import SimpleNamespace

import window


def observable(row):
    # Scheduling diagnostics can vary independently of the state transition.
    return {k: row[k] for k in ("number", "receipts", "diff")}


def run(paths, capture):
    # With both engines resident, take turns at each height. Never send
    # the next request before receiving and checking the previous output.
    results = {k: dict(block_ns=[], retries=0) for k in paths}
    with ExitStack() as stack:
        children = {}
        for label, exe in paths.items():
            proc = stack.enter_context(subprocess.Popen(
                [exe], text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE))
            stack.callback(proc.kill)
            children[label] = proc
            proc.stdin.write(capture[0])
            proc.stdin.flush()
        for index, (request, reference) in enumerate(capture[1:]):
            height = reference["number"]
            for label in (reversed(paths) if index % 2 else paths):
                proc = children[label]
                proc.stdin.write(request)
                proc.stdin.flush()
                line = proc.stdout.readline()
                if not line:
                    raise RuntimeError((paths[label], height, "missing block", proc.poll()))
                actual = json.loads(line)
                window.check(observable(actual) == observable(reference),
                             (paths[label], height, "mismatch"))
                window.check(actual["workers"] == reference["workers"], (height, "worker count"))
                ns, = actual["ns"]
                window.check(type(ns) is int and ns > 0, (height, "invalid time"))
                results[label]["block_ns"].append(ns)
                results[label]["retries"] += actual["retries"]
        for label, proc in children.items():
            proc.stdin.close()
            window.check(not proc.stdout.read() and proc.wait() == 0,
                         (paths[label], "extra output or error"))
            ns = results[label]["block_ns"]
            results[label].update(total_ns=sum(ns), p95_ns=sorted(ns)[94])
    return results


def measure(args):
    capture = []
    config = SimpleNamespace(oracle=args.oracle, fees=args.fees, exe=args.baseline,
                             workers=args.workers, rounds=1, pair=False,
                             check_migration=False, chained_os=args.chained_os, capture_dir=None, record_input=None)
    table = window.native.new_table()
    window.check(table, "Pedersen table")
    try:
        evidence = window.replay(config, table, capture)
    finally:
        window.native.free_table(table)
    # The archive verifier owns a cyclic cache of Patricia nodes. Drop
    # it before building either timed executor's class set.
    gc.collect()
    window.check(len(capture) == 101, "incomplete window")
    paths = dict(baseline=args.baseline, candidate=args.candidate)
    binaries = {k: sha256(p.read_bytes()).hexdigest() for k, p in paths.items()}
    pairs = []
    for i in range(args.pairs):
        order = list(paths)[::(-1 if i % 2 else 1)]
        if args.interleave:
            pairs.append(run({k: paths[k] for k in order}, capture))
        else:
            pairs.append({k: run({k: paths[k]}, capture)[k] for k in order})
    window.check(binaries == {k: sha256(p.read_bytes()).hexdigest() for k, p in paths.items()},
                 "executable changed during measurement")
    summary = {}
    for key in ("total_ns", "p95_ns"):
        ratios = [row["baseline"][key] / row["candidate"][key] for row in pairs]
        summary[key] = dict(baseline=median(row["baseline"][key] for row in pairs),
                            candidate=median(row["candidate"][key] for row in pairs),
                            median_ratio=median(ratios))
    return dict(reference=evidence, sha256=binaries, summary=summary, pairs=pairs,
                interleave=args.interleave)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("oracle", "fees", "baseline", "candidate"):
        parser.add_argument(name, type=lambda s: Path(s).resolve(strict=True))
    parser.add_argument("--workers", type=int, default=1, choices=range(1, 65))
    parser.add_argument("--pairs", type=int, default=7)
    parser.add_argument("--interleave", action="store_true",
                        help="alternate by block within each pair, keeping both engines resident")
    parser.add_argument("--chained-os", action="store_true")
    args = parser.parse_args()
    if args.pairs < 1 or args.candidate.samefile(args.baseline):
        parser.error("use two different executables and at least one pair")
    print(json.dumps(measure(args), separators=(",", ":")))


if __name__ == "__main__":
    main()
