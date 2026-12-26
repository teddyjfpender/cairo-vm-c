"""Rebuild the block tables using only Python and the recorded sample arrays."""
from hashlib import sha256
from itertools import product
import json
from pathlib import Path
from statistics import median
import sys

KINDS = ("payments", "mixed", "swaps", "hot", "account", "double")
PLAIN = ("payments", "mixed", "swaps", "double")
MEASURES = ("steps", "calls", "syscalls", "writes", "events", "touched")
CAPTURES = {
    "visible": (3340, 3629063, 374, 100, "8240c10d550a9aa25487869b4b2d26a72ec07e8fb5968461653142d7bc46f389"),
    "discarded": (497, 484793, 95, 19, "9450c779be71ea5b53b536ea139b3a6510a8300092ebf8d189ab07cd62c036a6"),
}


def check(condition, why):
    if not condition:
        raise ValueError(why)


def digest(data):
    return sha256(json.dumps(data, separators=(",", ":"), sort_keys=True).encode()).hexdigest()


def batches(run, plain=False, reverse=False, profile=None):
    meta, cases = run["meta"], run["cases"]
    samples = meta["samples"]
    kinds, sizes = (PLAIN, [32]) if plain else (KINDS, [8, 32, 128])
    if reverse:
        kinds = kinds[::-1]
    order = ["Rust", "previous_fresh", "C_fresh"]
    if plain:
        order.extend(["previous_plain", "C_plain"])
    if profile:
        from contracts.peer import PROFILES, verify
        check(not plain and not reverse and profile in PROFILES and meta["cache"] == profile
              and meta["peer"] == "perseverance" and meta["version"] == 2, "peer controls")
        if profile == "off":
            order = ["Rust", "previous_plain", "C_plain"]
        pairs, parts = PROFILES[profile]
    else:
        check(meta["version"] == 1, "wrong version")
        pairs, parts = 1024, 512
    check(meta["capacity"] == 128 and meta["seed"] == 218
          and meta["pair_entries"] == pairs and meta["component_entries"] == parts, "wrong controls")
    check(meta["kinds"] == list(kinds) and meta["sizes"] == sizes, "incomplete sweep")
    check(samples >= 9 and samples % len(order) == 0 and len(meta["cpu"]) == 1, "unbalanced schedule")
    check(meta["binaries"]["block.so"] == meta["previous_binaries"]["block.so"]
          and meta["binaries"]["routes.so"] != meta["previous_binaries"]["routes.so"], "control build")
    check(digest(cases) == meta["cases_sha256"], "case digest")
    table = {}
    for (k, n), row in zip(product(kinds, sizes), cases, strict=True):
        check((row["kind"], row["transactions"]) == (k, n) and row["order"] == order, "case order")
        account = k in ("account", "double")
        swaps = {"payments": 0, "mixed": n//4, "double": 2*n}.get(k, n)
        pay = n-swaps if k in ("payments", "mixed") else 0
        check(row["account"] is account and row["swaps"] == swaps
              and row["calls"] == pay + 19*swaps + n*account, "execution shape")
        check(row["writes"] == 4*pay + 44*swaps and row["events"] == pay + 8*swaps, "effects")
        check(all(row[key] > 0 for key in MEASURES), "empty execution")
        check(row["cache"] == row["previous_cache"], "changed cache behavior")
        if profile:
            verify("perseverance", profile, dict(peer=row["peer"], reuse_stats=[row["rust_cache"]]), 1)
        if profile == "off":
            check(row["cache"] is None, "unexpected C reuse")
        else:
            hits, misses, left, right = row["cache"]
            check(hits >= 0 and misses > 0 and 0 <= left <= misses and 0 <= right <= misses, "cache totals")
            check(parts or not (left or right), "unexpected component reuse")
        times = row["times"]
        check(set(times) == {*order, "Rust_with_load"}, "missing timing arm")
        for clock in ("wall_ns", "process_ns"):
            for arm in times.values():
                check(len(arm[clock]) == samples and all(type(v) is int and v > 0 for v in arm[clock]),
                      "invalid sample")
            check(all(x <= y for x, y in zip(times["Rust"][clock], times["Rust_with_load"][clock])),
                  "negative installation time")
        table[k, n] = row
    return table


def clocks(row, engine):
    return row["times"][engine]["wall_ns"]


def ms(row, engine="C_fresh"):
    return median(clocks(row, engine))/1e6


def ratios(row, peer="Rust", candidate="C_fresh"):
    return [x/y for x, y in zip(clocks(row, peer), clocks(row, candidate), strict=True)]


def ratio(row, peer="Rust", candidate="C_fresh"):
    return median(ratios(row, peer, candidate))


def archive(name, report):
    frames, steps, transactions, count, fingerprint = CAPTURES[name]
    blocks = report["blocks"]
    check(report["inputs_sha256"] == fingerprint and report["unit"] == "ns"
          and report["clock"] == "CLOCK_THREAD_CPUTIME_ID", "archive provenance")
    check(count == len(blocks) == len(set(b["block"] for b in blocks))
          and all(20061000 <= b["block"] <= 20061099 for b in blocks), "wrong block range")
    check(frames == report["frames"] == sum(b["frames"] for b in blocks)
          and steps == report["steps"] == sum(b["steps"] for b in blocks)
          and transactions == sum(b["transactions"] for b in blocks), "wrong scope")
    for mode in ("untraced", "traced"):
        for engine in ("c", "rust"):
            vectors = [b[mode][engine] for b in blocks]
            check(all(len(x) == report["samples"] and min(x) > 0 for x in vectors), "archive samples")
            check(list(map(sum, zip(*vectors, strict=True))) == report[mode][engine], "archive totals")
    return sorted(blocks, key=lambda b: (b["steps"], b["block"]))


def archived_row(name, blocks):
    def cost(engine):
        return median(map(sum, zip(*(b["untraced"][engine] for b in blocks), strict=True)))
    c, rust = cost("c"), cost("rust")
    steps = [b["steps"] for b in blocks]
    tx = sum(b["transactions"] for b in blocks)
    print(f"| {name} | {len(blocks)} | {tx} | {min(steps):,}–{max(steps):,} | {sum(steps):,} "
          f"| {c/1e6:.2f} | {rust/1e6:.2f} | {rust/c:.2f}× |")


def render(path):
    def read(name):
        return json.loads((path/(name+".json")).read_text())

    manifest = read("manifest")
    inputs = ("scaling", "confirm", "unshared", "legacy", "instructions", "visible", "discarded")
    for name in inputs:
        filename = name+".json"
        check(sha256((path/filename).read_bytes()).hexdigest() == manifest["sha256"][filename],
              "measurement digest "+name)
    primary, repeat, control = read("scaling"), read("confirm"), read("unshared")
    forward = batches(primary)
    backward = batches(repeat, reverse=True)
    extra = batches(control, plain=True)
    check(primary["meta"]["samples"] == repeat["meta"]["samples"], "unequal runs")
    for key in ("binaries", "previous_binaries", "flags", "compiler", "classes", "cpu", "processor",
                "rust_binary", "lock", "snapshot", "slots"):
        check(primary["meta"][key] == repeat["meta"][key] == control["meta"][key], key)
    rows = {}
    for key, a in forward.items():
        b = backward[key]
        check({k: v for k, v in a.items() if k != "times"} ==
              {k: v for k, v in b.items() if k != "times"}, "repeat mismatch")
        times = {engine: {clock: values + b["times"][engine][clock] for clock, values in arm.items()}
                 for engine, arm in a["times"].items()}
        rows[key] = dict(a, times=times)
    for n in (8, 128):
        check(manifest["heap_receipts"][str(n)] == {k: rows[k, n]["receipts_sha256"] for k in KINDS},
              "different instrumented run")
    witnessed = [("payments", 128), ("mixed", 8), ("swaps", 32), ("double", 8)]
    for item, key in zip(manifest["witnesses"], witnessed, strict=True):
        for name in ("kind", "transactions", "calls", "steps", "receipts_sha256"):
            check(item[name] == rows[key][name], "different witness")
    for key, row in extra.items():
        for name in ("calls_sha256", "receipts_sha256", "state_sha256", "cache", *MEASURES):
            check(row[name] == rows[key][name], "different cache controls")
    print("# Serial execution by block size\n")
    print("Times pool two opposite workload orders and show median milliseconds on one core. "
          "Speedups are median paired wall-time ratios. "
          "Rust excludes image installation. The last column counts samples at or above 10×.\n")
    print("| Mix | Tx | Steps | Prior C | C | Rust | Rust with load | Prior/C | Rust/C | 10× hits |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|")
    for (k, n), r in rows.items():
        values = ratios(r)
        print(f"| {k} | {n} | {r['steps']:,} | {ms(r, 'previous_fresh'):.3f} | {ms(r):.3f} "
              f"| {ms(r, 'Rust'):.3f} | {ms(r, 'Rust_with_load'):.3f} "
              f"| {ratio(r, 'previous_fresh'):.2f}× | {median(values):.2f}× "
              f"| {sum(x >= 10 for x in values)}/{len(values)} |")
    print("\n## Cost of increasing density\n")
    print("The same prepared ledger serves all sizes. A 128-transaction block contains 16 times "
          "as many transactions as the eight-transaction prefix. Costs use median block times.\n")
    print("| Mix | Step growth | C time growth | Rust time growth | C µs/tx at 8 | At 32 | At 128 | C ns/step at 128 |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|")
    for k in KINDS:
        a, b, c = [rows[k, n] for n in (8, 32, 128)]
        print(f"| {k} | {c['steps']/a['steps']:.2f}× | {ms(c)/ms(a):.2f}× "
              f"| {ms(c,'Rust')/ms(a,'Rust'):.2f}× | {ms(a)*125:.1f} | {ms(b)*1000/32:.1f} "
              f"| {ms(c)*1000/128:.1f} | {ms(c)*1e6/c['steps']:.1f} |")
    print("\n## Run-to-run sensitivity at 128 transactions\n")
    print("Each column uses all samples in that run. CPU ratios use process time. "
          "Wall ratios include time spent waiting for the shared host.\n")
    print("| Mix | C ms forward | C ms reverse | Prior/C forward | Prior/C reverse | Rust/C forward | Rust/C reverse | Rust/C CPU pooled |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|")
    for k in KINDS:
        a, b, times = forward[k, 128], backward[k, 128], rows[k, 128]["times"]
        cpu = median(x/y for x, y in zip(times["Rust"]["process_ns"], times["C_fresh"]["process_ns"], strict=True))
        print(f"| {k} | {ms(a):.3f} | {ms(b):.3f} | {ratio(a,'previous_fresh'):.2f}× "
              f"| {ratio(b,'previous_fresh'):.2f}× | {ratio(a):.2f}× | {ratio(b):.2f}× | {cpu:.2f}× |")
    print("\n## Work per 128-transaction block\n")
    print("| Mix | Calls | Syscalls | Writes | Distinct slots written | Events | Pair hits | Pair misses |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|")
    for k in KINDS:
        r = rows[k, 128]
        print(f"| {k} | {r['calls']:,} | {r['syscalls']:,} | {r['writes']:,} | {r['touched']:,} "
              f"| {r['events']:,} | {r['cache'][0]:,} | {r['cache'][1]:,} |")
    print("\n## Cross-frame sharing at 32 transactions\n")
    print("Both C paths use the immutable table. Plain disables cross-frame result sharing. "
          "Fresh begins each block with empty pair and component caches. Times are milliseconds.\n")
    print("| Mix | Prior plain | Plain | Prior/plain | Fresh | Plain/fresh | Rust/plain | Rust/fresh |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|")
    for (k, _), r in extra.items():
        print(f"| {k} | {ms(r,'previous_plain'):.3f} | {ms(r,'C_plain'):.3f} "
              f"| {ratio(r,'previous_plain','C_plain'):.2f}× | {ms(r):.3f} | {ratio(r,'C_plain'):.2f}× "
              f"| {ratio(r,'Rust','C_plain'):.2f}× | {ratio(r):.2f}× |")
    print("\n## Callgrind work counts\n")
    print("The probe counts guest instructions between entering and leaving the C transaction loop. "
          "Per-step counts divide by executed Cairo instructions.\n")
    print("| Mix | Tx | Prior Ir | Current Ir | Change | Prior Ir/step | Current Ir/step |")
    print("|---|---:|---:|---:|---:|---:|---:|")
    for pair, (k, n) in zip(read("instructions"), [("payments", 128), ("double", 32)], strict=True):
        r = rows[k, n]
        for probe in pair.values():
            for name in ("kind", "transactions", "steps", "receipts_sha256"):
                check(probe[name] == r[name], "different Callgrind workload")
            check(0 < probe["product"] + probe["equation"] + probe["syscall"] < probe["ir"], "counts")
        prior, current = pair["previous"]["ir"], pair["current"]["ir"]
        print(f"| {k} | {n} | {prior:,} | {current:,} | {100*(current/prior-1):+.1f}% "
              f"| {prior/r['steps']:.1f} | {current/r['steps']:.1f} |")
    original = read("legacy")["8"]
    check(original["traders"] == 32 and original["steps"] == 750496 and original["calls"] == 608
          and original["component_entries_per_side"] == 512 and original["first_batch_cache"] == [4867, 413]
          and len(original["C_components_fresh"]["wall_ns"]) == 10, "original trade workload")
    legacy = dict(times=original)
    arm = "C_components_fresh"
    hits = sum(x < 35000000 for x in clocks(legacy, arm))
    print("\n## Original 32-trade input\n")
    print("The original driver uses compact addresses and crosses into C for every transaction. "
          f"It took {ms(legacy,arm):.2f} ms with both caches cleared per batch and "
          f"{ms(legacy,'C'):.2f} ms without sharing. Rust took {ms(legacy,'Rust'):.2f} ms. "
          f"The paired speedup with fresh caches was {ratio(legacy,'Rust',arm):.2f}×. "
          f"{hits} of 10 C samples finished under 35 ms.")
    print("\n## Archived CPU replay by observed work\n")
    print("The four equal-sized groups rank the 100 blocks by visible steps. The final row covers only "
          "discarded frames. The visible and discarded transaction sets overlap. Times are milliseconds "
          "of warm CPU replay summed across each group, then median across samples.\n")
    print("| Frames | Blocks | Invokes | Steps per block | Total steps | C | Rust | Rust/C |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|")
    visible = archive("visible", read("visible"))
    for i in range(4):
        archived_row(f"Visible Q{i+1}", visible[25*i:25*(i+1)])
    archived_row("All visible", visible)
    archived_row("Discarded", archive("discarded", read("discarded")))


if __name__ == "__main__":
    render(Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).parent/"results/blocks")
