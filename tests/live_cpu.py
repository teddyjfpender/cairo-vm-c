"""Capture checked, live, per-frame witnesses and compare the actual optimised loop.

This is a correctness pass. No measurement from this process is a benchmark.
Use the pinned fixtures, build/libcvm.so, build/routes.so and build/window-meter.so.
The Lean reader is tools/lean_live.lean. See docs/loop.md.
"""
import argparse
from contextlib import closing, contextmanager
import ctypes as c
from hashlib import sha256
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "bench/contracts"))
import signed_swaps as swaps
import window
from window import archive, check, vm
import casm
sys.path.insert(0, str(ROOT / "tests"))
from live_lean import CORPUS


def value(cell):
    if cell.kind == 1:
        return int(cell.v.f)
    if cell.kind == 2:
        return [cell.v.p.seg, cell.v.p.off]
    check(cell.kind == 0, "invalid cell tag")
    return None


def sliced(run, frame, table, host, fuel, stop, done, mode):
    """Resume the production dispatcher with no trace and no expected state as input."""
    widths = (1,) if mode == "single" else (1, 2, 3, 5, 8, 13, 21, 34)
    cuts = []
    completed = 0
    terminal = list(frame.stop)
    current = frame.regs()
    while current[:2] != terminal:
        check(completed < fuel, ("sliced execution exhausted", frame.path))
        width = min(fuel-completed, widths[len(cuts) % len(widths)])
        cuts.append((completed, current))
        # Alternate a stop at this very PC with a zero-budget call. Both
        # must return before any hint, including a nested contract call.
        barrier = vm.Addr(*current[:2])
        probe = vm.Word(fuel)
        by_pc = len(cuts) % 2
        rc = run(frame.v, table, host, width if by_pc else 0,
                 barrier if by_pc else stop, None, probe, True)
        check(not rc and not probe.value and frame.regs() == current,
              ("changed at stop or zero fuel", frame.path, completed))
        count = vm.Word()
        rc = run(frame.v, table, host, width, stop, None, count, True)
        current = frame.regs()
        check(not rc and 0 < count.value <= width and
              (count.value == width or current[:2] == terminal),
              ("wrong sliced prefix", frame.path, completed, rc, count.value))
        completed += count.value
    c.cast(done, c.POINTER(vm.Word))[0] = completed
    return cuts


class Records:
    def __init__(self, stream, comparing):
        self.stream, self.comparing = stream, comparing
        self.digest = sha256()
        self.frames = self.steps = self.cuts = 0
        self.images = {}
        self.active = []

    def write(self, row):
        data = archive.encode(row)
        self.digest.update(data)
        if self.comparing:
            check(data == self.stream.readline(), ("different CPU result", self.frames, row[0]))
        else:
            self.stream.write(data)

    def record(self, frame, rows, count, cuts):
        key = frame.call["class_hash"]
        if key not in self.images:
            self.images[key] = len(self.images)
            # The image copied into the VM includes the appended RET.
            code = [value(vm.read(frame.v, vm.Addr(0, i))) for i in range(frame.image.length)]
            check(code == window.hexes(frame.image.casm["bytecode"]) + [archive.RET],
                  "compiled program mismatch")
            self.write([self.images[key], key, code])
        n = len(frame.stack)
        start = [0, frame.pc, n, n]
        terminal = frame.regs()
        check(terminal[:2] == list(frame.stop), "wrong return")
        end = frame.host.next_segment
        check(2 <= end <= 1024 and not any(vm.size(frame.v, s) for s in range(end, 1024)),
              ("write beyond allocated segments", frame.path))
        check(vm.size(frame.v, 0) == frame.image.length + 1, "program extent")
        memory = [[value(vm.read(frame.v, vm.Addr(0, frame.image.length)))]]
        check(memory[0] == [list(frame.cost)], "wrong cost pointer")
        memory.extend([[value(vm.read(frame.v, vm.Addr(s, i))) for i in range(vm.size(frame.v, s))]
                       for s in range(1, end)])
        header = [self.images[key], frame.chain.identity["transaction_hash"], frame.path,
                  start, list(frame.stop), terminal, count, memory]
        if self.comparing:
            raw = self.stream.readline()
            expected = json.loads(raw)
            check(len(expected) == 9 and header == expected[:8],
                  ("different frame or assigned memory", self.frames, frame.path))
            if rows is not None:
                check(expected[8] == [rows[i].row() for i in range(count)],
                      ("different fast CPU trace", self.frames, frame.path))
            if cuts is not None:
                check(all(expected[8][i] == row for i, row in cuts),
                      ("different registers at resumption", self.frames, frame.path))
                self.cuts += len(cuts)
            self.digest.update(raw)
        else:
            check(count and rows[0].row() == start, "invalid initial registers")
            self.write([*header, [rows[i].row() for i in range(count)]])
        self.frames += 1
        self.steps += count

    @contextmanager
    def attach(self, trace_fast, observe, slices):
        # Intercept only live frames, leaving constructor setup and the
        # independent route host unchanged. Nested syscall children unwind
        # in postorder, with a distinct trace buffer for each active frame.
        original_call, original_run = window.CCall.execute, casm.run

        inspect = (vm.bind("observe_hinted", c.c_int, *casm.run.argtypes[:-1])
                   if observe else None)

        def execute(frame):
            self.active.append(frame)
            try:
                return original_call(frame)
            finally:
                self.active.pop()

        def run(ptr, table, host, fuel, stop, trace, done, fast):
            if not self.active or self.active[-1].v != ptr:
                return original_run(ptr, table, host, fuel, stop, trace, done, fast)
            frame = self.active[-1]
            check(trace is None and fast and fuel == 100000, "unexpected live runner")
            rows = (vm.Regs * fuel)() if not self.comparing or trace_fast or observe else None
            cuts = None
            if slices:
                cuts = sliced(original_run, frame, table, host, fuel, stop, done, slices)
                rc = 0
            elif observe:
                c.memset(rows, 0xff, c.sizeof(rows))
                rc = inspect(ptr, table, host, fuel, stop, rows, done)
            else:
                rc = original_run(ptr, table, host, fuel, stop, rows, done, self.comparing)
            if not rc:
                count = c.cast(done, c.POINTER(vm.Word))[0]
                self.record(frame, rows, count, cuts)
            return rc

        window.CCall.execute, casm.run = execute, run
        try:
            yield
        finally:
            window.CCall.execute, casm.run = original_call, original_run

    def finish(self, name):
        frames, images, steps, digest = CORPUS[name]
        check(len(self.images) == images and self.digest.hexdigest() == digest,
              "unexpected witness digest or image count")
        check(not self.active and (self.frames, self.steps) == (frames, steps), "partial witness")
        check(not self.comparing or not self.stream.read(1), "trailing witness")
        print(f"{self.frames} frames, {len(self.images)} images, {self.steps} steps, "
              f"sha256 {self.digest.hexdigest()}")
        if self.cuts:
            print(f"Checked {self.cuts} resumptions and stop or zero-fuel probes")


def mainnet(args, records):
    expected = json.loads((ROOT / "bench/perseverance/results/window.json").read_text())
    with closing(window.Window(args.fixtures, args.constants, True)) as w:
        with records.attach(args.trace_fast, args.observe_class, args.slices):
            for block, row in zip(w.sweep(), expected["blocks"], strict=True):
                h, steps, frames, _, logs, _ = block
                evidence = row["evidence"]
                delta = [window.window_roots.diff(**d) for d in w.deltas]
                check(evidence["block"] == h and evidence["frames"] == frames
                      and evidence["steps"] == steps and evidence["journal_sha256"] ==
                      sha256(archive.encode([logs, delta])).hexdigest(), ("mainnet journal", h))
        check(w.visible == expected["visible_call_resources"] and
              swaps.digest(w.priced) == expected["prepayment"]["sha256"], "mainnet billing")
        records.finish("window")


def signed(args, records):
    expected = json.loads((ROOT / "bench/perseverance/results/blocks/signed.json").read_text())
    with closing(swaps.Market(args)) as market:
        txs = swaps.prepare(market)
        check(swaps.digest(txs) == expected["digests"]["transactions"], "signed inputs")
        receipts, final = swaps.reference(market)
        with closing(swaps.Host(market, args.constants)) as host, records.attach(
                args.trace_fast, args.observe_class, args.slices):
            logs, counts, _, _ = swaps.run(host, txs, receipts, final)
            check(swaps.digest(logs) == expected["journal"] and counts == expected["totals"],
                  "signed journal")
        records.finish("signed")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    mode = p.add_mutually_exclusive_group(required=True)
    mode.add_argument("--capture", type=Path)
    mode.add_argument("--compare", type=Path)
    trace = p.add_mutually_exclusive_group()
    trace.add_argument("--trace-fast", action="store_true", help="also compare the fast traced run")
    trace.add_argument("--observe-class", action="store_true",
                       help="observe each step of the grouped class loop with CVM_AUDIT_LOOP")
    trace.add_argument("--slices", choices=["single", "mixed"],
                       help="resume the uninstrumented class loop with one or varying steps per call")
    p.add_argument("--constants", type=Path, required=True)
    p.add_argument("--fixtures", type=Path)
    for name in ("artifacts", "openzeppelin", "account"):
        p.add_argument("--" + name, type=Path)
    p.set_defaults(traders=32)
    args = p.parse_args()
    local = [args.artifacts, args.openzeppelin, args.account]
    if (args.fixtures and any(local)) or (not args.fixtures and not all(local)):
        p.error("choose --fixtures or all three signed workload paths")
    if (args.trace_fast or args.observe_class or args.slices) and args.capture:
        p.error("capture always runs the checked interpreter")
    with (args.capture or args.compare).open("xb" if args.capture else "rb") as out:
        (mainnet if args.fixtures else signed)(args, Records(out, args.compare is not None))


if __name__ == "__main__":
    main()
