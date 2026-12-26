"""Compare preloaded, assigned JSONL requests with cairo-vm 4.0.0.

Both native clocks use thread CPU time from initial registers through the
first stop. Input parsing, VM setup, hint execution, reset, trace allocation
and equality checks are outside each interval. These are warm replays.

    make build/meter.so build/libcvm.so
    cargo build --locked --release --manifest-path bench/rust/Cargo.toml --bin assigned
    python3 bench/assigned_cpu.py requests.jsonl --samples 9
"""
import argparse
import ctypes as c
from hashlib import sha256
import json
import os
from pathlib import Path
import statistics
import subprocess
import sys

BASE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BASE / "tools"))
import assigned
from assigned import vm, require

MODES = ("untraced", "traced")


class Peer:
    def __init__(self, child, samples, by_block=False):
        self.child = child
        self.frames = self.steps = 0
        self.samples = samples
        self.blocks = {} if by_block else None
        self.scratch = (vm.Regs * assigned.STEPS)()
        self.measure = c.CDLL(str(BASE / "build/meter.so")).measure_assigned
        self.measure.argtypes = [vm.Ptr, vm.Regs, vm.Addr, vm.Regs, c.POINTER(vm.Regs),
                                 c.POINTER(vm.Regs), vm.Word, vm.Word, vm.Word,
                                 c.POINTER(vm.Word)]
        self.measure.restype = c.c_int
        self.medians = {name: [0, 0] for name in ("C", "Rust")}
        self.totals = {name: [[0] * samples, [0] * samples] for name in ("C", "Rust")}

    def send(self, record):
        self.child.stdin.write(json.dumps(record, separators=(",", ":")).encode() + b"\n")
        self.child.stdin.flush()

    def image(self, row):
        # Quote only field elements. serde_json's native integer range does not
        # cover Stark field words. Leave pointer components and indices numeric.
        self.send(dict(image=row["image"], words=list(map(str, row["words"]))))

    def block(self, row, steps):
        # Count observed transaction indices once across nested calls and
        # phases, even when frames for the same block are noncontiguous.
        height = vm.natural(row["block"])
        index = vm.natural(row["transaction"])
        if height not in self.blocks:
            block = dict(block=height, transactions={}, frames=0, steps=0)
            for mode in MODES:
                block[mode] = dict(c=[0] * self.samples, rust=[0] * self.samples)
            self.blocks[height] = block
        block = self.blocks[height]
        tx_hash = row["transaction_hash"]
        require(block["transactions"].setdefault(index, tx_hash) == tx_hash,
                f"{row['path']}: inconsistent transaction hash")
        block["frames"] += 1
        block["steps"] += steps
        return block

    def frame(self, row, handle, start, stop, end, expected, registers):
        count = len(registers) - 1
        times = (vm.Word * (self.samples * 2))()

        def measure_c():
            ok = self.measure(handle, start, stop, end, expected, self.scratch,
                              assigned.STEPS, count, self.samples, times)
            require(ok, f"{row['path']}: C timed replay changed its result")

        if self.frames % 2 == 0:
            measure_c()
        segments = [[str(x) if type(x) is int else x for x in cells] for cells in row["segments"]]
        self.send(dict(image=row["image"], initial=row["initial"],
                       stop_pc=row["stop_pc"], segments=segments))
        line = self.child.stdout.readline()
        require(line, f"{row['path']}: Rust peer exited early")
        rust = json.loads(line)
        if rust["registers"] != registers:
            index = next((i for i, pair in enumerate(zip(registers, rust["registers"]))
                          if pair[0] != pair[1]), min(len(registers), len(rust["registers"])))
            raise ValueError(f"{row['path']}: Rust disagrees at register row {index}")
        if self.frames % 2:
            measure_c()
        require(len(rust["times"]) == self.samples, "missing Rust timing samples")
        block = self.block(row, count) if self.blocks is not None else None
        for i, sample in enumerate(rust["times"]):
            for mode, key in enumerate(MODES):
                self.totals["C"][mode][i] += times[2*i + mode]
                self.totals["Rust"][mode][i] += sample[mode]
                if block is not None:
                    block[key]["c"][i] += times[2*i + mode]
                    block[key]["rust"][i] += sample[mode]
        # Report both statistics. One unusually slow invocation can dominate
        # an entire sample sum on a time-shared host.
        for mode in range(2):
            self.medians["C"][mode] += statistics.median(times[mode::2])
            self.medians["Rust"][mode] += statistics.median(t[mode] for t in rust["times"])
        self.frames += 1
        self.steps += count

    def report(self):
        report = dict(frames=self.frames, steps=self.steps, samples=self.samples,
                      clock="CLOCK_THREAD_CPUTIME_ID", unit="ns",
                      scope="warm, assigned CPU only, first stop")
        for mode, key in enumerate(MODES):
            c_times, rust_times = (self.totals[name][mode] for name in ("C", "Rust"))
            c_mid = statistics.median(c_times)
            rust_mid = statistics.median(rust_times)
            report[key] = dict(c=c_times, rust=rust_times, c_median=c_mid, rust_median=rust_mid,
                               rust_over_c=rust_mid / c_mid,
                               sum_of_frame_medians={k: v[mode] for k, v in self.medians.items()},
                               frame_median_ratio=self.medians["Rust"][mode] / self.medians["C"][mode])
        if self.blocks is not None:
            blocks = [dict(b, transactions=len(b["transactions"]))
                      for _, b in sorted(self.blocks.items())]
            for key in ("frames", "steps"):
                require(sum(b[key] for b in blocks) == report[key], f"block {key} mismatch")
            for mode in MODES:
                for engine in ("c", "rust"):
                    totals = [sum(b[mode][engine][i] for b in blocks) for i in range(self.samples)]
                    require(totals == report[mode][engine], f"block {mode} {engine} mismatch")
            report["blocks"] = blocks
        return report


def main():
    target = Path(os.environ.get("CARGO_TARGET_DIR", BASE / "bench/rust/target"))
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("requests", type=Path)
    p.add_argument("--oracle", type=Path, default=target / "release/assigned")
    p.add_argument("--samples", type=int, default=9)
    p.add_argument("--by-block", action="store_true",
                   help="group the same warm frame timings by observed block and count represented transactions")
    args = p.parse_args()
    if not 1 <= args.samples <= 1000:
        p.error("expected 1 to 1000 samples")
    with args.requests.open("rb") as stream, subprocess.Popen(
            [args.oracle, str(args.samples)], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as child:
        peer = Peer(child, args.samples, args.by_block)
        try:
            for _ in assigned.answer(stream, observer=peer):
                pass
        finally:
            child.stdin.close()
        require(peer.frames and not child.stdout.read(1) and child.wait() == 0,
                "empty run, trailing replies or Rust peer failure")
        report = peer.report()
        stream.seek(0)
        digest = sha256()
        for data in iter(lambda: stream.read(1 << 20), b""):
            digest.update(data)
        report["inputs_sha256"] = digest.hexdigest()
        print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
