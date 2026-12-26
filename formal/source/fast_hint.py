"""Check the class runner's specialized guards on the Lean-generated image."""
import json
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from verify_c import verify

ROOT = Path(__file__).resolve().parents[2]


def check(name, tmp, assertions, goals, *flags):
    args = ["--64", "-DCVM_PORTABLE_CARRY", "-Iinclude", "-Isrc", "-I" + tmp, *flags,
            "formal/source/fast_hint.c", "src/plan.c", "src/hints.c", "src/decode.c", "src/felt.c",
            "src/store.c",
            "--function", name, "--unwind", "15", "--pointer-overflow-check",
            "--drop-unused-functions", "--slice-formula", "--sat-solver", "cadical"]
    label = " ".join([name, *flags])
    verify(label, {"prepare_frame": 2, name: assertions}, args + ["--unwinding-assertions"])
    cmd = [os.environ.get("CBMC", "cbmc"), *args, "-DHINT_COVER", "--cover", "cover", "--json-ui"]
    rows = json.loads(subprocess.check_output(cmd, text=True))
    counts = [(r["goalsCovered"], r["totalGoals"]) for r in rows if "totalGoals" in r]
    if counts != [(goals, goals)]:
        raise SystemExit(f"{label} expected {goals} reachable cover points, got {counts}")
    print(f"{label} reached all {goals} cover points", flush=True)


if __name__ == "__main__":
    os.chdir(ROOT)
    with TemporaryDirectory() as tmp:
        subprocess.run([os.environ.get("LEAN", "lean"), "-DwarningAsError=true", "--run",
                        "formal/Hints.lean", str(Path(tmp) / "hint_image.h")], check=True)
        check("fast_ranges", tmp, 10, 8)
        check("fast_product", tmp, 7, 2, "-DTRACE_PRODUCT")
        check("fast_product", tmp, 7, 2, "-DTRACE_PRODUCT", "-DCVM_USE_INT128")
        check("fast_equality", tmp, 2, 4)
