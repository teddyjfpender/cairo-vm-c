"""Require the intended CBMC assertions as well as a successful solver exit."""
import json
import os
import subprocess
import sys


def verify(label, counts, args):
    """Check every property and the exact assertion IDs in the harness functions."""
    if not counts or any(n <= 0 for n in counts.values()):
        raise ValueError("Specify positive assertion counts")
    expected = {f"{fn}.assertion.{i}" for fn, n in counts.items() for i in range(1, n + 1)}
    command = [os.environ.get("CBMC", "cbmc"), *args, "--json-ui"]
    run = subprocess.run(command, stdout=subprocess.PIPE, text=True)
    if run.returncode < 0:
        raise RuntimeError(f"{label} CBMC terminated by signal {-run.returncode}")
    try:
        rows = json.loads(run.stdout)
    except json.JSONDecodeError as exc:
        raise RuntimeError((command, run.returncode, run.stdout[-1200:])) from exc
    checks = [p for row in rows for p in row.get("result", [])]
    failed = [p["property"] for p in checks if p["status"] != "SUCCESS"]
    assertions = [p["property"] for p in checks if ".assertion." in p["property"]]
    statuses = [row["cProverStatus"] for row in rows if "cProverStatus" in row]
    if (run.returncode or statuses != ["success"] or failed
            or sorted(assertions) != sorted(expected)):
        errors = [r["messageText"] for r in rows if r.get("messageType") == "ERROR"]
        raise RuntimeError((command, run.returncode, statuses, failed, errors,
                            "expected assertions", sorted(expected), "observed", assertions))
    print(f"{label}: {len(checks)} properties passed, including {len(assertions)} assertions",
          flush=True)


if __name__ == "__main__":
    if len(sys.argv) < 3:
        raise SystemExit("usage: verify_c.py function=count[,function=count] CBMC_ARGS...")
    counts = {}
    for spec in sys.argv[1].split(","):
        name, count = spec.split("=")
        if not name.isidentifier() or name in counts:
            raise ValueError(f"invalid or duplicate function {name}")
        counts[name] = int(count)
    verify(" ".join(a for a in sys.argv[2:] if a.endswith(".c")), counts, sys.argv[2:])
