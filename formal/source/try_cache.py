"""Temporary: why does CBMC refuse two places?"""
import re
import sys
import time
from cache import PAIRS, command
from verify_c import run
KEEP = re.compile(r"^(in|out|want|valid|slot|j|e|k|result|cache|entries|something|v|to|from|x|y|i|d|return_value\w*|goto_symex.*)\b")
flags = PAIRS["2 places"]
base = command("pairs", flags)
whole = [x for x in base if x != "--slice-formula"]
for name, args in (("as it is", [*base, "--trace"]), ("not sliced", whole), ("typed", [*base, "-DTYPED"]), ("typed, not sliced", [*whole, "-DTYPED"])):
    start = time.time()
    code, rows = run(name, args)
    print(f"== {name}: exit {code}, {time.time() - start:.0f} s", flush=True)
    for p in [p for row in rows for p in row.get("result", []) if p["status"] != "SUCCESS"]:
        print("  ", p["property"], p["description"], p.get("sourceLocation", {}).get("line"))
        for s in p.get("trace", [])[-400:]:
            if s.get("stepType") in ("assignment", "function-call") and not s.get("hidden"):
                at = s.get("sourceLocation", {})
                v = s.get("value", {})
                print("     ", at.get("function"), at.get("line"), s.get("lhs") or s.get("function", {}).get("displayName"), str(v.get("data", v.get("elements", v.get("members", ""))))[:200])
    sys.stdout.flush()
