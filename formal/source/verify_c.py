"""Require the intended CBMC assertions as well as a successful solver exit."""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import resource
import shutil
import subprocess
import sys
import threading
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
# No solver may take more than this, so that three at a time fit into the 16 GB of a
# hosted runner. A proof that outgrows it fails by its name instead of ending the job.
MOST_GB = float(os.environ.get("SOURCE_GB", "5"))
LONGEST = float(os.environ.get("SOURCE_SECONDS", "0")) or None   # of one solver, if you are in a hurry
PEAK = {}                               # label: largest memory of its solver in MB


def run(label, args):
    command = [os.environ.get("CBMC", "cbmc"), *args, "--json-ui"]
    process = subprocess.Popen(command, stdout=subprocess.PIPE, text=True)
    if hasattr(resource, "prlimit"):
        most = int(MOST_GB*2**30)
        resource.prlimit(process.pid, resource.RLIMIT_AS, (most, most))
    late = threading.Timer(LONGEST or 0, process.kill)
    if LONGEST:
        late.start()
    text = process.stdout.read()
    late.cancel()
    process.stdout.close()
    _, status, used = os.wait4(process.pid, 0)
    process.returncode = os.waitstatus_to_exitcode(status)
    # Linux counts in KB, macOS in bytes.
    PEAK[label] = used.ru_maxrss // (2**20 if sys.platform == "darwin" else 2**10)
    done = subprocess.CompletedProcess(command, process.returncode, text)
    if done.returncode < 0:
        raise SystemExit(f"{label}: CBMC was stopped by signal {-done.returncode}, "
                         "often for lack of memory")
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
    print("%s: %d properties passed, including %d assertions, %d MB" %
          (label, *check(label, counts, args), PEAK[label]), flush=True)


def reach(label, goals, args):
    """Check that the marked situations can occur, so that the proof is not about nothing."""
    code, rows = run(label, [*args, "-DHINT_COVER", "--cover", "cover"])
    counts = [(r["goalsCovered"], r["totalGoals"]) for r in rows if "totalGoals" in r]
    if code or counts != [(goals, goals)]:
        raise SystemExit(f"{label}: expected {goals} reachable cover points, got {counts}, CBMC exit {code}")
    print(f"{label}: reached all {goals} cover points", flush=True)


def plant(what, edits, harness, command, wanted):
    """The proof must fail in a copy of the files with this fault, in one of the assertions
    whose names begin with wanted. edits: file, old, new. command: from the root to the arguments."""
    with TemporaryDirectory() as directory:
        here = Path(directory)
        for part in ("include", "src"):
            shutil.copytree(ROOT/part, here/part)
        (here/"formal/source").mkdir(parents=True)
        for name in harness:
            shutil.copy(ROOT/"formal/source"/name, here/"formal/source")
        for file, old, new in edits:
            text = (here/file).read_text()
            if text.count(old) != 1:
                raise SystemExit(f"{file} has changed, plant again: {what}")
            (here/file).write_text(text.replace(old, new))
        code, rows = run(what, command(here))
    failed = [p["property"] for row in rows for p in row.get("result", []) if p["status"] == "FAILURE"]
    if code != 10 or not any(x.startswith(wanted) for x in failed):
        raise SystemExit(f"{wanted} not rejected, CBMC exit {code}, {failed[:5]}: {what}")
    print(f"rejected: {what}, {PEAK[what]} MB", flush=True)


def everything(name, tasks):
    """Run (function, arguments) with SOURCE_JOBS at a time, and report every problem."""
    problems = []
    with ThreadPoolExecutor(int(os.environ.get("SOURCE_JOBS", "1"))) as pool:
        for task in [pool.submit(f, *args) for f, *args in tasks]:
            try:
                task.result()
            except SystemExit as problem:
                print(problem, flush=True)
                problems.append(problem)
    if problems:
        raise SystemExit(f"{name}: {len(problems)} problems")
    label = max(PEAK, key=PEAK.get)
    print(f"{name}: largest solver {PEAK[label]} MB, {label}", flush=True)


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
