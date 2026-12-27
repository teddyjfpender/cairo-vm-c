"""Paired C replays of the pinned mainnet window. Run from the candidate tree."""
import argparse
from contextlib import closing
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
        for block in evidence["blocks"]:
            # Include all work inside the host's block iterator. Exclude only
            # external journal comparisons and optional Patricia verification.
            start, tick = perf_counter_ns(), process_time_ns()
            h, steps, frames, ns, logs, stats = next(blocks)
            cpu += process_time_ns() - tick
            wall += perf_counter_ns() - start
            native += ns
            data = [logs, [w.window_roots.diff(**d) for d in vm.deltas]]
            digest = sha256(w.archive.encode(data)).hexdigest()
            record = block["evidence"]
            for key, value in dict(block=h, steps=steps, frames=frames,
                                   transactions=len(logs), c_cache=stats,
                                   journal_sha256=digest).items():
                w.check(record[key] == value, (h, key, value, record[key]))
            if roots:
                actual = roots.block(vm.modern[f"{h}.json"], vm.deltas, vm.state[1, h-10])
                w.check(actual == block["roots"], (h, "Patricia"))
        w.check(next(blocks, None) is None and len(evidence["blocks"]) == 100, "block count")
        w.check(vm.visible == 3340 and len(vm.priced) == 374, "coverage")
        w.check(sha256(w.archive.encode(vm.priced)).hexdigest() ==
                evidence["prepayment"]["sha256"], "gas")
        return dict(native=native, host_cpu=cpu, host_wall=wall,
                    roots=bool(roots), journal=evidence["journal_sha256"],
                    binary=sha256((root / "build/libcvm.so").read_bytes()).hexdigest())


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("fixtures", type=Path)
    p.add_argument("constants", type=Path)
    p.add_argument("--baseline", type=Path)
    p.add_argument("--oracle", type=Path)
    p.add_argument("--pairs", type=int, default=7)
    p.add_argument("--single", type=Path)
    a = p.parse_args()
    if a.single:
        print(json.dumps(run(a.single.resolve(), a.fixtures, a.constants, a.oracle)))
        return
    if not a.baseline or a.pairs < 1:
        p.error("provide --baseline and at least one pair")
    trees = [a.baseline.resolve(), Path(__file__).resolve().parents[2]]
    rows = []
    for i in range(a.pairs):
        pair = [None, None]
        for j in [i % 2, 1 - i % 2]:
            args = [sys.executable, "-IB", __file__, a.fixtures, a.constants, "--single", trees[j]]
            if i == 0 and a.oracle:
                args.extend(["--oracle", a.oracle])
            pair[j] = json.loads(subprocess.check_output(args))
        if pair[0]["journal"] != pair[1]["journal"]:
            raise ValueError("journal mismatch")
        rows.append(pair)
        print(json.dumps(pair), flush=True)
    print(json.dumps({key: median(b[key] / c[key] for b, c in rows)
                      for key in ("native", "host_cpu", "host_wall")}))


if __name__ == "__main__":
    main()
