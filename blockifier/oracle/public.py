"""Compare the C executor with the published Rust Blockifier: `make compare`.

Needs cargo and the network, or its cache. Cargo.lock pins every package.
Full signed timings are diagnostic. Only correctness gates this comparison."""
import argparse
import gzip
import json
import os
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent


def run(*command, **options):
    print("+", *(Path(str(x)).name for x in command), flush=True)
    return subprocess.run([str(x) for x in command], check=True, cwd=ROOT, **options)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--trees", type=int, default=2000, help="number of random trees")
    parser.add_argument("--seed", type=int, default=1)
    args = parser.parse_args()
    python = [sys.executable, "-B"]
    out = run(*python, HERE / "build.py", "--public", stdout=subprocess.PIPE, text=True).stdout
    print(out)
    programs = {path.name: path for path in map(Path, out.split()) if path.is_absolute()}

    folders = {"signed": ROOT / "build/signed-classes", "trees": ROOT / "build/tree-classes"}
    for folder, sources in {"signed": ("signed/account", "signed/token"),
                            "trees": ("fixtures/account", "fixtures/play", "signed/token")}.items():
        folders[folder].mkdir(parents=True, exist_ok=True)
        for source in sources:
            name = Path(source).name + ".casm.json"
            text = gzip.decompress((ROOT / f"{source}.casm.json.gz").read_bytes())
            (folders[folder] / name).write_bytes(text)

    # The prices of 0.14.4, as the crate has them. check_fees.py knows their hash.
    metadata = json.loads(run("cargo", "metadata", "--locked", "--format-version", "1", "--manifest-path",
                              ROOT / "build/oracle-public/Cargo.toml", stdout=subprocess.PIPE).stdout)
    crate, = (p["manifest_path"] for p in metadata["packages"] if p["name"] == "blockifier")
    constants = Path(crate).parent / "resources/blockifier_versioned_constants_0_14_4.json"
    run(*python, "check_fees.py", constants, "--rust", programs["fees"])
    run(*python, "schedules.py", constants.parent, "--check")
    run(*python, "check_fees.py", constants.parent, "--rust", programs["fees"])
    run(*python, HERE / "class_cost.py", programs["fees"])
    run(*python, HERE / "check_signed.py", programs["compare"], "--history")
    classes = [folders["signed"] / f"{name}.casm.json" for name in ("account", "token")]
    run(programs["bridge"], *classes, "--signed", 32, 1, stdout=subprocess.DEVNULL)
    print("Signed payloads through the Rust adapter matched Blockifier")
    if sys.platform.startswith("linux"):
        run(*python, HERE / "full_receipts.py", programs["window_rust"].parent, "--rounds", 7)
        # Preserve the old work boundary and report it separately on the same CPU.
        print("Compact signed diagnostic (asymmetric)", flush=True)
        run(*python, HERE / "signed_candidate.py", programs["bridge"], "--cpu",
            min(os.sched_getaffinity(0)), "--counts", 128, "--rounds", 7)
    else:
        run(programs["window_rust"], "--signed-full", *classes, 128, 1)
    result = subprocess.run([programs["bridge"], "--trees", folders["trees"], str(args.trees), str(args.seed)],
                            text=True, stdout=subprocess.PIPE)
    lines = result.stdout.splitlines()
    print("\n".join(lines[-2:]))
    if result.returncode:
        sys.exit("the last name above is of the tree that differs")


if __name__ == "__main__":
    main()
