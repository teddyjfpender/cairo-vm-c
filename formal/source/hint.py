"""Check the production divmod proposal and CASM arithmetic with CBMC."""
import json
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
FIELD = ["src/builtin.c", "src/felt.c", "src/store.c"]


def verify(name, unwind, assertions, goals, sources=(), harness="hint.c"):
    args = [os.environ.get("CBMC", "cbmc"), "formal/source/" + harness, *sources,
            "-DCVM_PORTABLE_CARRY", "-Iinclude", "-Isrc", "--function", name, "--unwind", str(unwind),
            "--pointer-overflow-check", "--drop-unused-functions", "--slice-formula",
            "--sat-solver", "cadical", "--json-ui"]

    def check(*flags):
        proc = subprocess.run(args + list(flags), cwd=ROOT, stdout=subprocess.PIPE, text=True)
        if proc.returncode:
            raise SystemExit(f"{name} failed with exit {proc.returncode}\n{proc.stdout}")
        return json.loads(proc.stdout)

    proof = check("--unwinding-assertions")
    checks = [p for row in proof for p in row.get("result", [])]
    ids = {p["property"] for p in checks if p["property"].startswith(name + ".assertion.")}
    if (not any(row.get("cProverStatus") == "success" for row in proof)
            or len(ids) != assertions or any(p["status"] != "SUCCESS" for p in checks)):
        raise SystemExit(f"{name} failed to prove all {assertions} assertions and safety checks")
    # CBMC coverage runs ignore the assertions. Require both runs to succeed.
    cov = check("-DHINT_COVER", "--cover", "cover")
    if not any(row.get("goalsCovered") == goals == row.get("totalGoals") for row in cov):
        raise SystemExit(f"{name} failed to reach all {goals} cover points")
    print(f"{name} verified {len(checks)} properties, reached {goals} covers", flush=True)


if __name__ == "__main__":
    with TemporaryDirectory() as tmp:
        subprocess.run([os.environ.get("LEAN", "lean"), "-DwarningAsError=true", "--run",
                        "formal/Hints.lean", str(Path(tmp) / "hint_image.h")], cwd=ROOT, check=True)
        verify("decode_image", 14, 4, 1, ["-DHINT_DECODER", "-I" + tmp, "src/decode.c"])
    # The assumptions of the checks below, proven of the code that grants the path.
    verify("admission", 14, 6, 4, ["src/felt.c"], "admit.c")
    verify("tagged", 14, 2, 2)
    verify("product_bound", 34, 1, 1, FIELD)
    verify("slot_guard", 14, 2, 2)
    verify("input_guard", 14, 1, 4, FIELD)
    verify("alias_guard", 14, 1, 1, FIELD)
    verify("arithmetic", 14, 8, 5)
    verify("proposal", 14, 10, 8)
    verify("range_slack", 34, 3, 5, FIELD)
    verify("final_equation", 34, 1, 2, FIELD)
