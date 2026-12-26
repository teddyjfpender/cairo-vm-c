"""Compare live C and Rust v4 contract frames from raw calldata and local state."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import statistics
import subprocess

from frames import Frame, GAS, ROOT, check, hexes, workloads
from native import Native, free_table, measure, new_table


def inputs(args):
    for item in workloads(args.fixtures):
        yield item
        name, _, call, storage, tx = item
        if args.openzeppelin and name == "strk":
            # Alternative contract implementation, same calldata and prestate.
            contract = json.loads(args.openzeppelin.read_bytes())
            wire = json.dumps(contract, sort_keys=True, separators=(",", ":")).encode()
            check(hashlib.sha256(wire).hexdigest() ==
                  "f6911aea58ae64a6c4764e88a3b4cb753eb13b294fbb6a0aa2f8128c33c827b8",
                  "unexpected OpenZeppelin CASM image")
            yield "oz-transfer", contract, call, storage, tx


def rust_run(binary, casm, call, storage, frame, samples, repeats):
    raw = frame.scenario(raw=True)
    # ABI and class only. The Rust host must decide every hint, syscall and
    # builtin output, and discover the number of steps without using a trace.
    del raw["steps"]
    raw.update(builtins=frame.builtins, hints=casm["hints"],
               storage=[[str(k), str(v)] for k, v in sorted(storage.items())],
               info=[str(int(call[k], 16)) for k in
                     ("caller_address", "contract_address", "entry_point_selector")],
               samples=samples, repeats=repeats)
    result = subprocess.check_output([binary], input=json.dumps(raw) + "\n",
                                     text=True, timeout=300)
    return json.loads(result)


def verify(rust, frame):
    check(rust["registers"] == frame.rows, "Rust register trace")
    for i, (got, want) in enumerate(zip(rust["data"], frame.data, strict=True), 1):
        if got != want:
            for j, (a, b) in enumerate(zip(got, want)):
                check(a == b, ("Rust cell", i, j, a, b))
            raise ValueError(("Rust segment length", i, len(got), len(want)))
    check(int(rust["gas"]) == GAS - frame.gas_spent, "Rust gas")
    check(list(map(int, rust["output"])) == hexes(frame.call["result"]), "Rust result")
    events = [(list(map(int, k)), list(map(int, d))) for k, d in rust["events"]]
    check(events == frame.events, "Rust events")
    writes = [(int(k), int(v)) for k, v in rust["writes"]]
    expected = [(j["request"][3], j["request"][4]) for j in frame.journal
                if j["name"] == "StorageWrite"]
    check(writes == expected, "Rust write journal")


def print_statistics(report):
    for key in ("wall_ns", "process_ns"):
        c_time = statistics.median(report["C"][key])
        rust_time = statistics.median(report["Rust"][key])
        installed = statistics.median(report["Rust_with_load"][key])
        cold = statistics.median(report["C_cold_cache"][key])
        warm = statistics.median(report["C_warm_cache"][key])
        print(f"  {key:11} C {c_time/1000:8.2f} us   Rust {rust_time/1000:8.2f} us   "
              f"Rust/C {rust_time/c_time:5.2f}x   Rust incl. load {installed/1000:8.2f} us",
              flush=True)
        print(f"  C cache     cold {cold/1000:8.2f} us ({rust_time/cold:.2f}x)   "
              f"warm {warm/1000:8.2f} us ({rust_time/warm:.2f}x)", flush=True)


def cached(native, frame, samples, repeats):
    native.enable_cache()
    native.run()
    native.verify(frame)
    first = native.cache_stats()
    native.run()
    native.verify(frame)
    second = tuple(a-b for a, b in zip(native.cache_stats(), first))
    print(f"  C cache (hits, misses)   first {first}   second {second}", flush=True)
    report = dict(cache_first=first, cache_second=second)
    if not samples:
        return report
    warm = measure(native, samples, repeats)
    native.verify(frame)
    cold = measure(native, samples, repeats, cold=True)
    native.verify(frame)
    report.update(C_cold_cache=cold, C_warm_cache=warm)
    return report


def compare(args, table):
    strk_writes = None
    for index, (name, casm, call, storage, _) in enumerate(inputs(args)):
        frame = Frame(casm, call, storage)
        native = Native(casm, call, storage, frame, table)
        try:
            samples = args.samples
            repeats = args.repeats
            native.run()
            if index % 2 and samples:
                times = measure(native, samples, repeats)
            rust = rust_run(args.live, casm, call, storage, frame, samples, repeats)
            if not index % 2 and samples:
                times = measure(native, samples, repeats)
            frame.run()
            if name == "strk":
                strk_writes = frame.writes
            if name == "oz-transfer":
                check(frame.writes == strk_writes, "OpenZeppelin transfer writes")
            native.verify(frame)
            native.run(trace=True)
            native.verify(frame)
            verify(rust, frame)
            print(f"{name} {frame.steps} steps, {len(frame.journal)} syscalls, exact match",
                  flush=True)
            extra = cached(native, frame, samples, repeats)
            if samples:
                check(len(rust["times"]) == samples, "wrong sample count")
                def clock(column):
                    return [row[column] / repeats for row in rust["times"]]
                report = dict(steps=frame.steps, repeats=repeats, C=times,
                              Rust=dict(wall_ns=clock(0), process_ns=clock(1)),
                              Rust_with_load=dict(wall_ns=clock(2), process_ns=clock(3)))
                report.update(extra)
                print_statistics(report)
                yield name, report
        finally:
            native.close()


def main():
    target = Path(os.environ.get("CARGO_TARGET_DIR", ROOT / "bench/rust/target"))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixtures", type=Path)
    parser.add_argument("--live", type=Path, default=target / "release/live")
    parser.add_argument("--openzeppelin", type=Path, help="compiled ERC20Upgradeable CASM")
    parser.add_argument("--samples", type=int, default=0)
    parser.add_argument("--repeats", type=int, default=20)
    parser.add_argument("--json", type=Path)
    args = parser.parse_args()
    if args.samples < 0 or args.repeats <= 0:
        parser.error("use a nonnegative sample count and positive repeats")
    table = new_table()
    check(table, "Pedersen table allocation")
    try:
        report = dict(compare(args, table))
    finally:
        free_table(table)
    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
