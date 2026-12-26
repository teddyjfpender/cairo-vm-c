"""Linux x86-64 sampling, for a dedicated single-threaded benchmark process only."""
import argparse
import bisect
from collections import Counter
import ctypes as c
import json
import os
from pathlib import Path
import subprocess

from blocks import ROOT, case, check, metadata, prepare


def code_ranges():
    for mapping in Path("/proc/self/maps").read_text().splitlines():
        fields = mapping.split()
        if len(fields) <= 5 or fields[1] != "r-xp":
            continue
        start, end = (int(x, 16) for x in fields[0].split("-"))
        path = Path(fields[5])
        names = [(0, path.name)]
        if path in (ROOT / "build" / name for name in ("libcvm.so", "routes.so", "block.so")):
            for line in subprocess.check_output(["nm", "-n", path], text=True).splitlines():
                row = line.split()
                if len(row) == 3 and row[1] in "tTwW":
                    names.append((int(row[0], 16), row[2]))
        yield start, end, int(fields[2], 16), sorted(names)


def sample(profiler, job, n):
    def probe(*args):
        profiler.recording(1)
        try:
            return job.run(*args)
        finally:
            profiler.recording(0)

    job.perform()
    hits = Counter()
    for interval in (1000, 1429):
        out = (c.c_ulong * 65536)()
        check(profiler.begin_profile(interval) == 0, "SIGPROF unavailable")
        try:
            for _ in range(n):
                job.perform(probe=probe)
        finally:
            size = profiler.finish_profile(out)
        check(0 < size < len(out), "sampling failed or counter overflow")
        maps = list(code_ranges())
        for pc in out[:size]:
            for start, end, offset, symbols in maps:
                if start <= pc < end:
                    index = bisect.bisect_right(symbols, (pc - start + offset, "~")) - 1
                    hits[symbols[index][1]] += 1
                    break
            else:
                hits["unknown"] += 1
    check(hits["cvm_run_hinted"] and hits["fe_mul"], "expected unstripped native libraries")
    return dict(hits.most_common())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("artifacts", "openzeppelin", "account"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--cpu", type=int, required=True)
    parser.set_defaults(primary="fresh", cache="matched", unshared=False, seed=218)
    args = parser.parse_args()
    os.sched_setaffinity(0, {args.cpu})
    check(len(list(Path("/proc/self/task").iterdir())) == 1, "single-threaded process required")
    profiler = c.CDLL(str(ROOT / "build/sample.so"))
    profiler.recording.restype = None
    profiler.finish_profile.argtypes = [c.POINTER(c.c_ulong)]
    chain = prepare(args)
    try:
        results = {}
        for k, n in (("payments", 1700), ("swaps", 70), ("double", 35)):
            with case(chain, args, k, 128) as (row, jobs, _):
                results[k] = dict(blocks=2*n, hits=sample(profiler, jobs["fresh"], n),
                                  receipts_sha256=row["receipts_sha256"])
        print(json.dumps(dict(binaries=metadata(chain)["binaries"], cases=results), indent=2))
    finally:
        chain.close()


if __name__ == "__main__":
    main()
