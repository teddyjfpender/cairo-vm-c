"""Compact paired CPU timings without dropping evidence from the original reports.

Each compact row reuses the pinned non-timing evidence. Packing a new run
requires an exact round trip to the two raw harness outputs, including
every block's cache statistics, all transaction roots and signed controls.
"""
import argparse
from copy import deepcopy
from hashlib import sha256
import json
from pathlib import Path
import re
from statistics import median

RESULTS = Path(__file__).resolve().parent / "perseverance/results"
BASE = "145f5e062e90846724f171cc9437d8e52f79c3dd"
PROFILES = {"window": "window.json", "signed": "blocks/signed.json"}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(report):
    data = json.dumps(report, sort_keys=True, separators=(",", ":"), allow_nan=False)
    return sha256((data + "\n").encode()).hexdigest()


def load(path):
    def unique(pairs):
        obj = dict(pairs)
        require(len(obj) == len(pairs), "duplicate key")
        return obj
    return json.loads(Path(path).read_text(), object_pairs_hook=unique)


def references():
    return {key: load(RESULTS / path) for key, path in PROFILES.items()}


def valid_time(n):
    return type(n) is int and 0 < n < 2**64


def expand(row, cpu, refs):
    require(type(cpu) is int and cpu >= 0, "invalid affinity")
    require(re.fullmatch("[0-9a-f]{40}", row["commit"]), "invalid commit")
    require(re.fullmatch("[0-9a-f]{64}", row["library"]), "invalid library digest")
    raw = deepcopy(refs)
    w, s = raw["window"], raw["signed"]
    require(w["c_flags"] == s["flags"] and w["rust_sha256"] == s["digests"]["rust"],
            "different compiler or competitor")
    w["cpu"] = s["cpu"] = cpu
    w["c_sha256"] = s["digests"]["c"] = row["library"]
    n = len(row["blocks"][0])
    require(n >= 3 and len(w["blocks"]) == len(row["blocks"]) == 100, "partial window")
    totals = [[0, 0] for _ in range(n)]
    for block, clocks in zip(w["blocks"], row["blocks"], strict=True):
        block["samples"] = clocks
        for total, pair in zip(totals, clocks, strict=True):
            require(len(pair) == 2 and all(map(valid_time, pair)), "invalid block time")
            total[0] += pair[0]
            total[1] += pair[1]
    w["samples"] = totals
    w["paired_median"] = median(r/c for c, r in totals)
    s["samples"] = row["swaps"]
    require(len(s["samples"]) >= 6, "partial signed run")
    for a, x, b, y in s["samples"]:
        require(all(map(valid_time, (a, x, b, y))) and x < a and y < b, "invalid signed time")
    s["median_ratio"] = median(b/a for a, _, b, _ in s["samples"])
    require({key: digest(report) for key, report in raw.items()} == row["sha256"],
            "raw timing, workload, engine or evidence mismatch")
    return raw


def pack(commit, paths, cpu, refs):
    raw = {name: load(path) for name, path in zip(PROFILES, paths, strict=True)}
    w = raw["window"]
    row = dict(commit=commit, library=w["c_sha256"],
               blocks=[b["samples"] for b in w["blocks"]], swaps=raw["signed"]["samples"],
               sha256={key: digest(report) for key, report in raw.items()})
    require(expand(row, cpu, refs) == raw, "reports did not round trip")
    return row


def combine(commit, paths, cpu, refs):
    runs = [pack(commit, pair, cpu, refs) for pair in paths]
    tag = runs[0]["library"]
    for run in runs:
        require(run.pop("commit") == commit and run.pop("library") == tag,
                "different engines within one series")
    return dict(commit=commit, library=tag, batches=runs)


def unpack(series, cpu, refs):
    require(set(series) == {"commit", "library", "batches"} and series["batches"],
            "missing batch or unknown field")
    raw = []
    for batch in series["batches"]:
        require(set(batch) == {"blocks", "swaps", "sha256"}, "unknown batch field")
        row = dict(batch, commit=series["commit"], library=series["library"])
        raw.append(expand(row, cpu, refs))
    return raw


def native_refs(refs, clock):
    require(re.fullmatch("[0-9a-f]{64}", clock), "invalid clock shim")
    expected = deepcopy(refs)
    for report in expected.values():
        report["profile"] += "-native-clock"
        report["clock_sha256"] = clock
        report["boundary"] = "inside C and Rust, excluding each complete syscall callback"
    return expected


def diagnostic(data, refs):
    # Only the candidate has this optional runner. Its distinct labels
    # are part of the digest, so these clocks cannot enter the main series.
    series = data["native"]
    require(set(series) == {"clock", "row"}, "malformed diagnostic")
    row = series["row"]
    require(set(row) == {"commit", "library", "blocks", "swaps", "sha256"},
            "malformed diagnostic row")
    for key in ("commit", "library"):
        require(row[key] == data["after"][key], "different diagnostic build")
    return expand(row, data["cpu"], native_refs(refs, series["clock"]))


def validate(data):
    refs = references()
    require(data["profile"] == "class-loop/v1", "profile")
    require(set(data) - {"native"} == {"profile", "cpu", "rust", "before", "after"},
            "malformed comparison")
    base, candidate = data["before"], data["after"]
    require(base["commit"] == BASE and candidate["commit"] != BASE, "revision")
    require(base["library"] == refs["window"]["c_sha256"] == refs["signed"]["digests"]["c"]
            and base["library"] != candidate["library"], "library")
    require(data["rust"] == refs["window"]["rust_sha256"], "unexpected peer")
    reports = [unpack(x, data["cpu"], refs) for x in (base, candidate)]
    for before, after in zip(*reports, strict=True):
        for key in PROFILES:
            require(len(before[key]["samples"]) == len(after[key]["samples"]),
                    "unbalanced comparison")
    if "native" in data:
        diagnostic(data, refs)
    return reports


def paired(samples, key):
    if key == "execute":
        return [(a-x, b-y) for a, x, b, y in samples]
    if key == "validate":
        return [(x, y) for _, x, _, y in samples]
    return [(r[0], r[1 if key == "window" else 2]) for r in samples]


def timing_row(title, pairs):
    left, right = zip(*pairs, strict=True)
    ratios = [b/a for a, b in pairs]
    return (f"| {title} | {len(pairs)} | {median(left)/1e6:.3f} | {median(right)/1e6:.3f} "
            f"| {median(ratios):.3f}× | {min(ratios):.3f}–{max(ratios):.3f}× |")


def by_order(reports):
    lines = ["| Workload | Revision | C first | Perseverance first |",
             "| --- | --- | ---: | ---: |"]
    for key, label in (("window", "100 blocks"), ("signed", "32 signed swaps")):
        for name, series in zip(("Before", "After"), reports, strict=True):
            # Each driver restarts the alternation at the start of a batch.
            # The untimed signed warmup runs Perseverance first.
            ratios = [[], []]
            for batch in series:
                for i, (c, rust) in enumerate(paired(batch[key]["samples"], key)):
                    ratios[i % 2].append(rust/c)
            lines.append(f"| {label} | {name} | {median(ratios[0]):.3f}× | "
                         f"{median(ratios[1]):.3f}× |")
    return lines


def budget(series):
    lines = ["| Workload | C (ns/step) | Perseverance (ns/step) | 10× budget (ns/step) | "
             "C time to remove |",
             "| --- | ---: | ---: | ---: | ---: |"]
    for key, label in (("window", "100 blocks"), ("signed", "32 signed swaps")):
        steps = series[0][key]["totals"]["steps"]
        times = [p for batch in series for p in paired(batch[key]["samples"], key)]
        c, rust = zip(*times, strict=True)
        allowed = median(rust) / (10 * steps)
        # Find the uniform C reduction needed to bring the median paired
        # ratio to ten. The ratio of the two median clocks can differ.
        reduction = 1 - median(b/a for a, b in times)/10
        lines.append(f"| {label} | {median(c)/steps:.2f} | {median(rust)/steps:.2f} | "
                     f"{allowed:.2f} | {max(0, reduction):.1%} |")
    return lines


def density(reports):
    # Each group selects the same 25 heights across all runs. Sum clocks
    # within each sample first, so small blocks do not dominate the ratio.
    blocks = reports[0][0]["window"]["blocks"]
    order = sorted(range(100), key=lambda i: (blocks[i]["evidence"]["steps"], i))
    lines = ["| Steps per block | Transactions | Total steps | Before | After |",
             "| ---: | ---: | ---: | ---: | ---: |"]
    for start in range(0, 100, 25):
        ids = order[start:start+25]
        evidence = [blocks[i]["evidence"] for i in ids]
        steps = [x["steps"] for x in evidence]
        txs = sum(x["transactions"] for x in evidence)
        values = []
        for series in reports:
            ratios = []
            for batch in series:
                group = [batch["window"]["blocks"][i]["samples"] for i in ids]
                for run in zip(*group, strict=True):
                    c, rust = zip(*run, strict=True)
                    ratios.append(sum(rust)/sum(c))
            values.append(median(ratios))
        lines.append(f"| {min(steps):,}–{max(steps):,} | {txs} | {sum(steps):,} "
                     f"| {values[0]:.3f}× | {values[1]:.3f}× |")
    return lines


def table(data):
    reports = validate(data)
    lines = [
        "| Workload | Revision | Pairs | C median (ms) | Perseverance median (ms) | Paired median | Pair range |",
        "| --- | --- | ---: | ---: | ---: | ---: | ---: |",
    ]
    for key, label in (("window", "100 blocks"), ("signed", "32 signed swaps"),
                       ("validate", "Account validation only"), ("execute", "Execution after validation")):
        for name, report in zip(("before", "after"), reports, strict=True):
            source = "window" if key == "window" else "signed"
            samples = [pair for batch in report for pair in batch[source]["samples"]]
            lines.append(timing_row(f"{label} | `{data[name]['commit'][:8]}`", paired(samples, key)))
    lines += ["", "### Distance to 10×", "",
              "Times divide each engine's median by the full step count. The last column gives "
              "the uniform cut to C time needed for a median paired ratio of 10×, holding "
              "the peer fixed.", ""]
    lines += budget(reports[1])
    lines += ["", "### Paired medians by execution order", "",
              "Both drivers alternate which engine runs first. Order starts over for each batch.", ""]
    lines += by_order(reports)
    lines += ["", "### Mainnet by step count", "",
              "Each group contains 25 blocks ordered by Cairo steps, breaking ties by height. "
              "Each ratio uses the sum of the 25 clocks per engine, then the median over pairs.", ""]
    lines += density(reports)
    if "native" in data:
        raw = diagnostic(data, references())
        lines += ["", "### Separate native-clock diagnostic", "",
                  "| Workload | Pairs | C median (ms) | Perseverance median (ms) | Paired median | Pair range |",
                  "| --- | ---: | ---: | ---: | ---: | ---: |"]
        for key, label in (("window", "100 blocks"), ("signed", "32 signed swaps")):
            lines.append(timing_row(label, paired(raw[key]["samples"], key)))
    return "\n".join(lines)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--pack", nargs=5, metavar=("COMMIT", "OLD_WINDOW", "OLD_SIGNED",
                                              "NEW_WINDOW", "NEW_SIGNED"))
    p.add_argument("--batch", nargs=4, action="append", default=[],
                   metavar=("OLD_WINDOW", "OLD_SIGNED", "NEW_WINDOW", "NEW_SIGNED"),
                   help="another complete batch to include in order")
    p.add_argument("--native", nargs=2, metavar=("WINDOW", "SIGNED"),
                   help="separate candidate-only measurements using --native-clock")
    p.add_argument("--report", type=Path, default=RESULTS / "loop.json")
    args = p.parse_args()
    if args.pack:
        commit, *paths = args.pack
        refs = references()
        cpu = load(paths[0])["cpu"]
        batches = [paths] + args.batch
        data = dict(profile="class-loop/v1", cpu=cpu, rust=refs["window"]["rust_sha256"],
                    before=combine(BASE, [b[:2] for b in batches], cpu, refs),
                    after=combine(commit, [b[2:] for b in batches], cpu, refs))
        if args.native:
            clock = load(args.native[0])["clock_sha256"]
            row = pack(commit, args.native, cpu, native_refs(refs, clock))
            data["native"] = dict(clock=clock, row=row)
        output = table(data)
        with args.report.open("x") as f:
            json.dump(data, f, separators=(",", ":"))
            f.write("\n")
    else:
        if args.batch or args.native:
            p.error("--batch and --native require --pack")
        output = table(load(args.report))
    print(output)


if __name__ == "__main__":
    main()
