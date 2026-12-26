"""Check the pinned live report and recompute paired totals without network or VMs."""
from copy import deepcopy
from hashlib import sha256
import json
from pathlib import Path
from statistics import median

RESULTS = Path(__file__).resolve().parents[1] / "bench/perseverance/results"


def digest(value):
    return sha256((json.dumps(value, sort_keys=True, separators=(",", ":")) + "\n").encode()).hexdigest()


def require(ok, why):
    if not ok:
        raise ValueError(why)


def validate(report, meta, off=False):
    require(report["profile"] == "live-window/v3" and report["unit"] == "ns"
            and report["clock"] == "CLOCK_THREAD_CPUTIME_ID"
            and report["columns"] == ["c", "perseverance"], "wrong clock or profile")
    require(report["c_sha256"] == meta["binaries"]["libcvm.so"]
            and report["rust_sha256"] == meta["rust_binary"]
            and report["c_flags"] == meta["flags"], "engine changed between comparisons")
    require(report["cache"] == ("off" if off else "512 pairs per block") and report["openings"] ==
            "cbf239e88de22670d04e64d2e423c938e92c159f42cb6320e947ead918845838",
            "expected matched caches and authenticated openings")
    require(report["prepayment"] == dict(
        external=[], modes=dict(steps=324, sierra=49, mixed=1), vectors=374,
        sha256="85e239f4ca0d5490b5f1e2a026b5eebe835268c743f44479d3a41234f0432eea",
        totals=dict(l1_gas=0, l2_gas=1745175571, l1_data_gas=155968)), "pre-fee resources")
    require(report["totals"] == dict(events=1525, transactions=374, deployments=4, reverts=95,
            discarded=497, discarded_steps=484793, steps=4113856, frames=3837, syscalls=28468)
            and report["visible_call_resources"] == 3340
            and sum(report["syscalls"].values()) == 28468, "coverage")
    blocks = report["blocks"]
    require(len(blocks) == 100 and len(report["samples"]) == (1 if off else 5), "window size")
    totals = [[0, 0] for _ in report["samples"]]
    for height, block in enumerate(blocks, 20061000):
        e = block["evidence"]
        roots = block["roots"]
        require(roots["block"] == e["block"] == height, "block order")
        pairs = roots["transaction_roots"]
        require(len(pairs) == e["transactions"]
                and all(a[1] == b[0] for a, b in zip(pairs, pairs[1:])), "transaction boundaries")
        for key in ("c_cache", "rust_cache"):
            if off:
                require(e[key] is None, "unexpected reuse")
            else:
                require(e[key]["entries"] == 512 and e[key]["misses"] > 0, "inactive reuse")
        for total, pair in zip(totals, block["samples"], strict=True):
            require(len(pair) == 2 and all(type(t) is int and t > 0 for t in pair), "invalid clock")
            total[0] += pair[0]
            total[1] += pair[1]
    for key in ("steps", "transactions", "frames"):
        require(sum(b["evidence"][key] for b in blocks) == report["totals"][key], key)
    require(digest([b["roots"] for b in blocks]) ==
            "be924ee8b9dffd28f3b8c15e2dfc5e67b5ecb1f9dff7f4b75c15bcc887460bc6", "root commitments")
    require(digest([b["evidence"]["journal_sha256"] for b in blocks]) == report["journal_sha256"] ==
            "b8928275bd897d8070dbc58208b935b1d1523b33770b4268c54730af5fcf8e0e", "execution journal")
    require(totals == report["samples"] and
            median(r/c for c, r in totals) == report["paired_median"], "paired totals")


def synthetic(data, meta):
    base = RESULTS / "blocks"
    signed = json.loads((base / "signed.json").read_text())
    stamps = signed["digests"]
    require(stamps["c"] == data["c_sha256"] and stamps["rust"] == data["rust_sha256"]
            and stamps["classes"] == meta["classes"] and stamps["constants"] == data["constants"],
            "signed swap engines or fixtures")
    require(signed["journal"] == "e94e9e460f306a16a6d695177f6cca8ba1a1719e2a49a4bc743533a73b47d18a"
            and stamps["controls"] == "79cee0420c4fa8f2bc4edea8e6e92fb5bcd79cf244984216cd0709077d20e08b"
            and signed["totals"] == dict(steps=814280, validation_steps=23016, frames=672,
                                        syscalls=4944, writes=1408, events=256), "signed workload")
    samples = signed["samples"]
    require(len(samples) == 6 and all(0 < x < a and 0 < y < b for a, x, b, y in samples)
            and median(b/a for a, _, b, _ in samples) == signed["median_ratio"], "signed clocks")
    profile = json.loads((base / "profile.json").read_text())
    require(profile["binaries"] == meta["binaries"], "sampling build")
    rows = json.loads((base / "matched.json").read_text())["cases"]
    for k in ("payments", "swaps", "double"):
        case = profile["cases"][k]
        row, = [r for r in rows if r["kind"] == k and r["transactions"] == 128]
        require(case["receipts_sha256"] == row["receipts_sha256"]
                and all(type(x) is int and x > 0 for x in case["hits"].values())
                and sum(case["hits"].values()) >= 1000, "sampled workload")


def main():
    data = json.loads((RESULTS / "window.json").read_text())
    meta = json.loads((RESULTS / "blocks/matched.json").read_text())["meta"]
    validate(data, meta)
    synthetic(data, meta)
    validate(json.loads((RESULTS / "window-off.json").read_text()), meta, off=True)
    for path in (("prepayment", "external"), ("blocks", 0, "roots", "final_root"),
                 ("blocks", -1, "samples", 1, 0), ("blocks", 83, "evidence", "journal_sha256"),
                 ("paired_median",), ("rust_sha256",)):
        sample = deepcopy(data)
        row = sample
        for part in path[:-1]:
            row = row[part]
        row[path[-1]] = 0
        try:
            validate(sample, meta)
        except ValueError:
            continue
        raise AssertionError(path)
    print("100 live blocks, 374 fee vectors, shared binaries, root and journal digests and clocks passed")


if __name__ == "__main__":
    main()
