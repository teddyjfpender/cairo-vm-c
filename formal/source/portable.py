"""Verify both operand orders and all three destinations of portable PC 6."""
import json
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
CHECK = "(check-sat)"
# Eliminate duplicate SSA definitions before bit-blasting multiplication.
TACTIC = "(check-sat-using (then simplify solve-eqs simplify smt))"


def verify(path, order, target):
    args = [os.environ.get("CBMC", "cbmc"), "--64", "-Iinclude", "-Isrc",
            "-DCVM_PORTABLE_CARRY", "formal/source/portable.c", "src/felt.c",
            "--unwind", "10", "--unwinding-assertions", "--pointer-overflow-check",
            "--drop-unused-functions", "--slice-formula", "--z3"]
    if order != "forward":
        args.append("-DREVERSED")
    if order == "reversed-zero":
        args.append("-DZERO_HIGH")
    if target != "out":
        args.append("-DALIAS_" + target.upper())
    listing = subprocess.check_output(args + ["--show-properties", "--json-ui"],
                                      cwd=ROOT, text=True)
    properties = {p["name"]: p["description"] for row in json.loads(listing)
                  for p in row.get("properties", [])}
    for i in range(4):
        if properties.get(f"main.assertion.{i+1}") != f"portable product limb {i}":
            raise SystemExit("CBMC did not register all four PC 6 assertions")

    # Use the entire CBMC formula, including the disjunction of safety,
    # unwinding and result failures. Skip post-query model requests, which
    # Z3 would reject when there is no counterexample to display.
    subprocess.run(args + ["--outfile", str(path)], cwd=ROOT, check=True,
                   stdout=subprocess.DEVNULL)
    smt = path.read_text()
    if smt.count(CHECK) != 1:
        raise SystemExit("expected one CBMC query")
    formula, suffix = smt.split(CHECK)
    if "(assert " not in formula or any(
            line.strip() and not line.startswith((";", "(get-value ", "(exit)"))
            for line in suffix.splitlines()):
        raise SystemExit("unexpected CBMC SMT2 output")
    result = subprocess.run([os.environ.get("Z3", "z3"), "-in"], input=formula + TACTIC + "\n",
                            text=True, capture_output=True, check=True)
    if result.stdout.strip() != "unsat" or result.stderr.strip():
        raise SystemExit(f"PC 6 {order} {target} failed\n{result.stdout}{result.stderr}")
    print(f"PC 6 portable {order} {target} verified", flush=True)


if __name__ == "__main__":
    with TemporaryDirectory() as tmp:
        for order in ["forward", "reversed-zero", "reversed-nonzero"]:
            for target in ["out", "factor", "quotient"]:
                verify(Path(tmp) / f"{order}-{target}.smt2", order, target)
