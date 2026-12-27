"""The loader for Cairo 0 classes in legacy/ refuses all that it does not know."""
from copy import deepcopy
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/"tests/legacy"))
import compile as legacy  # noqa: E402


def refused(contract, why):
    try:
        legacy.lower(contract)
    except ValueError as e:
        assert why in str(e), (why, e)
        return
    raise SystemExit(f"accepted: {why}")


def hints(contract):
    return [h for group in contract["program"]["hints"].values() for h in group]


def first(contract):
    """The first hint of the class that has a reference."""
    return next(h for h in hints(contract) if len(legacy.HINTS[h["code"]]) > 1)


header = (ROOT/"include/engine.h").read_text()
listed = header[header.index("    CVM_LEGACY_ALLOC"):header.index("} CvmLegacyKind")]
kinds = re.findall(r"CVM_LEGACY_(\w+)", re.sub(r"/\*.*?\*/", "", listed, flags=re.S))
assert kinds == legacy.KINDS, "compile.py and engine.h number the hints differently"
assert {row[0] for row in legacy.HINTS.values()} <= set(kinds)

classes = {f.stem: json.loads(f.read_text()) for f in sorted((ROOT/"tests/legacy/fixtures").glob("*.json"))}
constants = 0
for name, good in classes.items():
    legacy.lower(good)
    for change in (lambda s: s + " ", lambda s: s.replace("memory", "memory ", 1), lambda s: "pass"):
        bad = deepcopy(good)
        h = first(bad)
        text = change(h["code"])
        if text == h["code"]:
            continue
        h["code"] = text
        refused(bad, "unknown Cairo 0 hint")
    # Every constant that a hint of the class depends on.
    used = {legacy.HINTS[h["code"]][0] for h in hints(good)}
    for constant in sorted({c for kind in used for c in legacy.CONSTANTS.get(kind, {})}):
        bad = deepcopy(good)
        bad["program"]["identifiers"][constant]["value"] += 1
        refused(bad, "unexpected Cairo 0 constant")
        constants += 1
assert constants > 5

good = classes["test"]
hint = first(good)
name = legacy.HINTS[hint["code"]][1]
number = next(int(i) for k, i in hint["flow_tracking_data"]["reference_ids"].items() if k.split(".")[-1] == name)
for value, why in (("[cast([[ap]], felt*)]", "unsupported Cairo 0 reference"),
                   ("[cast(ap * 2, felt*)]", "unsupported Cairo 0 reference"),
                   ("cast(5, felt)", "expected cast"),
                   ("[cast(fp + 40000, felt*)]", "too far")):
    bad = deepcopy(good)
    bad["program"]["reference_manager"]["references"][number]["value"] = value
    refused(bad, why)
bad = deepcopy(good)
ref = bad["program"]["reference_manager"]["references"][number]
ref["value"], ref["ap_tracking_data"]["group"] = "[cast(ap, felt*)]", 10**6
refused(bad, "AP tracking group changed")
bad = deepcopy(good)
first(bad)["flow_tracking_data"]["reference_ids"] = {}
refused(bad, "missing or ambiguous")
bad = deepcopy(good)
bad["program"]["prime"] = "0x7"
refused(bad, "wrong prime")
# The places of error messages, which revert_text must know.
bad = deepcopy(good)
bad["program"]["attributes"] = [
    {"name": "error_message", "start_pc": 3, "end_pc": 9, "value": "words", "flow_tracking_data": None},
    {"name": "other", "start_pc": 4, "end_pc": 5, "value": "words"}]
assert legacy.lower(bad)[-1] == [(3, 9)]
bad["program"]["attributes"] = None
assert legacy.lower(bad)[-1] == legacy.lower(good)[-1] == []
print(f"Cairo 0 loader: {len(classes)} classes, {constants} constants, unknown hints and references refused")
