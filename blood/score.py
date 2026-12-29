"""Summarize a bench-suite directory. Optionally fail on any slower median."""
import argparse
import json
from pathlib import Path
from statistics import median
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent / "stack/modern"))
from prepare import HEIGHTS, same, unique
from report import comparable, group
from verify_results import validate


def score(directory):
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
    for label, stats in process["workers"].items():
        ns = median(s["wall_ns"] for s in stats["samples"])
        rss = median(s["peak_rss_kib"] for s in stats["samples"])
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
    for prefix, width in groups:
        print(f"Modern execution with {width} workers")
        for label, runs, rounds, warmup in (
                ("first", [read(f"{prefix}full-{i}") for i in range(1, 7)], 1, 0),
                ("repeated", [read(prefix + "warm-1"), read(prefix + "warm-2")], 5, 1)):
            same([run["order"] for run in runs], [1, 0] * (len(runs) // 2), "balanced engine order")
            for run in runs:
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
        print(name, *(f"{p} {ns / 1e6:.3f} ms" for p, ns in times.items()))
        for peer in ("c", "rust"):
            compare(name, times["blood"], peer, times[peer])

    large = measured("large")["workloads"]
    for kind in ("sum", "fib", "mul", "recur"):
        case = large[kind]
        same(case["steps_pc_segment_pc_offset_ap_fp_checksum"][0], 1_000_004, kind)
        times = {p: v["ns_per_step"]["p50"] for p, v in case["summary"].items()}
        print(kind, *(f"{p} {ns:.2f} ns/step" for p, ns in times.items()))
        for peer in ("c-fast", "c-aot"):
            compare(kind, times["blood-fast"], peer, times[peer])

    cases = {f"{kind}-{mode}-{cache}"
             for kind in ("short", "recur", "mixed", "loop", "sum", "fib", "mul")
             for mode in ("plain", "trace", "proof", "padded")
             if kind not in ("short", "recur") or mode in ("plain", "trace")
             for cache in ("cold", "warm")}
    for outputs in ("return", "full"):
        data = measured("cpu-" + outputs)
        same(data["outputs"], outputs, "CPU output selection")
        same(set(data["cases"]), cases, "CPU coverage")
        wins = dict.fromkeys(("perseverance", "c", "fastest C"), 0)
        for name in sorted(cases):
            row = data["cases"][name]
            times = {k: s["ns_step"] for k, s in row["summary"].items()}
            peers = ["c", "compact"] if "-plain-" in name or "-trace-" in name else ["c"]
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
    args = parser.parse_args()
    slower = score(args.directory)
    print(f"{len(slower)} slower comparisons", *slower, sep="\n")
    raise SystemExit(int(args.require_parity and bool(slower)))
