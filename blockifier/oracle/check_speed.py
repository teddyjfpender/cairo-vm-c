"""Recompute the checked-in 100-block medians and paired ratios offline."""
from pathlib import Path
import json
from statistics import median

from acceptance import ROOT, check_window, require

HERE = Path(__file__).resolve().parent / "results/speed"


def load(filename):
    return json.loads((HERE / filename).read_bytes())


def check_score(data):
    require(data["trials"] == 3 and data["target"] == 10, "wrong gate")
    expected = {}
    for name in ("perseverance", "public"):
        fork = name == "perseverance"
        for width in (1, 4, "signed"):
            key = f"{name}-{width}"
            rows = data["observations"][key]
            if width == "signed":
                require(rows["chained_os"] is fork and not rows["rust_class_steps"] and
                        rows["bridge_sha256"] == data["sha256"][name]["bridge"] and
                        rows["cpu"] == data["cpus"][0], "wrong signed profile")
                case, = rows["cases"]
                require((case["count"], case["paid_reverts"]) == (128, 32), "signed batch")
                c, rust = (case["samples_ns"][k] for k in ("c", "rust"))
                require(rows["rounds"] == len(c) == len(rust) == 7 and
                        all(type(n) is int and n > 0 for n in c + rust), "signed samples")
                require(case["median_ns"] == dict(c=median(c), rust=median(rust)), "signed clocks")
            else:
                require(len(rows) == 3, "incomplete trials")
                c, rust = zip(*(check_window(row, fork, width) for row in rows))
            ratio = median(rust) / median(c)
            expected[key] = dict(c_ms=median(c)/1e6, rust_ms=median(rust)/1e6,
                                 speedup=ratio, above_target=ratio > data["target"])
            print(f"{key}   C {median(c)/1e6:.2f} ms   Rust {median(rust)/1e6:.2f} ms   {ratio:.2f}x")
    require(data["summary"] == expected, "wrong score")


def check_pairs(data, width):
    require(data["interleave"] and not data["rust_baseline"] and data["stream_classes"],
            "wrong paired execution profile")
    ref = data["reference"]
    require(ref["workers"] == width and ref["chained_os"] and
            (ref["first"], ref["last"], ref["classes"], ref["root"]) ==
            (20061000, 20061099, 75, ROOT) and
            (ref["SUCCEEDED"], ref["REVERTED"], ref["events"]) == (279, 95, 1525),
            "wrong paired window")
    pairs = data["pairs"]
    require(len(pairs) == 7, "missing pairs")
    for pair in pairs:
        for engine in ("baseline", "candidate"):
            result = pair[engine]
            times = result["block_ns"]
            require(len(times) == 100 and all(type(n) is int and n > 0 for n in times)
                    and sum(times) == result["total_ns"] and sorted(times)[94] == result["p95_ns"],
                    "wrong per-block observations")
    for key in ("total_ns", "p95_ns"):
        old, new = ([p[engine][key] for p in pairs] for engine in ("baseline", "candidate"))
        ratio = median(a/b for a, b in zip(old, new, strict=True))
        require(data["summary"][key] == dict(baseline=median(old), candidate=median(new),
                                            median_ratio=ratio), "wrong paired summary")
        print(f"C-to-C {width}   {key}   {ratio:.3f}x")


    old, new = ([p[engine] for p in pairs] for engine in ("baseline", "candidate"))
    wins = sum(a["total_ns"] > b["total_ns"] for a, b in zip(old, new, strict=True))
    speed = median(a["block_ns"][22] / b["block_ns"][22] for a, b in zip(old, new, strict=True))
    retries = [median(row["retries"] for row in engine) for engine in (old, new)]
    print(f"{wins}/7 total wins, retries {retries}, block 20061022 {speed:.3f}x")


def check_work(data):
    phases = ("validation", "execution", "transfer", "other")
    for width in (1, 4):
        for name in ("baseline", "candidate"):
            rows = data[f"{name}-{width}"]
            require(len(rows) == 5, "missing diagnostic runs")
            for r in rows:
                require(r["blocks"] == 100 and r["hashes"] >= 374 and
                        r["transfer"]["calls"] == 374 and
                        0 < r["hash_cpu_ns"] < r["cpu_ns"] and
                        all(0 <= r[k]["without_steps"] <= r[k]["calls"] for k in phases),
                        "incomplete diagnostic")
            vm = median(sum(r[k]["cpu_ns"] for k in phases)/r["cpu_ns"] for r in rows)
            hashing = median(r["hash_cpu_ns"]/r["cpu_ns"] for r in rows)
            calls = [median(r[k]["calls"] for r in rows) for k in phases]
            print(f"{name}-{width}   VM {vm:.1%}   hashes {hashing:.1%}   calls {calls}")


def check_replays(data):
    import mixed
    import followup

    early = data["genesis"]
    require((early["blocks"], early["roots"], early["transactions"], early["traced_transactions"],
             early["calls"], early["messages"]) == (146, 146, 4731, 4731, 9682, 1446),
            "incomplete historical replay")
    end = "0x5593d5f50c505fdc1d20808a4c5184facf60ea76b7aaa52d934a098a8f7ff7c"
    require(early["final_root"] ==
            "0x17b8eef8177b69a324c058ea3a0adbcaf19c4054b08397d37a78219ab9aacfe",
            "wrong historical root")

    def span(row, width, fork, expected):
        require((row["first"], row["last"], row["classes"], row["SUCCEEDED"],
                 row["REVERTED"], row["events"], row["root"]) == expected,
                "incomplete mainnet replay")
        require(row["workers"] == row["rust_workers"] == width and
                row["chained_os"] is fork and row["migration_checked"] is (width == 1) and
                ("additional_rust_reads" in row) == (width == 4), "wrong replay profile")
        c, = row["candidate_ns"]
        rust, = row["rust_ns"]
        require(type(c) is int and type(rust) is int and min(c, rust) > 0 and
                row["speedup"] == rust/c, "wrong replay clocks")
        return c, rust

    for width in (1, 4):
        span(data[f"continuation-{width}"], width, True,
             (20061000, 20061150, 81, 391, 104, 1936, mixed.ROOT))
        require(data[f"mixed-{width}"] == dict(block=20061151, classes=9, workers=width,
                legacy_classes=2, root=followup.ROOT, SUCCEEDED=2, events=14), "mixed block")
        span(data[f"followup-{width}"], width, True,
             (20061152, 20061199, 53, 112, 15, 612, end))
        for name, count in (("perseverance", 3), ("public", 1)):
            rows = data[f"{name}-{width}"]
            require(len(rows) == count, "missing connected replay")
            expected = (20061000, 20061199, 83, 505, 119, 2562, end)
            c, rust = zip(*(span(r, width, name == "perseverance", expected) for r in rows))
            print(f"200 blocks {name}-{width}   n={count}   C {median(c)/1e6:.2f} ms   "
                  f"Rust {median(rust)/1e6:.2f} ms   {median(rust)/median(c):.2f}x")
    print("346 distinct mainnet blocks, 5355 transactions")


if __name__ == "__main__":
    for file in ("gate.json", "gate-v0.json"):
        print(file)
        check_score(load(file))
    for w in (1, 4):
        check_pairs(load(f"paired-{w}.json"), w)
    check_work(load("work.json"))
    check_replays(load("replay.json"))
