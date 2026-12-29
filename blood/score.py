"""Summarize a bench-suite directory. Optionally fail on any slower median."""
import argparse
import json
from pathlib import Path
from statistics import median
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent / "stack/modern"))
from prepare import HEIGHTS, same, unique
from report import comparable, group, verify_rotation
from verify_results import validate


def midpoint(values, count, label):
    samples = list(values)
    same(len(samples), count, label + " samples")
    if any(type(x) not in (int, float) or not 0 < x < float("inf") for x in samples):
        raise ValueError(f"invalid {label} measurement")
    return median(samples)


def score(directory, require_scale=False, require_rotation=False, require_both_c=False):
    require_scale = require_scale or require_rotation
    def read(name):
        return json.loads((directory / (name + ".json")).read_bytes(), object_pairs_hook=unique)

    chain = read("chain")
    isolated = read("isolated")
    same(isolated["heights"], list(HEIGHTS), "isolated heights")
    same([isolated[k] for k in ("complete", "transactions", "attempted", "verified")],
         [374] * 4, "isolated coverage")
    same(isolated["errors"], [], "isolated failures")
    process = read("process")
    for field in ("image_sha256", "outputs_sha256", "transactions", "blocks"):
        same(process[field], chain[field], "process " + field)
    worker = process["workers"]["current"]["binary_sha256"]
    if require_scale:
        same({1, 2, 4, 8} <= {s["width"] for name, s in process["workers"].items() if name != "baseline"},
             True, "process width coverage")
    for label, stats in process["workers"].items():
        if label != "baseline":
            same(stats["binary_sha256"], worker, "process binary")
        ns = midpoint((s["wall_ns"] for s in stats["samples"]), 6, label)
        rss = midpoint((s["peak_rss_kib"] for s in stats["samples"]), 6, label)
        same([ns, rss], [stats["median_wall_ns"], stats["median_peak_rss_kib"]], "process medians")
        print(f"Process {label} {ns / 1e6:.2f} ms, {rss / 1024:.2f} MiB peak RSS")

    losses = []

    def compare(label, blood, peer, time):
        if min(blood, time) <= 0:
            raise ValueError(f"invalid timing for {label}")
        if blood >= time:
            losses.append(f"{label} vs {peer} ({blood / time:.3f}x elapsed)")
        return blood < time

    primary = read("full-1")
    groups = [("", primary["blood_workers"])]
    groups.extend((path.name + "/", int(path.name[1:])) for path in sorted(directory.glob("w[1-8]")) if path.is_dir())
    widths = {n for _, n in groups}
    same(len(widths), len(groups), "duplicate worker groups")
    if require_scale:
        same({1, 4, 8} <= widths, True, "execution width coverage")
    sequence = {}
    for prefix, width in groups:
        print(f"Modern execution with {width} workers")
        for label, runs, rounds, warmup in (
                ("first", [read(f"{prefix}full-{i}") for i in range(1, 7)], 1, 0),
                ("repeated", [read(prefix + "warm-1"), read(prefix + "warm-2")], 5, 1)):
            same([run["order"] for run in runs], [1, 0] * (len(runs) // 2), "balanced engine order")
            for trial, run in enumerate(runs, 1):
                if width in (1, 4, 8) and "sequence" in run:
                    sequence[width, label, trial] = run["sequence"]
                same(run["blood_workers"], width, "worker budgets")
                validate(chain, run)
                same(run["environment"], primary["environment"], "peer builds and host")
                same(run["cpu"], primary["cpu"], "affinity")
                same(comparable(run), comparable(runs[0]), "incompatible trials")
                same((run["rounds"], run["warmup"]), (rounds, warmup), label)
                same(run["environment"]["binary_sha256"]["blood-vm"], worker, label)
            for key in ("singles", "mixed", "shared"):
                group(runs, key)
                times = {p: median(r[key][p + "_ns_median"] for r in runs) for p in ("blood", "c", "rust")}
                for peer in ("c", "rust"):
                    compare(f"modern {width}w {label} {key}", times["blood"], peer, times[peer])

    if require_rotation or (sequence and {1, 4, 8} <= widths):
        verify_rotation(sequence)
        print("Verified all 24 positions in the 1/4/8 worker rotation")

    def measured(name):
        data = read(name)
        same(data["binary_sha256"]["blood-vm"], worker, name)
        return data

    for name, count in (("genesis", 1588), ("signed3", 3), ("signed128", 128),
                        ("wide128", 128), ("signed512", 512)):
        data = measured(name)
        verified = data["verified"]
        if name == "genesis":
            same(data["c_worker"], "reused across heights and timed passes", "genesis C reuse")
            same([verified[k] for k in ("transactions", "roots", "blocks")], [count, 100, 100], name)
            key = "replay_ns_p50"
        else:
            same(verified["ledger"]["nonce"], count, name)
            key = "batch_ns_p50"
        times = {p: data["summary"][p][key] for p in ("blood", "c", "rust")}
        same((data["samples"], data["rounds_per_sample"]), (6, 3), name)
        for peer, reported in times.items():
            samples = []
            for run in data["runs"]:
                if name == "genesis":
                    rows = run[peer]["blocks_ns"]
                    for blocks in rows:
                        same(len(blocks), 100, "historical blocks")
                    ns = run[peer]["samples_ns"]
                    same(ns, [sum(b) for b in rows], "historical replay time")
                else:
                    ns = [r["ns"] for r in run[peer]]
                samples.append(midpoint(ns, 3, name))
            same(reported, midpoint(samples, 6, name), name + " median")
        print(name, *(f"{p} {ns / 1e6:.3f} ms" for p, ns in times.items()))
        for peer in ("c", "rust"):
            compare(name, times["blood"], peer, times[peer])

    large = measured("large")["workloads"]
    for kind in ("sum", "fib", "mul", "recur"):
        case = large[kind]
        same(case["steps_pc_segment_pc_offset_ap_fp_checksum"][0], 1_000_004, kind)
        times = {p: v["ns_per_step"]["p50"] for p, v in case["summary"].items()}
        for peer, reported in times.items():
            actual = midpoint((s[peer]["ns"] / 1_000_004 for s in case["samples"]), 6, kind)
            same(reported, actual, kind + " median")
        print(kind, *(f"{p} {ns:.2f} ns/step" for p, ns in times.items()))
        for peer in ("c-fast", "c-aot"):
            compare(kind, times["blood-fast"], peer, times[peer])

    cases = {f"{kind}-{mode}-{cache}"
             for kind in ("short", "recur", "mixed", "loop", "sum", "fib", "mul")
             for mode in ("plain", "trace", "proof", "padded")
             if kind not in ("short", "recur") or mode in ("plain", "trace")
             for cache in ("cold", "warm")}
    builds = None
    for outputs in ("return", "full"):
        data = measured("cpu-" + outputs)
        same(data["outputs"], outputs, "CPU output selection")
        same(set(data["cases"]), cases, "CPU coverage")
        engines = data["engines"]
        if builds is None:
            builds = engines, data["binary_sha256"]
        same((engines, data["binary_sha256"]), builds, "CPU builds across output modes")
        same(set(engines.values()), set(data["binary_sha256"]), "CPU binary coverage")
        same("c" in engines, "compact" in engines, "both optional C layouts")
        regular = [p for p in ("c-base", "c") if p in engines]
        if not regular or (require_both_c and len(regular) != 2):
            raise ValueError("missing C worker")
        if "c" in engines:
            same(engines["c"], engines["compact"], "compact peer")
            if "c-base" in engines:
                if data["binary_sha256"][engines["c-base"]] == data["binary_sha256"][engines["c"]]:
                    raise ValueError("expected independent C builds")
        wins = dict.fromkeys(("perseverance", *regular, "fastest C"), 0)
        for name in sorted(cases):
            row = data["cases"][name]
            times = {k: s["ns_step"] for k, s in row["summary"].items()}
            plain_or_trace = "-plain-" in name or "-trace-" in name
            expected = set(engines) if plain_or_trace else set(engines) - {"compact", "blood-before"}
            same(set(times), expected, "CPU workers for " + name)
            for run in row["runs"]:
                same(set(run), expected, "CPU trial workers for " + name)
            for peer, reported in times.items():
                actual = midpoint((r[peer][0] / row["calls"] for r in row["runs"]), 5, name)
                same(reported, actual / row["steps"], name + " median")
            peers = regular + (["compact"] if plain_or_trace and "compact" in engines else [])
            for peer in ["perseverance", *peers]:
                won = compare(f"{outputs} {name}", times["blood"], peer, times[peer])
                if peer in wins:
                    wins[peer] += won
            wins["fastest C"] += times["blood"] < min(times[k] for k in peers)
        print(outputs, *(f"lower than {p} in {n}/{len(cases)}" for p, n in wins.items()))
    return losses


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--require-parity", action="store_true", help="exit 1 for any slower workload")
    parser.add_argument("--require-scale", action="store_true",
                        help="require matched execution at 1/4/8 workers and process runs at 1/2/4/8")
    parser.add_argument("--require-rotation", action="store_true",
                        help="also require all 24 positions in the matched worker schedule")
    parser.add_argument("--require-both-c", action="store_true",
                        help="require the upstream C CPU and the separate regular/compact build")
    args = parser.parse_args()
    slower = score(args.directory, args.require_scale, args.require_rotation, args.require_both_c)
    print(f"{len(slower)} slower comparisons", *slower, sep="\n")
    raise SystemExit(int(args.require_parity and bool(slower)))
