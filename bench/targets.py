"""Compare complete measurements on identical work and show the distance to 10x."""
import argparse
import json
from pathlib import Path

from report import NAMES, read_suite, routes, rows


def require(ok, detail):
    if not ok:
        raise ValueError(detail)


def route_identity(groups):
    return {paths: {key: value for key, value in item.items()
                    if not (isinstance(value, dict) and "wall_ns" in value)}
            for paths, item in groups.items()}


def inputs(meta, data):
    """Keep immutable inputs and work counts. Omit timings and compiler variants."""
    require(set(data) == NAMES, "targets require the complete suite")
    keep = {}
    for key in ("processor", "arch", "cpu", "rust_lock_sha256", "steps", "repeats", "samples"):
        keep[key] = meta[key]
    binaries = {"speed", "real", "rust_cpu", "rust_assigned", "rust_live", "meter",
                "routes", "library"}
    keep["fixtures"] = {k: v for k, v in meta["files_sha256"].items() if k not in binaries}
    keep["cpu_cases"] = {kind: item["steps_pc_segment_pc_offset_ap_fp_checksum"]
                         for kind, item in data["cpu"]["workloads"].items()}
    keep["live"] = {k: (item["steps"], item["cache_first"], item["cache_second"])
                    for k, item in data["live"].items()}
    keep["signed"] = {k: data["signed"][k] for k in ("stages", "transaction_hash", "fee_fri")}
    for key in ("swaps", "account", "alternating"):
        keep[key] = route_identity(data[key])
    for key in ("strk-unique", "strk-chain", "oz-unique", "oz-chain"):
        keep[key] = {k: data[key][k] for k in ("seed", "payments", "mode", "batches", "asset")}
    for key in ("visible", "discarded"):
        keep[key] = {k: data[key][k] for k in ("inputs_sha256", "steps", "frames", "scope")}
    core = data["swaps"]["8"]
    require(core["traders"] == 32 and not core["alternate"] and not core["account"] and
            core["calls"] == 608 and core["steps"] == 750496, "unexpected main swap workload")
    return keep


def evaluate(table):
    for name, engine, unit, mid, _, _, ratio, _ in table:
        # Display optional arms explicitly. A warm identical-input result
        # or a load-inclusive ratio cannot satisfy the fresh-input goal.
        if name in ("strk-unique", "oz-unique") and engine in ("C", "C_public_selector"):
            limit = 80
        elif name == "swaps/8" and engine in ("C", "C_fresh", "C_components_fresh"):
            limit = 35
        elif (name == "signed" and engine == "C" or
              name in ("visible", "discarded") and engine == "untraced" or
              name == "recur" and engine == "fast"):
            limit = None
        else:
            continue
        yield name, engine, unit, mid, ratio, limit


def show(title, table):
    print(title)
    print("workload        engine               unit         C p50   Rust/C   10x   absolute")
    for name, arm, unit, mid, ratio, limit in evaluate(table):
        absolute = "-" if limit is None else f"{'pass' if mid < limit else 'miss'} <{limit}"
        print(f"{name:<15} {arm:<20} {unit:<8} {mid:9.3f}  {ratio:6.2f}x   "
              f"{'pass' if ratio >= 10 else 'miss'}  {absolute}")
    print()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("suites", type=Path, nargs="+")
    p.add_argument("--pgo", type=Path, action="append", default=[], help="profiled swap JSON")
    args = p.parse_args()
    expected = None
    tables = []
    for path in args.suites:
        meta, data = read_suite(path)
        observed = inputs(meta, data)
        if expected is None:
            expected = observed
        else:
            differences = [k for k, v in observed.items() if expected[k] != v]
            require(not differences, f"{path} has different work in {differences}")
        tables.append((path, list(rows(meta, data))))
    for path in args.pgo:
        report = json.loads(path.read_bytes())
        require(route_identity(report) == expected["swaps"], f"{path} has different swaps")
        tables.append((path, list(routes("swaps", report, expected["samples"]))))
    for name, table in tables:
        show(name, table)


if __name__ == "__main__":
    main()
