"""Recover full-window guest work from a separate diagnostic C replay.

Print an instrumented version of blockifier/call.c with --source. In a
disposable checkout of the same revision, redirect that output to a
temporary file, then replace blockifier/call.c with it. Rebuild the paired
worker there and run paired_mainnet.py --rounds 1 --warmup 0,
redirecting its stderr to a file. Use this script on that log to rebuild
window_counters.json. Never time a diagnostic binary as a performance peer.

Each call supplies its own VM counts. Include reverted calls, validation,
execution and fee transfer. Sierra gas-metered calls do not supply billable
holes. Use each frame's runtime metering mode. On a paid revert the
charged meter retains validation holes only. raw_holes also includes
the step-metered execution subtree before rollback.
"""
import argparse
import json
from pathlib import Path
import re

from prepare import HEIGHTS, ROOT, load, same, unique

FIXTURE = Path(__file__).with_name("window_counters.json")
METRICS = ("steps", "ec_op", "syscalls", "holes")
WORK = ("calls", *METRICS, "raw_holes")
FIELDS = ("height", "transactions", *WORK)
LINE = re.compile(r"HEIGHT (\d+) FRAME ([457]) (\d+): steps=(\d+) holes=(\d+) gas=\d+ gas_used=(\d+)"
                  r"(?: failed=([01]))?(?: sierra=([01]))?,"
                  r" builtins((?: \d+=\d+)*), syscalls((?: \d+=\d+)*)")
HOOK = r"""
        {
            size_t j;
            fprintf(stderr,"HEIGHT %lu FRAME %d %lu: steps=%lu holes=%lu gas=%lu gas_used=%lu failed=%d sierra=%d, builtins",
                    e->block.number, r->phase, (unsigned long)i,
                    (unsigned long)from->own.steps, (unsigned long)from->own.holes,
                    from->gas_given, from->gas_used, from->status != CVM_RETURNED,
                    from->metering == CVM_BY_GAS);
            for (j=0; j<from->own.builtin_count; ++j)
                if (from->own.builtins[j]) fprintf(stderr," %lu=%lu",(unsigned long)j,from->own.builtins[j]);
            fprintf(stderr,", syscalls");
            for (j=0; j<from->own.syscall_count; ++j)
                if (from->own.syscalls[j].count) fprintf(stderr," %lu=%lu",(unsigned long)j,from->own.syscalls[j].count);
            fprintf(stderr,"\n");
        }"""


def source():
    original = (ROOT / "blockifier/call.c").read_text()
    anchor = "        to->steps = from->own.steps;"
    same(original.count(anchor), 1, "C counter insertion site")
    return "#include <stdio.h>\n" + original.replace(anchor, anchor + HOOK)


def counts(text):
    fields = [item.split("=") for item in text.split()]
    values = {int(k): int(v) for k, v in fields}
    same(len(values), len(fields), "unique counter IDs")
    return values


def parse(path, archive=None):
    log = {}
    last = frame = 0
    for line in path.read_text().splitlines():
        if not line.startswith("HEIGHT "):
            continue
        match = LINE.fullmatch(line)
        if match is None:
            raise ValueError("malformed diagnostic row")
        h, phase, index, steps, holes, gas = map(int, match.groups()[:6])
        if index == 0:
            same({0: 4, 4: 5, 5: 7, 7: 4}[last], phase, "C phase order")
            if phase == 4:
                if h not in log:
                    same(h, HEIGHTS[len(log)], "C block order")
                    log[h] = []
                log[h].append(dict(calls=0, raw_holes=0, **dict.fromkeys(METRICS, 0)))
            if phase == 5:
                # Earlier instrumentation omitted the status bit. In that
                # case use the external RPC receipt to distinguish holes
                # discarded by rollback, without supplying anything to Blood.
                if match[7] is None and archive is None:
                    raise ValueError("older C capture needs --fixtures to identify reverted phases")
                reverted = match[7] == "1"
                if archive is not None:
                    receipt = archive[f"{h}.json"]["block"]["transactions"][len(log[h])-1]["receipt"]
                    reverted = receipt["execution_status"] == "REVERTED"
                    if match[7] is not None:
                        same(match[7] == "1", reverted, "C execution status")
            frame = 0
        same(h, next(reversed(log)), "C frame height")
        same(index, frame, "frame order")
        if index:
            same(phase, last, "nested call phase")
        last = phase
        frame += 1
        row = log[h][-1]
        row["calls"] += 1
        row["steps"] += steps
        row["ec_op"] += counts(match[9]).get(7, 0)  # CVM_EC_OP in include/builtin.h
        row["syscalls"] += sum(counts(match[10]).values())
        # The first diagnostic did not print metering. In this
        # pinned window every Sierra frame used positive gas.
        sierra = match[8] == "1" if match[8] is not None else bool(gas)
        if not sierra:
            row["raw_holes"] += holes
            if phase != 5 or not reverted:
                row["holes"] += holes
    same(last, 7, "complete C fee transfer")
    same(list(log), list(HEIGHTS), "C window heights")
    same(sum(map(len, log.values())), 374, "C transactions")
    return log


def total(rows):
    return {key: sum(row[key] for row in rows) for key in METRICS}


def aggregate(log):
    return {h: dict(height=h, transactions=len(rows), calls=sum(r["calls"] for r in rows),
                    raw_holes=sum(r["raw_holes"] for r in rows), **total(rows)) for h, rows in log.items()}


def fixture():
    raw = json.loads(FIXTURE.read_bytes(), object_pairs_hook=unique)
    same(raw["fields"], list(FIELDS), "counter fields")
    data = [dict(zip(FIELDS, row, strict=True)) for row in raw["blocks"]]
    same([d["height"] for d in data], list(HEIGHTS), "counter heights")
    return {d["height"]: d for d in data}


def transactions(path=None, archive=None):
    """Keep work in transaction order, including failed execution phases."""
    raw = json.loads(FIXTURE.read_bytes(), object_pairs_hook=unique)
    same(raw["work_fields"], list(WORK), "C transaction fields")
    records = {}
    for height, rows in zip(HEIGHTS, raw["transactions"], strict=True):
        records[height] = [dict(zip(WORK, row, strict=True)) for row in rows]
        if any(type(n) is not int or n < 0 for row in rows for n in row):
            raise ValueError(f"invalid work at height {height}")
    same(sum(map(len, records.values())), 374, "C transaction count")
    same(aggregate(records), fixture(), "C block totals")
    if path is not None:
        same(parse(path, archive), records, "C log vs transaction fixture")
    return records


def check_transaction(row, records, height, index):
    for key in METRICS:
        same(row[key], records[height][index][key], f"C {key} at {height} tx {index}")


def encode(records):
    totals = aggregate(records)
    blocks = [[row[k] for k in FIELDS] for row in totals.values()]
    transactions = [[[row[k] for k in WORK] for row in rows] for rows in records.values()]

    def group(rows):
        return "[\n    " + ",\n    ".join(map(json.dumps, rows)) + "\n  ]"
    return ('{\n  "fields": ' + json.dumps(FIELDS) + ',\n  "blocks": ' + group(blocks) +
            ',\n  "work_fields": ' + json.dumps(WORK) + ',\n  "transactions": ' + group(transactions) + '\n}')


def check(rows, counters, height):
    actual = dict(transactions=len(rows), **total(rows))
    expect = {key: counters[height][key] for key in actual}
    same(actual, expect, f"C totals at {height}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    option = parser.add_mutually_exclusive_group(required=True)
    option.add_argument("--source", action="store_true")
    option.add_argument("--c-log", type=Path)
    parser.add_argument("--fixtures", type=Path, help="RPC fixture directory for status cross-check")
    args = parser.parse_args()
    if args.source:
        print(source(), end="")
    else:
        print(encode(parse(args.c_log, load(args.fixtures, "modern") if args.fixtures else None)))
