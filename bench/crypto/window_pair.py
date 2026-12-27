"""Paired C replays of the pinned mainnet window. Run from the candidate tree."""
import argparse
from contextlib import closing, ExitStack
from hashlib import sha256
import json
from pathlib import Path
from statistics import median
import subprocess
import sys
from time import perf_counter_ns, process_time_ns


def run(root, fixtures, constants, oracle):
    sys.path.insert(0, str(root / "bench/contracts"))
    import window as w

    evidence = json.loads((root / "bench/perseverance/results/window.json").read_bytes())
    with closing(w.Window(fixtures, constants, True)) as vm:
        vm.native_clock = w.NativeClock()
        roots = w.window_roots.Roots(oracle, fixtures, vm) if oracle else None
        native = cpu = wall = 0
        blocks = iter(vm.sweep())
        journals = []
        print("ready", flush=True)
        for block in evidence["blocks"]:
            if input() != "next":
                raise ValueError("unexpected request")
            # Include all work inside the host's block iterator. Exclude only
            # external journal comparisons and optional Patricia verification.
            start, tick = perf_counter_ns(), process_time_ns()
            h, steps, frames, ns, logs, stats = next(blocks)
            cpu += process_time_ns() - tick
            wall += perf_counter_ns() - start
            native += ns
            data = [logs, [w.window_roots.diff(**d) for d in vm.deltas]]
            digest = sha256(w.archive.encode(data)).hexdigest()
            journals.append(digest)
            record = block["evidence"]
            for key, value in dict(block=h, steps=steps, frames=frames,
                                   transactions=len(logs), c_cache=stats,
                                   journal_sha256=digest).items():
                w.check(record[key] == value, (h, key, value, record[key]))
            if roots:
                actual = roots.block(vm.modern[f"{h}.json"], vm.deltas, vm.state[1, h-10])
                w.check(actual == block["roots"], (h, "Patricia"))
            print(h, flush=True)
        w.check(next(blocks, None) is None and len(evidence["blocks"]) == 100, "block count")
        w.check(vm.visible == 3340 and len(vm.priced) == 374, "coverage")
        w.check(sha256(w.archive.encode(vm.priced)).hexdigest() ==
                evidence["prepayment"]["sha256"], "gas")
        journal = sha256(w.archive.encode(journals)).hexdigest()
        w.check(journal == evidence["journal_sha256"], "window journal")
        return dict(native=native, host_cpu=cpu, host_wall=wall,
                    roots=bool(roots), journal=journal,
                    binary=sha256((root / "build/libcvm.so").read_bytes()).hexdigest())


def sequential(trees, args, iteration):
    """Keep just one class archive resident and rotate order by window."""
    pair = [None] * len(trees)
    heights = [str(h) for h in range(20061000, 20061100)]
    for slot in range(len(trees)):
        j = (iteration + slot) % len(trees)
        command = [sys.executable, "-IB", __file__, args.fixtures, args.constants,
                   "--worker", trees[j]]
        if iteration == 0 and args.oracle:
            command.extend(["--oracle", args.oracle])
        lines = subprocess.check_output(
            command, input="next\n" * len(heights), text=True).splitlines()
        if lines[:-1] != ["ready", *heights]:
            raise RuntimeError(("incomplete window", trees[j]))
        pair[j] = json.loads(lines[-1])
    return pair


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("fixtures", type=Path)
    p.add_argument("constants", type=Path)
    p.add_argument("--baseline", type=Path)
    p.add_argument("--previous", type=Path, help="include the prior candidate in each pass")
    p.add_argument("--oracle", type=Path)
    p.add_argument("--pairs", type=int, default=7)
    p.add_argument("--sequential", action="store_true",
                   help="run one engine at a time, rotating first engine by window")
    p.add_argument("--worker", type=Path, help=argparse.SUPPRESS)
    a = p.parse_args()
    if a.worker:
        print(json.dumps(run(a.worker.resolve(), a.fixtures, a.constants, a.oracle)))
        return
    if not a.baseline or a.pairs < 1:
        p.error("provide --baseline and at least one pair")
    trees = [a.baseline.resolve(), Path(__file__).resolve().parents[2]]
    if a.previous:
        trees.insert(1, a.previous.resolve())
    n = len(trees)
    if len(set(trees)) != n or len({(r/"build/.flags").read_bytes() for r in trees}) != 1:
        p.error("expected distinct trees with identical compiler flags")
    rows = []
    for i in range(a.pairs):
        if a.sequential:
            pair = sequential(trees, a, i)
        else:
            # A separate interpreter per shared library. Each engine advances
            # its own overlay and clears its cache on each block. Time neither
            # the pipe nor waiting for the other engines. Rotate by height
            # and pass. Each block runs in every position over n passes.
            with ExitStack() as stack:
                workers = []
                for tree in trees:
                    args = [sys.executable, "-IB", __file__, a.fixtures, a.constants, "--worker", tree]
                    if i == 0 and a.oracle:
                        args.extend(["--oracle", a.oracle])
                    worker = stack.enter_context(subprocess.Popen(
                        args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))
                    workers.append(worker)
                    stack.callback(worker.kill)
                for worker in workers:
                    if worker.stdout.readline().strip() != "ready":
                        raise RuntimeError("worker failed before block replay")
                for height in range(20061000, 20061100):
                    direction = 1 if height % 2 else -1
                    for slot in range(n):
                        j = (height + i + slot * direction) % n
                        worker = workers[j]
                        print("next", file=worker.stdin, flush=True)
                        if worker.stdout.readline().strip() != str(height):
                            raise RuntimeError(("failed block", trees[j], height))
                pair = [json.loads(w.stdout.readline()) for w in workers]
                if any(w.wait() for w in workers):
                    raise RuntimeError("worker did not exit cleanly")
        if len({r["journal"] for r in pair}) != 1:
            raise ValueError("journal mismatch")
        rows.append(pair)
        print(json.dumps(pair), flush=True)
    ratios = [{key: median(run[j][key] / run[-1][key] for run in rows)
               for key in ("native", "host_cpu", "host_wall")} for j in range(n-1)]
    print(json.dumps(ratios if a.previous else ratios[0]))


if __name__ == "__main__":
    main()
