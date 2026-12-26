"""Compare preloaded contract frames against cairo-vm 4.0.0 using matched clocks."""
import argparse
import ctypes as c
import json
import os
from pathlib import Path
import statistics
import subprocess

from frames import ROOT, cell, check, prepared, vm


class Binding(c.Structure):
    _fields_ = [("address", vm.Addr), ("value", vm.Value)]


class Image(c.Structure):
    _fields_ = [("words", c.POINTER(vm.Felt)), ("length", vm.Word),
                ("bindings", c.POINTER(Binding)), ("cells", vm.Word),
                ("caps", c.POINTER(vm.Word)), ("segments", vm.Word),
                ("start", vm.Regs), ("end", vm.Regs), ("steps", vm.Word)]

    @classmethod
    def parse(cls, scenario, end):
        code = scenario["program"]
        words = (vm.Felt * len(code))(*(vm.Felt.parse(x) for x in code))
        cells = [Binding(vm.Addr(0, len(code)), vm.Value.parse({"ptr": scenario["cost_ptr"]}))]
        cap = [len(code) + 1]
        for seg, segment in enumerate(scenario["data"], 1):
            cap.append(len(segment) + 2 * scenario["steps"])
            for off, item in enumerate(segment):
                if item:
                    cells.append(Binding(vm.Addr(seg, off), vm.Value.parse(item)))
        start = vm.Regs(vm.Addr(0, scenario["pc"]), scenario["ap"], scenario["fp"])
        return cls(words, len(code), (Binding * len(cells))(*cells), len(cells),
                   (vm.Word * len(cap))(*cap), len(cap), start, end, scenario["steps"])


def c_times(scenario, end):
    meter = c.CDLL(str(ROOT / "build/meter.so")).measure_frame
    meter.argtypes = c.POINTER(Image), vm.Word, c.POINTER(vm.Word)
    meter.restype = c.c_int
    image = Image.parse(scenario, end)
    output = []
    for _ in range(scenario["samples"]):
        elapsed = (vm.Word * 3)()
        check(meter(c.byref(image), scenario["repeats"], elapsed), "native timing failure")
        output.append(list(elapsed))
    return output


def intervals(times, repeats):
    # Discard one warmup sample, keep samples independent for quantiles.
    return dict(setup=[a for a, _, _ in times[1:]],
                first=[b for _, b, _ in times[1:]],
                cold=[a+b for a, b, _ in times[1:]],
                assigned=[d/repeats for _, _, d in times[1:]])


def verify(name, frame, scenario, rust):
    """Each engine must produce every register row and cell of the live run."""
    program = [{"felt": x} for x in scenario["program"]] + [cell(frame.cost)]
    wanted = [program] + frame.data

    def expect(result, engine, rows):
        check(result["error"] is None, (name, engine, result["error"]))
        check(result["registers"] == rows, (name, engine, "registers"))
        for seg, (a, b) in enumerate(zip(result["memory"], wanted, strict=True)):
            check(a == b, (name, engine, "memory", seg))

    expect(rust, "Rust", frame.rows)
    for fast in (False, True):
        expect(vm.run(scenario, fast), f"C fast={fast}", frame.rows)
    expect(vm.run(scenario, True, trace_enabled=False), "C grouped", [frame.rows[-1]])


def main():
    target = Path(os.environ.get("CARGO_TARGET_DIR", ROOT / "bench/rust/target"))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixtures", type=Path)
    parser.add_argument("--oracle", type=Path, default=target / "release/oracle")
    parser.add_argument("--samples", type=int, default=11)
    parser.add_argument("--repeats", type=int, default=100)
    parser.add_argument("--json", type=Path)
    parser.add_argument("--check-only", action="store_true")
    args = parser.parse_args()
    if args.samples < 1 or args.repeats < 1:
        parser.error("sample and repeat counts must be positive")

    report = {}
    for i, (name, frame) in enumerate(prepared(args.fixtures)):
        case = frame.scenario()
        times = {}
        if not args.check_only:
            case.update(samples=args.samples + 1, repeats=args.repeats)
            if i % 2:
                times["C"] = c_times(case, frame.reg)
        raw = subprocess.check_output([args.oracle], input=json.dumps(case) + "\n",
                                      text=True, timeout=180)
        rust = json.loads(raw)
        verify(name, frame, case, rust)
        print(f"{name} {frame.steps} steps, {len(frame.journal)} syscalls, exact match", flush=True)
        if args.check_only:
            continue
        times["Rust"] = rust["times"]
        if "C" not in times:
            times["C"] = c_times(case, frame.reg)
        check(all(len(values) == args.samples + 1 for values in times.values()), "missing samples")
        ns = {k: intervals(rows, args.repeats) for k, rows in times.items()}
        report[name] = dict(steps=frame.steps, repeats=args.repeats, nanoseconds=ns)
        for key in ("setup", "first", "cold", "assigned"):
            rust_ns, c_ns = [statistics.median(ns[k][key]) for k in ("Rust", "C")]
            print(f"  {key:8} Rust {rust_ns/1000:9.2f} us   C {c_ns/1000:9.2f} us   "
                  f"Rust/C {rust_ns / c_ns:.2f}x")
    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
