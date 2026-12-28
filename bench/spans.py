"""Compare warm runs on two built trees. See bench/spans.md for the inputs."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shlex
from statistics import median, quantiles
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
ROWS = {"plain": 1020, "trace": 1020, "stwo": 1023, "padded": 1024}
JOBS = ("sum", "fib", "mul", "mixed", "recur")


def flags(root):
    return (root / "build/.flags").read_text().splitlines()


def build(root, binary, compact):
    cc, includes, options, warnings = flags(root)
    command = [*shlex.split(cc), *shlex.split(includes), *shlex.split(options), *shlex.split(warnings)]
    if compact:
        command.append("-DCVM_BENCH_COMPACT")
    subprocess.run([*command, ROOT / "bench/spans.c", "build/libcvm.a", "-o", binary],
                   cwd=root, check=True)


def run(binary, rounds, compact):
    output = subprocess.check_output([binary, str(rounds)], cwd=ROOT, text=True)
    data = {}
    for line in output.splitlines():
        job, mode, count, cpu, wall = line.split()
        key = f"{job}/{mode}"
        if key in data or int(count) != rounds * ROWS[mode] or min(int(cpu), int(wall)) <= 0:
            raise ValueError(line)
        data[key] = [int(cpu), int(wall)]
    if set(data) != {f"{job}/{mode}" for job in JOBS for mode in ROWS
                     if mode in ("plain", "trace") or (job != "recur" and not compact)}:
        raise ValueError(f"incomplete output from {binary}")
    return data


def report(samples, rounds):
    print("Median CPU ns per step or row. Paired base / candidate speedups show median [p25, p75].")
    print("case                 base     fast    speed [p25, p75]       compact    speed [p25, p75]")
    for key in samples[0]["base"]:
        steps = rounds * ROWS[key.split("/")[1]]
        values = [s["base"][key][0] for s in samples]
        fields = [f"{key:16} {median(values) / steps:8.2f}"]
        for arm in ("fast", "compact"):
            if key in samples[0][arm]:
                times = [s[arm][key][0] for s in samples]
                ratios = [a / b for a, b in zip(values, times)]
                low, ratio, high = quantiles(ratios, n=4, method="inclusive")
                fields.append(f"{median(times) / steps:8.2f} {ratio:7.2f}x [{low:.2f}, {high:.2f}]")
        print(" ".join(fields))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--baseline", type=Path)
    source.add_argument("--report", type=Path, help="summarize a previous --json file")
    parser.add_argument("--cpu", type=int)
    parser.add_argument("--rounds", type=int, default=1000)
    parser.add_argument("--samples", type=int, default=9)
    parser.add_argument("--json", type=Path)
    args = parser.parse_args()
    if args.report:
        result = json.loads(args.report.read_text())
        report(result["samples"], result["rounds"])
        return
    base = args.baseline.resolve()
    if args.cpu is not None:
        if not hasattr(os, "sched_getaffinity") or args.cpu not in os.sched_getaffinity(0):
            parser.error("pass an allowed CPU on Linux")
        os.sched_setaffinity(0, {args.cpu})
    if not 1 <= args.rounds <= 1_000_000 or args.samples < 2:
        parser.error("use 1..1000000 rounds and at least two samples")
    if flags(base) != flags(ROOT):
        parser.error("build both libraries with the same flags")
    with tempfile.TemporaryDirectory() as tmp:
        names = ["base", "fast", "compact"]
        bins = {name: Path(tmp) / name for name in names}
        for name in names:
            build(base if name == "base" else ROOT, bins[name], name == "compact")
        samples = []
        for _ in range(args.samples):
            samples.append({name: run(bins[name], args.rounds, name == "compact") for name in names})
            names = names[1:] + names[:1]
        report(samples, args.rounds)
        if args.json:
            info = Path("/proc/cpuinfo")
            model = platform.processor()
            if info.exists():
                model = next((s.partition(":")[2].strip() for s in info.read_text().splitlines()
                              if s.startswith("model name")), model)
            cc = shlex.split(flags(ROOT)[0])
            result = {
                "compiler": subprocess.check_output([*cc, "--version"], text=True).splitlines()[0],
                "cpu": args.cpu, "model": model, "system": platform.system(),
                "flags": flags(ROOT), "rounds": args.rounds, "steps_per_round": ROWS,
                "binary_sha256": {name: hashlib.sha256(path.read_bytes()).hexdigest()
                                  for name, path in bins.items()},
                "columns": ["process_cpu_ns", "elapsed_ns"], "samples": samples,
            }
            # Keep the raw observations on a line per sample.
            batches = result.pop("samples")
            header = json.dumps(result, indent=2).removesuffix("\n}")
            lines = ",\n".join("    " + json.dumps(s) for s in batches)
            args.json.write_text(header + ',\n  "samples": [\n' + lines + "\n  ]\n}\n")


if __name__ == "__main__":
    main()
