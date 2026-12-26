#!/usr/bin/env python3
"""Run the selected already-built C and Rust peers on one logical Linux CPU."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import platform
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def version(*args):
    return subprocess.check_output([*args, "--version"], text=True).splitlines()[0]


def machine(args, files):
    model = next((line.split(":", 1)[1].strip() for line in
                  Path("/proc/cpuinfo").read_text().splitlines()
                  if line.startswith("model name")), "unknown")
    flags = (BUILD / ".flags").read_text().splitlines()
    return dict(cpu=args.cpu, processor=model, system=platform.system(), arch=platform.machine(),
                kernel=platform.release(), python=platform.python_version(),
                cc=version(*shlex.split(flags[0])), build_flags=flags[1:],
                rustc=version("rustc"), rustflags_env=os.environ.get("RUSTFLAGS", ""),
                rust_lock_sha256=digest(ROOT / "bench/rust/Cargo.lock"),
                files_sha256={k: digest(v) for k, v in files.items()})


def invoke(out, name, driver, *args, stdout=False):
    print("\nRunning", name, flush=True)
    cmd = [sys.executable, "-B", str(ROOT / "bench" / driver), *map(str, args)]
    path = out / (name + ".json")
    if stdout:
        data = subprocess.check_output(cmd)
    else:
        tmp = out / (name + ".tmp")
        subprocess.run([*cmd, "--json", tmp], check=True)
        data = tmp.read_bytes()
        tmp.unlink()
    # Retain all observations without indentation or absolute paths.
    report = json.loads(data)
    if not report:
        raise ValueError(f"empty result for {name}")
    path.write_text(json.dumps(report, sort_keys=True, separators=(",", ":"), allow_nan=False) + "\n")
    return digest(path)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cpu", required=True, type=int)
    p.add_argument("--output", required=True, type=Path)
    p.add_argument("--samples", default=15, type=int)
    p.add_argument("--steps", default=500004, type=int)
    p.add_argument("--repeats", default=31, type=int)
    p.add_argument("--fixtures", type=Path)
    p.add_argument("--erc20", type=Path)
    p.add_argument("--ekubo", type=Path)
    p.add_argument("--account", type=Path)
    p.add_argument("--assigned", type=Path, help="directory with visible.jsonl and discarded.jsonl")
    p.add_argument("--skip-cpu", action="store_true", help="only run explicitly selected workloads")
    args = p.parse_args()
    if args.cpu not in os.sched_getaffinity(0):
        p.error("choose an available logical CPU")
    if not 1 <= args.samples <= 1000 or args.repeats < 1 or not 4 <= args.steps <= 10000000:
        p.error("need 1..1000 samples, positive repeats, and 4..10000000 steps")
    if (args.ekubo and not args.erc20) or (args.account and not args.ekubo):
        p.error("--account requires --ekubo, and --ekubo requires --erc20")
    if args.skip_cpu and not (args.erc20 or args.fixtures or args.assigned):
        p.error("select at least one workload")
    if os.environ.get("CVM_ROUTE_BUILD", "default") != "default":
        p.error("use contracts/trades.py for the separate route profile experiment")
    if os.environ.get("CVM_COUNT_HEAP"):
        p.error("heap instrumentation must run separately")
    os.sched_setaffinity(0, {args.cpu})
    release = Path(os.environ.get("CARGO_TARGET_DIR", ROOT / "bench/rust/target")) / "release"
    files = {}
    if not args.skip_cpu:
        files.update(speed=BUILD/"speed", real=BUILD/"real", rust_cpu=release/"cvm-rust-baseline")
    if args.assigned:
        files.update(meter=BUILD/"meter.so", rust_assigned=release/"assigned")
    if args.fixtures or args.erc20:
        files.update(routes=BUILD/"routes.so", rust_live=release/"live")
    if args.fixtures:
        for name in ("execution.json.gz", "modern.json.gz"):
            files[name] = args.fixtures / name
    if args.erc20:
        files["erc20"] = args.erc20
    if args.account:
        files["account"] = args.account
    if args.fixtures or args.erc20 or args.assigned:
        files["library"] = BUILD / "libcvm.so"
    if args.ekubo:
        for path in sorted(args.ekubo.glob("*.compiled_contract_class.json")):
            files[path.name] = path
    metadata = machine(args, files)
    out = args.output
    out.mkdir(parents=True, exist_ok=False)
    checksums = {}
    metadata.update(start_utc=datetime.now(timezone.utc).isoformat(), samples=args.samples,
                    steps=args.steps, repeats=args.repeats, results_sha256=checksums)

    def run(name, driver, *params, stdout=False):
        checksums[name] = invoke(out, name, driver, *params, "--samples", args.samples, stdout=stdout)

    if not args.skip_cpu:
        run("cpu", "compare.py", "--engine", "ref", "fast", "aot", "--steps", args.steps,
            "--cpu", args.cpu)
    if args.fixtures:
        token = ["--openzeppelin", args.erc20] if args.erc20 else []
        run("live", "contracts/live.py", args.fixtures, "--repeats", args.repeats, *token)
        run("signed", "contracts/captured.py", args.fixtures, "--live", release/"live")
    for name, flag, asset in [("oz", "--openzeppelin", args.erc20), ("strk", "--mainnet", args.fixtures)]:
        if asset:
            for mode in ("unique", "chain"):
                run(f"{name}-{mode}", "contracts/transfers.py", flag, asset, "--payments", 64,
                    "--mode", mode, "--cache-entries", 1024, "--public-selector")
    if args.ekubo:
        def trades(name, *options):
            run(name, "contracts/trades.py", args.ekubo, args.erc20, "--component-cache", 512,
                "--interleave", *options)
        trades("swaps")
        if args.account:
            trades("account", "--account", args.account, "--routes", 8)
        trades("alternating", "--alternate", "--routes", 8, "--traders", 64)
    if args.assigned:
        for kind in ("visible", "discarded"):
            run(kind, "assigned_cpu.py", args.assigned/(kind + ".jsonl"), stdout=True)
    for name, path in files.items():
        if metadata["files_sha256"][name] != digest(path):
            raise RuntimeError(f"artifact changed while measuring {name}")
    metadata["end_utc"] = datetime.now(timezone.utc).isoformat()
    (out / "manifest.json").write_text(json.dumps(metadata, indent=2, sort_keys=True) + "\n")
    print("Complete reports in", out, flush=True)


if __name__ == "__main__":
    main()
