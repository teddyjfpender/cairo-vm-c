"""Run the crossed Blockifier and VM experiment. See four.py for scoring."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import sys

from acceptance import HERE, require
import four

ROWS = ((100, 1), (200, 4), (200, 1), (100, 4))
# Rotate the first build across the four rows. Each ordered pair of builds
# occurs as neighbors exactly once per trial, including across both widths.
ORDERS = ((0, 1, 3, 2), (1, 2, 0, 3), (2, 3, 1, 0), (3, 0, 2, 1))


def schedule(trials):
    names = four.stages(True)
    for trial in range(trials):
        for row, (blocks, width) in enumerate(ROWS):
            for i in ORDERS[(row + trial) % 4]:
                yield names[i], blocks, width, trial + 1


def digests(bins):
    result = {stage: sha256(exe.read_bytes()).hexdigest() for stage, exe in bins.items()}
    require(len(set(result.values())) == len(result), "expected distinct paired builds")
    return result


def collect(args):
    names = four.stages(True)
    bins = {name: getattr(args, name) for name in names}
    affinity = sorted(os.sched_getaffinity(0))
    require(len(affinity) >= 4, "pin to at least four CPUs")
    require(args.trials > 0, "need at least one trial")
    plan = list(schedule(args.trials))
    manifest = dict(builds=digests(bins), cpus=affinity[:4],
                    fees=sha256(args.fees.read_bytes()).hexdigest(),
                    inputs=[str(p.resolve()) for p in [args.oracle, *args.connected]],
                    order=[list(e) for e in plan])
    path = args.output / "plan.json"
    if args.resume:
        require(four.load(path) == manifest, "inputs, binaries, CPUs or schedule changed")
    else:
        args.output.mkdir(parents=True)
        with path.open("x") as f:
            json.dump(manifest, f, indent=2)
            f.write("\n")

    for stage, blocks, width, trial in plan:
        out = args.output / f"{stage}-{blocks}-{width}-{trial}.json"
        if args.resume and out.exists():
            four.sample(four.load(out), blocks, width)
            continue
        flags = ["--connected", *args.connected] if blocks == 200 else []
        try:
            os.sched_setaffinity(0, affinity[:width])
            report = subprocess.check_output([
                sys.executable, "-B", HERE / "window.py", args.oracle, args.fees, bins[stage],
                "--pair", "--chained-os", "--stream-classes", "--workers", str(width),
                "--rust-workers", str(width),
                "--check-migration" if width == 1 else "--audit-reads", *flags])
        finally:
            os.sched_setaffinity(0, affinity)
        row = json.loads(report, object_pairs_hook=four.unique)
        c, rust, retries = four.sample(row, blocks, width)
        with out.open("xb") as f:
            f.write(report)
        print(f"Verified {out.name}  C {c/1e6:.3f} ms  Rust {rust/1e6:.3f} ms  "
              f"{rust/c:.3f}x  retries {retries}", flush=True)
    require(digests(bins) == manifest["builds"] and
            sha256(args.fees.read_bytes()).hexdigest() == manifest["fees"],
            "executable changed during experiment")
    four.score(four.reports(args.output, True), args.trials, True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("oracle", type=Path)
    p.add_argument("fees", type=Path)
    p.add_argument("output", type=Path, help="new directory of verified window.py reports")
    p.add_argument("--connected", nargs=4, required=True, type=Path,
                   metavar=("CONTINUATION", "MIXED", "FOLLOWUP", "PROOFS"))
    for name, help_text in zip(four.stages(True), ("original", "host only", "VM only", "combined")):
        p.add_argument("--" + name, type=Path, required=True, help=help_text + " paired executable")
    p.add_argument("--trials", type=int, default=3)
    p.add_argument("--resume", action="store_true", help="resume the same plan after interruption")
    try:
        collect(p.parse_args())
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        p.error(str(error))


if __name__ == "__main__":
    main()
