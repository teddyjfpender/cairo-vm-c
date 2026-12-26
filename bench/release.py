"""Regenerate the published tables from the matched C and Rust observations."""
from hashlib import sha256
import json
from pathlib import Path

from report import read_suite, routes, rows
from targets import inputs, require, route_identity


ROOT = Path(__file__).resolve().parent / "results"
PGO = ("pgo-c89.json", "pgo-wide.json")
INDEX = {"cpu-ir.json", "archived-ir.json", "portable/manifest.json",
         "strict/manifest.json", "native/manifest.json", *PGO}


def load(name):
    return json.loads((ROOT / name).read_bytes())


def instruction_counts():
    cpu = load("cpu-ir.json")
    live = load("archived-ir.json")
    steps = sum(live["steps_by_frame"].values())
    require(steps == 9089, "unexpected archive step count")
    for phase in ("assigned", "deduction", "entry"):
        item = live[phase]
        require(item["steps"] == steps and item["ir_per_step"] == item["ir"] / steps, phase)
    for kind in ("fib", "mul", "sum", "recur"):
        for arm in ("ref", "fast", "aot"):
            item = cpu[kind][arm]
            n = 65004 if kind == "recur" else 65000
            require(item["steps"] == n and item["ir_per_step"] == item["ir"] / n, kind)


def read():
    index = load("profiles.json")
    require(set(index["sha256"]) == INDEX, "incomplete measurement index")
    for name in INDEX:
        observed = sha256((ROOT / name).read_bytes()).hexdigest()
        require(index["sha256"][name] == observed, f"digest mismatch for {name}")
    instruction_counts()
    suites = {}
    first = None
    for build in ("portable", "strict", "native"):
        meta, data = read_suite(ROOT / build)
        work = inputs(meta, data)
        require(work["samples"] == index["samples"] == 20, "sample count mismatch")
        if first is None:
            first = work
        require(work == first, "workload mismatch across builds")
        suites[build] = {(n, a): values for n, a, *values in rows(meta, data)}
    strict = load("strict/manifest.json")
    native = load("native/manifest.json")
    for key in ("rust_live", "rust_cpu", "rust_assigned"):
        require(native["files_sha256"][key] == strict["files_sha256"][key],
                f"unexpected compiler comparison for {key}")
    for name in PGO:
        data = load(name)
        require(route_identity(data) == first["swaps"], "profile workload mismatch")
        suites[name] = {(n, a): v for n, a, *v in routes("swaps", data, index["samples"])}
    require(len({index["profiles"][k]["rust_sha256"] for k in PGO}) == 1,
            "different profiled Rust peers")
    return suites


def table(suites, choices):
    print("| Build | Workload | Unit | C p50 | C p95 | Rust p50 | Speedup |")
    print("| --- | --- | --- | ---: | ---: | ---: | ---: |")
    for build, label, key, arm in choices:
        unit, mid, p95, rust, speed, _ = suites[build][key, arm]
        print(f"| {build.removesuffix('.json')} | {label} | {unit} | {mid:.3f} | "
              f"{p95:.3f} | {rust:.3f} | {speed:.2f}× |")


def main():
    suites = read()
    print("# Results from the archived samples\n")
    print("Run `python3 -B bench/release.py` from `cairo-vm-c/` to regenerate this file.")
    print("See [the measurement notes](README.md) for the timing and cache boundaries.")
    print("\n## Distinct payment pairs\n")
    table(suites, [(build, asset + label, name, arm)
                   for build in ("portable", "strict", "native")
                   for asset, name in (("OpenZeppelin", "oz-unique"), ("STRK", "strk-unique"))
                   for label, arm in (("", "C"), (" with selector", "C_public_selector"))])
    print("\n## Thirty-two serial two-hop trades across eight routes\n")
    table(suites, [(build, label, "swaps/8", arm)
                   for build in suites
                   for label, arm in (("No shared results", "C"),
                                      ("Empty pair cache", "C_fresh"),
                                      ("Empty pair and component caches", "C_components_fresh"))])
    print("\n## Frequency of meeting the trade goals\n")
    print("Each row uses 20 paired eight-route samples with both caches cleared inside")
    print("the timer. The final column assumes a uniform reduction in C elapsed time")
    print("with all Rust timings fixed. The threshold is a 10× median paired ratio.\n")
    print("| Build | Faster than Rust | Under 35 ms | At least 10× | Further C time reduction |")
    print("| --- | ---: | ---: | ---: | ---: |")
    for build, table_rows in suites.items():
        data = load(build if build in PGO else build + "/swaps.json")["8"]
        c = data["C_components_fresh"]["wall_ns"]
        rust = data["Rust"]["wall_ns"]
        pairs = list(zip(c, rust, strict=True))
        faster = sum(t < r for t, r in pairs)
        fast = sum(t < 35000000 for t in c)
        ten = sum(10*t <= r for t, r in pairs)
        ratio = table_rows["swaps/8", "C_components_fresh"][4]
        print(f"| {build.removesuffix('.json')} | {faster} | {fast} | {ten} | "
              f"{max(0, 100-10*ratio):.1f}% |")
    print("\n## Other workloads in the portable build\n")
    table(suites, [("portable", *x) for x in [
        ("Fused additions", "sum", "fast"), ("Fibonacci", "fib", "fast"),
        ("Multiplication", "mul", "fast"), ("Compiled recurrence", "recur", "fast"),
        ("Signed Argent sequence", "signed", "C"),
        ("Trades via account", "account/8", "C_components_fresh"),
        ("64 alternating trades", "alternating/8", "C_components_fresh"),
        ("Assigned visible frames", "visible", "untraced"),
        ("Assigned visible frames with trace", "visible", "traced"),
        ("Assigned discarded frames", "discarded", "untraced"),
        ("Assigned discarded frames with trace", "discarded", "traced")]])


if __name__ == "__main__":
    main()
