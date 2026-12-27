"""Recompute the reported block statistics from the archived per-height samples."""
import json
import gzip
from hashlib import sha256
from pathlib import Path
from statistics import median


HERE = Path(__file__).resolve().parent
ROOT = "0x79aa40da8f9137d1225175322016328723d5b3dae2b584b9c107c491f45777c"


def require(ok, detail):
    if not ok:
        raise ValueError(detail)


def check(path, workers, pairs):
    data = json.loads(path.read_text())
    expected = dict(first=20061000, last=20061099, classes=75, SUCCEEDED=279,
                    REVERTED=95, events=1525, root=ROOT, workers=workers, chained_os=False)
    for k, v in expected.items():
        require(data["reference"][k] == v, (path, k))
    require(len(data["pairs"]) == pairs, (path, "pair count"))
    require(len(set(data["sha256"].values())) == 2, (path, "identical binaries"))
    sides = ["baseline", "candidate"]
    for i, row in enumerate(data["pairs"]):
        require(list(row) == sides[::(-1 if i % 2 else 1)], (path, i, "run order"))
        for name, result in row.items():
            ns = result["block_ns"]
            require(len(ns) == 100 and all(type(t) is int and t > 0 for t in ns),
                    (path, i, name, "samples"))
            require(result["total_ns"] == sum(ns), (path, i, name, "total"))
            require(result["p95_ns"] == sorted(ns)[94], (path, i, name, "p95"))
    for metric in ("total_ns", "p95_ns"):
        stats = {k: median(p[k][metric] for p in data["pairs"]) for k in sides}
        ratios = [p["baseline"][metric] / p["candidate"][metric] for p in data["pairs"]]
        stats["median_ratio"] = median(ratios)
        require(stats == data["summary"][metric], (path, metric, stats))
        print(path.name, metric, "%.2f -> %.2f ms, %.3fx (%.3f..%.3f), %d/%d faster" %
              (stats["baseline"]/1e6, stats["candidate"]/1e6, median(ratios),
               min(ratios), max(ratios), sum(r > 1 for r in ratios), pairs))
    return data["sha256"]


def check_vm():
    rows = [json.loads(line) for line in (HERE / "vm.jsonl").read_text().splitlines()]
    require(len(rows) == 4, "missing VM pair")
    pairs, report = rows[:-1], rows[-1]
    digest = "b8928275bd897d8070dbc58208b935b1d1523b33770b4268c54730af5fcf8e0e"
    for i, (a, b) in enumerate(pairs):
        require(a["binary"] != b["binary"], "same VM on both sides")
        for j, entry in enumerate((a, b)):
            require(entry["roots"] == (i == 0), "root check missing")
            require(entry["journal"] == digest, "journal changed")
            require(entry["binary"] == pairs[0][j]["binary"], "VM changed")
    for key in ("native", "host_cpu", "host_wall"):
        require(report[key] == median(a[key] / b[key] for a, b in pairs), key)
        print(key, "median paired speedup %.3fx" % report[key])


def check_public():
    data = json.loads((HERE / "public-window.json").read_text())
    require(data["rust"] == "0.21.0-rc.1" and data["vm"] == "3.2.0", "public versions")
    require(len(data["runs"]) == 7, "public pair count")
    expected = dict(first=20061000, last=20061099, classes=75, SUCCEEDED=279,
                    REVERTED=95, events=1525, root=ROOT, workers=1, rust_workers=1,
                    chained_os=False, migration_checked=False, last_round_retries=0)
    ratios = []
    for i, row in enumerate(data["runs"]):
        for key, value in expected.items():
            require(row[key] == value, ("public", i, key))
        rust, = row["rust_ns"]
        c, = row["candidate_ns"]
        require(all(type(t) is int and t > 0 for t in (rust, c)), ("public", i))
        require(row["rust_ms"] == rust / 1e6 and row["median_ms"] == c / 1e6,
                ("public times", i))
        require(row["speedup"] == rust / c, ("public ratio", i))
        ratios.append(rust / c)
    print("public Rust %.2f -> %.2f ms, %.3fx (%.3f..%.3f)" %
          (median(r["rust_ms"] for r in data["runs"]),
           median(r["median_ms"] for r in data["runs"]),
           median(ratios), min(ratios), max(ratios)))

    signed = json.loads((HERE / "signed.json").read_text())
    require(signed["rounds"] == 7 and not signed["rust_class_steps"]
            and not signed["chained_os"], "signed configuration")
    require(signed["bridge_sha256"] == data["binaries"]["bridge"], "signed bridge")
    for name in ("account", "token"):
        source = HERE.parents[2] / "blockifier" / "signed" / (name + ".casm.json.gz")
        digest = sha256(gzip.decompress(source.read_bytes())).hexdigest()
        require(signed[name + "_sha256"] == digest, ("signed fixture", name))
    require([r["count"] for r in signed["cases"]] == [4, 32, 128], "signed counts")
    for row in signed["cases"]:
        require(row["paid_reverts"] == row["count"] // 4, "signed reverts")
        times = {}
        for side in ("rust", "c"):
            ns = row["samples_ns"][side]
            require(len(ns) == 7 and all(type(t) is int and t > 0 for t in ns),
                    ("signed samples", side))
            times[side] = median(ns)
        ratio = times["rust"] / times["c"]
        require(row["median_ns"] == times and row["speedup"] == ratio, "signed medians")
        print("signed %d: %.2f -> %.2f ms, %.3fx" %
              (row["count"], times["rust"]/1e6, times["c"]/1e6, ratio))


def acceptance(path):
    """Recompute each Rust comparison, including rows below the goal."""
    report = json.loads(path.read_text())
    require(report["target"] == 10 and report["trials"] == 3, "acceptance criteria")
    cpus, ids = report["cpus"], report["sha256"]
    require(len(set(cpus)) == len(cpus) == 4, "affinity")
    require(set(ids) == {"public", "perseverance"}, "Rust profiles")
    for exe in ("fees", "bridge", "window_rust"):
        require(len({ids[tag][exe] for tag in ids}) == 2, ("same executable", exe))
        for group in ids.values():
            require(len(bytes.fromhex(group[exe])) == 32, "missing executable digest")
    obs, summary = report["observations"], report["summary"]
    require(set(obs) == set(summary) and len(obs) == 6, "missing comparison")
    for tag in ids:
        fork = tag == "perseverance"
        for width in (1, 4):
            key = f"{tag}-{width}"
            require(len(obs[key]) == 3, (key, "trials"))
            for row in obs[key]:
                expected = dict(first=20061000, last=20061099, classes=75, SUCCEEDED=279,
                                REVERTED=95, events=1525, root=ROOT, workers=width,
                                rust_workers=width, chained_os=fork, migration_checked=width == 1)
                require(all(row[k] == v for k, v in expected.items()), (key, "window"))
                require(("additional_rust_reads" in row) == (width == 4) and
                        "captures" not in row and "capture_verification_only" not in row,
                        (key, "read audit or timer"))
                for height, audit in row.get("additional_rust_reads", {}).items():
                    delta, = audit
                    require(20061000 <= int(height) <= 20061099 and len(delta) == 4 and
                            all(type(n) is int and n >= 0 for n in delta) and any(delta),
                            (key, "read counts"))
                rust, = row["rust_ns"]
                c, = row["candidate_ns"]
                require(all(type(t) is int and t > 0 for t in (c, rust)), (key, "times"))
                require(row["rust_ms"] == rust/1e6 and row["median_ms"] == c/1e6
                        and row["speedup"] == rust/c, (key, "row statistics"))
            compare_summary(summary[key], key, [r["candidate_ns"][0] for r in obs[key]],
                            [r["rust_ns"][0] for r in obs[key]])
        key = tag + "-signed"
        signed = obs[key]
        require(signed["chained_os"] is fork and not signed["rust_class_steps"] and
                signed["rounds"] == 7 and signed["cpu"] == cpus[0] and
                signed["bridge_sha256"] == ids[tag]["bridge"], (key, "profile"))
        for name in ("account", "token"):
            source = HERE.parents[2] / "blockifier" / "signed" / (name + ".casm.json.gz")
            require(sha256(gzip.decompress(source.read_bytes())).hexdigest()
                    == signed[name + "_sha256"], (key, name))
        case, = signed["cases"]
        require(case["count"] == 128 and case["paid_reverts"] == 32, (key, "batch"))
        samples = case["samples_ns"]
        for side in ("c", "rust"):
            ns = samples[side]
            require(len(ns) == 7 and all(type(t) is int and t > 0 for t in ns), (key, side))
            require(median(ns) == case["median_ns"][side], (key, "median"))
        compare_summary(summary[key], key, samples["c"], samples["rust"])
        require(case["speedup"] == summary[key]["speedup"], (key, "signed speedup"))
    return ids


def compare_summary(row, key, c_ns, rust_ns):
    c, rust = median(c_ns), median(rust_ns)
    require(row == dict(c_ms=c/1e6, rust_ms=rust/1e6, speedup=rust/c, above_target=rust/c > 10),
            (key, "threshold or summary changed"))
    print(key, "%.2f -> %.2f ms, %.3fx" % (rust/1e6, c/1e6, rust/c))


def check_round(start):
    folder = HERE / "round2"
    candidates = set()
    profiles = []
    for build in ("stack", "session"):
        print("Checking", build)
        pair = []
        for width in (1, 4):
            path = folder / f"{build}-{width}.json"
            row = json.loads(path.read_text())
            require(row["interleave"] and not row["rust_baseline"], "C profile")
            pair.append(check(path, width, 7))
        require(pair[0] == pair[1] and pair[0]["baseline"] == start, "C binaries")
        candidates.add(pair[0]["candidate"])
        profiles.append(acceptance(folder / f"{build}-rust.json"))
    require(len(candidates) == 2, "same C candidate")
    for tag in profiles[0]:
        for name in ("window_rust", "bridge", "fees"):
            require((profiles[0][tag][name] == profiles[1][tag][name]) == (name == "fees"),
                    (tag, "check linked binaries", name))


def main():
    check_public()
    check_vm()
    serial = check(HERE / "serial.json", 1, 7)
    parallel = check(HERE / "parallel.json", 4, 7)
    require(serial == parallel, "mismatched executables")
    late = check(HERE / "late-serial.json", 1, 5)
    require(late == check(HERE / "late-parallel.json", 4, 5), "mismatched late baseline")
    require(late == check(HERE / "alternating.json", 1, 9), "wrong interleaved binaries")
    require(json.loads((HERE / "alternating.json").read_text())["interleave"], "order")
    require(late["candidate"] == serial["candidate"], "candidate changed")
    require(late["baseline"] != serial["baseline"], "baseline unchanged")

    final = check(HERE / "final-serial.json", 1, 7)
    require(final == check(HERE / "final-parallel.json", 4, 7), "final C binaries")
    require(final["baseline"] == serial["baseline"], "original C baseline changed")
    require(final["candidate"] != serial["candidate"], "missing final merge")
    check_round(final["candidate"])
    public = check(HERE / "final-public.json", 1, 7)
    reference = json.loads((HERE / "public-window.json").read_text())["binaries"]
    require(public["baseline"] == reference["window_rust"], "standalone Rust binary")
    require(public["candidate"] == final["candidate"], "wrong final candidate")
    for name in ("serial", "parallel", "public"):
        row = json.loads((HERE / f"final-{name}.json").read_text())
        require(row["interleave"], (name, "expected interleaving"))
        require(row.get("rust_baseline", False) == (name == "public"), (name, "profile"))


if __name__ == "__main__":
    main()
