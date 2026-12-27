"""Require the intended CBMC assertions as well as a successful solver exit."""
import json
import os
import subprocess
import sys


def run(label, args):
    command = [os.environ.get("CBMC", "cbmc"), *args, "--json-ui"]
    done = subprocess.run(command, stdout=subprocess.PIPE, text=True)
    if done.returncode < 0:
        raise SystemExit(f"{label}: CBMC was stopped by signal {-done.returncode}, often for lack of memory")
    try:
        return done.returncode, json.loads(done.stdout)
    except json.JSONDecodeError:
        raise SystemExit(f"{label}: CBMC gave no result, exit {done.returncode}\n"
                         f"{' '.join(command)}\n{done.stdout[-1200:]}")


def check(label, counts, args):
    """Check every property and the exact assertion IDs in the harness functions.
    Says how many there were."""
    if not counts or any(n <= 0 for n in counts.values()):
        raise ValueError("Specify positive assertion counts")
    expected = {f"{fn}.assertion.{i}" for fn, n in counts.items() for i in range(1, n + 1)}
    code, rows = run(label, args)
    checks = [p for row in rows for p in row.get("result", [])]
    assertions = [p["property"] for p in checks if ".assertion." in p["property"]]
    statuses = [row["cProverStatus"] for row in rows if "cProverStatus" in row]
    lines = []
    for p in checks:
        if p["status"] != "SUCCESS":
            at = p.get("sourceLocation", {})
            lines.append(f"  {p['status']} {at.get('file', '')}:{at.get('line', '')} {p['description']}")
    lines += [f"  ERROR {r['messageText']}" for r in rows if r.get("messageType") == "ERROR"]
    if sorted(assertions) != sorted(expected):
        lines += [f"  assertion missing: {name}" for name in sorted(expected - set(assertions))]
        lines += [f"  assertion not expected: {name}" for name in sorted(set(assertions) - expected)]
    if code or statuses != ["success"] or lines:
        raise SystemExit("\n".join([f"{label}: not proven, CBMC exit {code}, {len(lines)} problems",
                                    *lines[:20], " ".join(["cbmc", *args])]))
    return len(checks), len(assertions)


def verify(label, counts, args):
    print("%s: %d properties passed, including %d assertions" % (label, *check(label, counts, args)),
          flush=True)


def reach(label, goals, args):
    """Check that the marked situations can occur, so that the proof is not about nothing."""
    code, rows = run(label, [*args, "-DHINT_COVER", "--cover", "cover"])
    counts = [(r["goalsCovered"], r["totalGoals"]) for r in rows if "totalGoals" in r]
    if code or counts != [(goals, goals)]:
        raise SystemExit(f"{label}: expected {goals} reachable cover points, got {counts}, CBMC exit {code}")
    print(f"{label}: reached all {goals} cover points", flush=True)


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
