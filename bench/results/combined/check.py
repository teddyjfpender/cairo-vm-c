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
