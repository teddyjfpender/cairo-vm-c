"""Check a suite manifest and recompute the timing table from its raw samples."""
import argparse
from hashlib import sha256
import json
from math import ceil, isfinite
from pathlib import Path
from statistics import median


NAMES = {"cpu", "live", "signed", "swaps", "account", "alternating", "visible", "discarded",
         "oz-unique", "oz-chain", "strk-unique", "strk-chain"}


def read_suite(directory):
    meta = json.loads((directory / "manifest.json").read_bytes())
    hashes = meta["results_sha256"]
    if not hashes or not set(hashes) <= NAMES:
        raise ValueError("empty or unknown suite")
    n = meta["samples"]
    if type(n) is not int or not 1 <= n <= 1000:
        raise ValueError("invalid sample count")
    data = {}
    for name, expected in hashes.items():
        raw = (directory / (name + ".json")).read_bytes()
        if sha256(raw).hexdigest() != expected:
            raise ValueError("report digest mismatch for " + name)
        data[name] = json.loads(raw)
    return meta, data


def check(values, n):
    if len(values) != n or not all(type(t) in (int, float) and t > 0 and isfinite(t)
                                   for t in values):
        raise ValueError(f"expected {n} positive finite timings")


def row(name, engine, unit, scale, c, rust, n, inclusive=None, paired=True):
    check(c, n)
    check(rust, n)
    if inclusive is not None:
        check(inclusive, n)
    def ratio(baseline):
        if not paired:
            return median(baseline) / median(c)
        return median(r / t for r, t in zip(baseline, c, strict=True))
    return (name, engine, unit, median(c)/scale, sorted(c)[ceil(.95*n)-1]/scale,
            median(rust)/scale, ratio(rust), ratio(inclusive) if inclusive else None)


def entries(name, x, arms, n, unit="ms", scale=1e6, paired=False):
    for arm in arms:
        yield row(name, arm, unit, scale, x[arm]["wall_ns"], x["Rust"]["wall_ns"], n,
                  x["Rust_with_load"]["wall_ns"], paired)


def routes(name, report, n):
    for paths, batch in report.items():
        if not batch.get("rotating_order"):
            raise ValueError("expected interleaved batches")
        yield from entries(f"{name}/{paths}", batch,
                           ("C", "C_fresh", "C_components_fresh", "C_repeat"), n, paired=True)


def rows(meta, data):
    n = meta["samples"]
    if "cpu" in data:
        for kind, item in data["cpu"]["workloads"].items():
            steps = item["steps_pc_segment_pc_offset_ap_fp_checksum"][0]
            samples = item["samples"]
            expected = meta["steps"]
            if kind == "recur":
                expected -= (expected-4) % 8
            if steps != expected:
                raise ValueError("inconsistent step count")
            for engine in ("ref", "fast", "aot"):
                yield row(kind, engine, "ns/step", steps, [s[engine]["ns"] for s in samples],
                          [s["rust"]["ns"] for s in samples], n)
    if "live" in data:
        for name, item in data["live"].items():
            if item["repeats"] != meta["repeats"]:
                raise ValueError("inconsistent repeat count")
            yield from entries(name, item, ("C", "C_cold_cache", "C_warm_cache"), n, "us", 1e3)
    if "signed" in data:
        yield from entries("signed", data["signed"], ("C",), n)
    for name in ("oz-unique", "strk-unique", "oz-chain", "strk-chain"):
        if name in data:
            item = data[name]
            if item["payments"] != 64 or len(item["batches"]) != n:
                raise ValueError("inconsistent payment count")
            yield from entries(name, item, ("C", "C_fresh", "C_public_selector"), n,
                               "us/pay", 64e3, paired=True)
    for name in ("swaps", "account", "alternating"):
        if name in data:
            yield from routes(name, data[name], n)
    for name in ("visible", "discarded"):
        if name in data:
            if data[name]["clock"] != "CLOCK_THREAD_CPUTIME_ID":
                raise ValueError("unexpected clock")
            for arm in ("untraced", "traced"):
                item = data[name][arm]
                yield row(name, arm, "CPU ms", 1e6, item["c"], item["rust"], n, paired=False)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("suite", type=Path, nargs="+")
    args = p.parse_args()
    for path in args.suite:
        meta, data = read_suite(path)
        table = list(rows(meta, data))
        print(f"{path}   {meta['processor']}   {meta['samples']} samples")
        print(f"{'workload':<15} {'engine':<19} {'unit':<8} {'C p50':>10} {'C p95':>10} "
              f"{'Rust p50':>10} {'Rust/C':>8} {'incl/C':>8}")
        for name, engine, unit, c, tail, rust, ratio, inclusive in table:
            extra = f"{inclusive:7.2f}x" if inclusive is not None else "       -"
            print(f"{name:<15} {engine:<19} {unit:<8} {c:10.3f} {tail:10.3f} "
                  f"{rust:10.3f} {ratio:7.2f}x {extra}")
        print()


if __name__ == "__main__":
    main()
