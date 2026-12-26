"""Rebuild the Perseverance comparison from complete, balanced block records."""
import json
from pathlib import Path
from statistics import median
from block_report import batches, check, ms, ratio, ratios
from contracts.peer import PROFILES, verify

RESULTS = Path(__file__).parent / "perseverance/results/blocks"


def read(label):
    return json.loads((RESULTS / (label + ".json")).read_text())


def matrix(data):
    tables = {p: batches(data[p], profile=p) for p in PROFILES}
    for p, table in tables.items():
        for key in ("binaries", "previous_binaries", "rust_binary", "flags", "cpu", "classes",
                    "samples", "snapshot", "slots", "lock", "compiler"):
            check(data[p]["meta"][key] == data["matched"]["meta"][key], (p, key))
        for k, row in table.items():
            for field in ("calls_sha256", "receipts_sha256", "state_sha256", "steps", "calls",
                          "syscalls", "writes", "events", "touched"):
                check(row[field] == tables["matched"][k][field], (p, k, field))
    return tables


def supplemental(item, name, count):
    a = item[name]["wall_ns"]
    b = item["Rust"]["wall_ns"]
    check(len(a) == len(b) == 11 and all(type(t) is int and t > 0 for t in a+b), "timing data")
    return (f"{median(a)/1000/count:,.2f} | {median(b)/1000/count:,.2f} | "
            f"{median(x/y for x, y in zip(b, a, strict=True)):.2f}×")


def render():
    tables = matrix({p: read(p) for p in PROFILES})
    print("# Measured block performance\n")
    print("See [method and limitations](README.md). Times are median milliseconds per block. "
          "Speedups are median paired wall ratios. Wins count faster C samples out of nine.\n")
    for p in ("matched", "off", "full"):
        c = "C_plain" if p == "off" else "C_fresh"
        old = c.replace("C_", "previous_")
        print(f"## {p.capitalize()}\n")
        print("| Workload | Tx | Steps | C ms | Fork ms | Fork / C | c14e329 / C | Wins vs c14e329 |")
        print("| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
        for (kind, n), row in tables[p].items():
            wins = sum(v > 1 for v in ratios(row, old, c))
            print(f"| {kind} | {n} | {row['steps']:,} | {ms(row, c):.3f} | {ms(row, 'Rust'):.3f} | "
                  f"{ratio(row, 'Rust', c):.2f}× | {ratio(row, old, c):.2f}× | {wins}/9 |")
        print()
    print("## Independent wallet and route runs\n")
    print("Median microseconds per transaction. Every C measurement here starts a fresh cache.\n")
    print("| Batch | C µs | Fork µs | Fork / C |")
    print("| --- | ---: | ---: | ---: |")
    for n in (64, 640):
        item = read(f"wallets-{n}")
        check(item["payments"] == n and item["cache_entries"] == 512 and len(item["batches"]) == 11,
              "wallet count")
        for row in item["batches"]:
            verify("perseverance", "matched", dict(peer=item["peer"], reuse_stats=[row["rust_cache"]]), 1)
            check(row["wallets"] == 2*n and row["steps"] == 390*n, "wallet execution")
        print(f"| {n} transfers | {supplemental(item, 'C_fresh', n)} |")
    t = read("trades")["8"]
    verify("perseverance", "full", t, 11)
    check(t["alternate"] and t["traders"] == 32 and t["calls"] == 608 and t["steps"] == 842256,
          "route workload")
    for name, label in (("C_fresh", "pairs"), ("C_components_fresh", "pairs and components")):
        print(f"| 32 swaps, {label} | {supplemental(t, name, 32)} |")


if __name__ == "__main__":
    render()
