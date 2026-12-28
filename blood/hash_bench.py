"""Time chained Starknet Poseidon permutations after building build/libcvm.a.

The native clocks cover only the loop. Both peers start at (1, 2, 3)
and report every limb of the final state. This measures the permutation,
excluding transaction caching, the sponge and the interpreter.
"""
import argparse
import json
import os
from pathlib import Path
import shlex
import shutil
import statistics
import subprocess
import tempfile

from bench import BUILD, ROOT, environment, interval

COUNT = 10000
C = r"""
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <time.h>
#include "poseidon.h"
static unsigned long now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long)t.tv_sec * 1000000000UL + (unsigned long)t.tv_nsec;
}
int main(void) {
    Felt s[3] = {{{1,0,0,0}}, {{2,0,0,0}}, {{3,0,0,0}}};
    int i, j;
    unsigned long start = now();
    for (i = 0; i < COUNT; ++i)
        if (!cvm_poseidon(s, s)) return 1;
    printf("%lu", now() - start);
    for (i = 0; i < 3; ++i)
        for (j = 0; j < 4; ++j) printf(" %lu", s[i].limb[j]);
    puts("");
    return 0;
}
"""
BLOOD = r"""
namespace cairo

pub fn main() -> u8 needs { std.sys.Stdio } {
    let x = felt(1)
    let y = felt(2)
    let z = felt(3)
    let begin = std.perf.now_ns()
    for _ in 0u64..COUNT {
        let (a, b, c) = poseidon(x, y, z)
        x = a
        y = b
        z = c
    }
    let ns = std.perf.now_ns() - begin
    let result = "$ns"
    for f in [x, y, z] { result.push(" ${f.a} ${f.b} ${f.c} ${f.d}") }
    let ok: Option<()> = try { std.sys.Stdio.write_out("$result\n")? }
    if ok.is_some() { 0 } else { 1 }
}
"""


def build(directory):
    peers = {"c": directory / "c-poseidon", "blood": directory / "blood-poseidon"}
    (directory / "main.c").write_text(C)
    subprocess.run([*shlex.split(os.getenv("CC", "cc")), "-O3", f"-DCOUNT={COUNT}",
                    "-Iinclude", "-Isrc", directory / "main.c", BUILD / "libcvm.a",
                    "-o", peers["c"]], cwd=ROOT, check=True)
    for name in ("package", "field", "hash", "hash_keys"):
        shutil.copy(ROOT / "blood" / f"{name}.blood", directory)
    (directory / "main.blood").write_text(BLOOD.replace("COUNT", str(COUNT)))
    subprocess.run(["blood", "build", "--opt", "3", "-o", peers["blood"]], cwd=directory, check=True)
    return peers


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--samples", type=int, default=12)
    p.add_argument("--cpu", type=int, help="pin both drivers to this logical CPU on Linux")
    p.add_argument("--json", type=Path)
    args = p.parse_args()
    if args.samples < 2:
        p.error("use at least two samples")
    if args.cpu is not None:
        if not hasattr(os, "sched_getaffinity") or args.cpu not in os.sched_getaffinity(0):
            p.error("choose an allowed CPU on Linux")
        os.sched_setaffinity(0, {args.cpu})

    runs = []
    state = None
    with tempfile.TemporaryDirectory() as tmp:
        peers = build(Path(tmp))
        report = environment(args.cpu, peers.values())
        for i in range(args.samples + 1):
            pair = {}
            for name in peers if i % 2 == 0 else reversed(peers):
                ns, *words = map(int, subprocess.check_output([peers[name]]).split())
                if state is None:
                    state = words
                if len(words) != 12 or words != state or ns <= 0:
                    raise ValueError(f"{name}: invalid timing or final state at sample {i}")
                pair[name] = ns
            if i:  # discard one warm-up pair
                runs.append(pair)

    summary = {}
    for name in peers:
        ns = [pair[name] / COUNT for pair in runs]
        q1, med, q3 = statistics.quantiles(ns, n=4, method="inclusive")
        summary[name] = dict(p25=q1, p50=med, p75=q3)
        print(f"{name:6} {med:.1f} ns/permutation [IQR {q1:.1f}, {q3:.1f}]")
    ratios = [pair["c"] / pair["blood"] for pair in runs]
    speed, bounds = statistics.median(ratios), interval(ratios)
    print(f"Blood/C throughput {speed:.3f}x [paired 95% CI {bounds[0]:.3f}, {bounds[1]:.3f}]")
    if args.json:
        report.update(permutations=COUNT, final_limbs=state, runs_ns=runs, ns_per_permutation=summary,
                      paired_speedup=speed, paired_speedup_bootstrap_95=bounds)
        args.json.write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
