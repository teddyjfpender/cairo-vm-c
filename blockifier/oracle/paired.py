"""Compare two executor builds on the same authenticated mainnet window.

Use the C binding's window example or the standalone Rust reference
for the baseline. Check the native replay against the archive and Patricia
openings before scoring. On every timed pass require exactly the same
receipts and changes per height.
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


def observable(row, unordered=False):
    # Rust iterates a hash map. Sort the state changes only in that
    # comparison. Preserve duplicate rows and the exact receipt/event order.
    changes = row["diff"]
    return row["number"], row["receipts"], sorted(changes) if unordered else changes


def send(proc, path, height, lines):
    try:
        proc.stdin.writelines(lines)
        proc.stdin.flush()
    except BrokenPipeError as error:
        code = proc.wait(timeout=5)
        reason = f"signal {-code}" if code < 0 else f"exit {code}"
        raise RuntimeError((path, height, "executor closed input", reason)) from error


def run(paths, capture, rust_baseline=False):
    import window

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
            send(proc, exe, "classes", capture[0])
        for index, (request, reference) in enumerate(capture[1:]):
            height = reference["number"]
            for label in (reversed(paths) if index % 2 else paths):
                proc = children[label]
                send(proc, paths[label], height, [request])
                line = proc.stdout.readline()
                if not line:
                    raise RuntimeError((paths[label], height, "missing block", proc.poll()))
                actual = json.loads(line)
                rust = rust_baseline and label == "baseline"
                if rust:
                    window.check(actual["c_ns"] == [] and actual["c_workers"] == 0,
                                 (height, "expected standalone Rust"))
                window.check(observable(actual, rust) == observable(reference, rust),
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
            results[label].update(total_ns=sum(ns), p95_ns=sorted(ns)[(95*len(ns)-1)//100])
    return results


def measure(args):
    # Loading the native replay driver requires a built libcvm. Keep the
    # comparison rules usable by the standalone Python tests.
    import window

    capture = []
    config = SimpleNamespace(oracle=args.oracle, fees=args.fees,
                             exe=args.candidate if args.rust_baseline else args.baseline,
                             workers=args.workers, rounds=1, pair=False,
                             check_migration=False, chained_os=args.chained_os,
                             capture_dir=None, stream_classes=args.stream_classes,
                             connected=args.connected, span=args.span)
    table = window.native.new_table()
    window.check(table, "Pedersen table")
    try:
        evidence = window.replay(config, table, capture)
    finally:
        window.native.free_table(table)
    # The archive verifier owns a cyclic cache of Patricia nodes. Drop
    # it before building either timed executor's class set.
    gc.collect()
    window.check(len(capture) == evidence["last"] - evidence["first"] + 2 and
                 (args.span or len(capture) == (201 if args.connected else 101)), "incomplete window")
    paths = dict(baseline=args.baseline, candidate=args.candidate)
    binaries = {k: sha256(p.read_bytes()).hexdigest() for k, p in paths.items()}
    pairs = []
    for i in range(args.pairs):
        order = list(paths)[::(-1 if i % 2 else 1)]
        if args.interleave:
            pairs.append(run({k: paths[k] for k in order}, capture, args.rust_baseline))
        else:
            pairs.append({k: run({k: paths[k]}, capture, args.rust_baseline)[k] for k in order})
    window.check(binaries == {k: sha256(p.read_bytes()).hexdigest() for k, p in paths.items()},
                 "executable changed during measurement")
    summary = {}
    for key in ("total_ns", "p95_ns"):
        ratios = [row["baseline"][key] / row["candidate"][key] for row in pairs]
        summary[key] = dict(baseline=median(row["baseline"][key] for row in pairs),
                            candidate=median(row["candidate"][key] for row in pairs),
                            median_ratio=median(ratios))
    return dict(reference=evidence, sha256=binaries, summary=summary, pairs=pairs,
                interleave=args.interleave, rust_baseline=args.rust_baseline,
                stream_classes=args.stream_classes)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("oracle", "fees", "baseline", "candidate"):
        parser.add_argument(name, type=lambda s: Path(s).resolve(strict=True))
    parser.add_argument("--workers", type=int, default=1, choices=range(1, 65))
    parser.add_argument("--pairs", type=int, default=7)
    parser.add_argument("--stream-classes", action="store_true",
                        help="install classes one at a time in both executors")
    parser.add_argument("--connected", type=Path, nargs=4,
                        metavar=("CONTINUATION", "MIXED", "FOLLOWUP", "PROOFS"),
                        help="replay 200 heights with mixed-class runners")
    parser.add_argument("--span", type=Path, nargs=2, metavar=("MANIFEST", "DIRECTORY"),
                        help="a window that span.py has fetched, in place of the archive")
    parser.add_argument("--interleave", action="store_true",
                        help="alternate by block within each pair, keeping both engines resident")
    parser.add_argument("--rust-baseline", action="store_true",
                        help="use the standalone window_rust executor as the serial reference")
    parser.add_argument("--chained-os", action="store_true")
    args = parser.parse_args()
    if args.rust_baseline and (args.workers != 1 or args.chained_os):
        parser.error("standalone Rust requires one worker and public pricing")
    if args.pairs < 1 or args.candidate.samefile(args.baseline):
        parser.error("use two different executables and at least one pair")
    print(json.dumps(measure(args), separators=(",", ":")))


if __name__ == "__main__":
    main()
