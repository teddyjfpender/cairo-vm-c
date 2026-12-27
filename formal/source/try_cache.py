"""Temporary: which way is fast?"""
import subprocess
import sys
import time
from cache import CHECKS, PAIRS, command
name, halves = sys.argv[1], sys.argv[2]
args = command("pairs", PAIRS["2 places" + ", with halves" * int(halves)])
less = [x for x in args if x not in CHECKS]
extra = {"plain": args, "cadical": [*args, "--sat-solver", "cadical"], "z3": [*args, "--z3"], "two": [*args, "-DCALLS=2"],
         "two-cadical": [*args, "-DCALLS=2", "--sat-solver", "cadical"], "less": less,
         "refine": [*args, "--refine-arithmetic"]}[name]
start = time.time()
try:
    run = subprocess.run(["cbmc", *extra], capture_output=True, text=True, timeout=600)
    print(name, halves, "exit", run.returncode, f"{time.time() - start:.0f} s")
    print("\n".join((run.stdout + run.stderr).splitlines()[-12:]))
except subprocess.TimeoutExpired:
    print(name, halves, "more than 600 s")
