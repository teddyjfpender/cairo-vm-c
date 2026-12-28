"""Time complete hint-free Cairo calls with the Perseverance VM as denominator.

Each invocation starts a new process. Validate every cell and row before timing
and require final registers and the selected outputs on every timed call.
"""

import argparse
from dataclasses import dataclass
from itertools import chain
import json
import os
from pathlib import Path
import statistics
import struct
import subprocess
import tempfile
from time import perf_counter_ns

from bench import BUILD, ROOT, compare, environment, interval

P = compare.PRIME
MASK = compare.MASK
MODES = ("plain", "trace", "proof", "padded")
KINDS = ("short", "recur", "loop", "mixed", "sum", "fib", "mul")


def checksum(words):
    h = 14695981039346656037
    for word in words:
        h = ((h ^ word) * 1099511628211) & MASK
    return h


@dataclass
class Case:
    words: list
    seed: list
    memory: list
    rows: list
    fp: int
    proof: bool = False

    def header(self, trace, returns=False):
        cells = self.memory[-2:] if returns else self.memory
        limbs = ((x >> shift) & MASK for x in cells for shift in range(0, 256, 64))
        return [len(self.rows), 0, len(self.words) - 2*int(self.proof), len(self.memory), self.fp,
                checksum(limbs), checksum(chain.from_iterable(self.rows)) if trace and not returns else 0]


def recurrence(n):
    words = [int(x, 16) for x in (ROOT / "bench/real.words").read_text().split()]
    rows = []
    for i in range(n):
        r = 5 + 7*i
        rows.extend((pc, r + k, r) for pc, k in
                    [(0, 0), (5, 0), (6, 1), (7, 2), (9, 3), (10, 4), (11, 5)])
    r = 5 + 7*n
    rows.extend([(0, r, r), (2, r, r), (3, r+1, r), (4, r+2, r)])
    rows.extend((13, r+2, 5+7*i) for i in reversed(range(n)))
    return Case(words, [hex(n), "0x2", "0x3", "1:0", "0:14"],
                list(compare.recurrence_cells(n)), rows, 0)


def fixture(kind, mode="plain"):
    if kind in ("short", "recur"):
        return recurrence(2 if kind == "short" else 512)
    # A hot backward edge vs a larger straight-line code footprint. The
    # loop counter lives on the stack and is decremented by the guest.
    looping = kind == "loop"
    n, repeats = (64, 64) if looping else (1024, 1)
    ops = ("sum", "fib", "mul", "copy", "fib", "fp", "mul", "sum")
    frame = [2, 3, repeats] if looping else [2, 3]
    proof = mode in ("proof", "padded")
    fp = 2 if proof else len(frame)
    words, mem, rows = [], frame[:], []
    if proof:
        if not looping:
            n = 1020
        mem = [(MASK << 192) | (2 << 64) | 1, 0]
        for value in frame:
            rows.append((len(words), len(mem), fp))
            words.extend([0x480680017fff8000, value])
            mem.append(value)
    prefix = words[:]
    for iteration in range(repeats):
        words = prefix[:]
        for i in range(n):
            rows.append((len(words), len(mem), fp))
            op = ops[i % len(ops)] if kind in ("mixed", "loop") else kind
            if op == "sum":
                words.extend([0x482480017fff8000, 1])
                mem.append((mem[-1] + 1) % P)
            elif op == "fib":
                words.append(0x48307ffe7fff8000)
                mem.append((mem[-2] + mem[-1]) % P)
            elif op == "mul":
                words.append(0x48507ffe7fff8000)
                mem.append(mem[-2] * mem[-1] % P)
            elif op == "fp":
                words.append(0x480a7ffe7fff8000 + ((len(frame) << 32) if proof else 0))
                mem.append(frame[-2])
            else:
                words.append(0x48127fff7fff8000)
                mem.append(mem[-1])
        if looping:
            rows.append((len(words), len(mem), fp))
            words.extend([0x482480017fff8000 - (n << 16), P - 1])
            mem.append(repeats - iteration - 1)
            rows.append((len(words), len(mem), fp))
            words.extend([0x020680017fff7fff, P + len(prefix) - len(words)])
    if proof:
        rows.append((len(words), len(mem), fp))
        words.extend([0x010780017fff7fff, 0])
        # These dense frames and small offsets meet the other layout bounds.
        if mode == "padded":
            target = 1 << (len(rows) - 1).bit_length()
            rows.extend([rows[-1]] * (target - len(rows)))
    return Case(words, [] if proof else list(map(hex, frame)), mem, rows, fp, proof)


def invoke(engine, binary, path, case, mode, cache, calls, expected, dump=False, returns=False):
    cmd = [binary] + (["peer"] if engine.startswith("blood") else [])
    cmd += [path, str(calls), str(len(case.rows)), mode, cache, *case.seed]
    env = dict(os.environ, CVM_COMPACT=str(int(engine == "compact")),
               CVM_BENCH_RETURN=str(int(returns)), CVM_BENCH_DUMP=str(int(dump)))
    begin = perf_counter_ns()
    out = subprocess.check_output(cmd, env=env, timeout=90, text=True)
    wall = perf_counter_ns() - begin
    header, *data = out.splitlines()
    ns, *got = map(int, header.split())
    if got != expected:
        raise ValueError(f"{engine} {path.name} {mode} {cache}: {got} != {expected}")
    if dump:
        n = len(case.memory)
        if [int(x, 16) for x in data[:n]] != case.memory:
            raise ValueError(f"{engine} {path.name}: incorrect stack")
        rows = [tuple(map(int, x.split())) for x in data[n:]]
        if rows != (case.rows if mode != "plain" else []):
            raise ValueError(f"{engine} {path.name}: incorrect trace")
    elif data or ns <= 0:
        raise ValueError(f"{engine}: invalid timing output")
    return ns, wall


def verify_export(binary, path, case, workload_mode):
    base = 1 + len(case.words)
    data = b"".join(struct.pack("<QQQ", base + ap, base + fp, 1 + pc)
                    for pc, ap, fp in case.rows)
    for mode in ("fast", "ref"):
        size = [str(2 * len(case.rows) if case.proof else len(case.rows)), str(len(case.memory))]
        if case.proof:
            command = [binary, "witness", path, *size, workload_mode, mode]
        else:
            n = str(len(case.seed))
            command = [binary, "trace", path, *size, n, n, mode, *case.seed]
        export = subprocess.check_output(command, timeout=90)
        if data != export:
            raise ValueError(f"{path.name}: incorrect relocated trace in {mode}")


def measure(arms, case, path, mode, cache, calls, samples, returns):
    full = case.header(mode != "plain")
    expected = case.header(mode != "plain", returns)
    for name, binary in arms.items():
        invoke(name, binary, path, case, mode, cache, 1, full, dump=True)
        invoke(name, binary, path, case, mode, cache, calls, expected, returns=returns)
    order, runs = list(arms), []
    for i in range(samples):
        names = order if i % 2 == 0 else reversed(order)
        runs.append({name: invoke(name, arms[name], path, case, mode, cache, calls, expected, returns=returns)
                     for name in names})
        if i % 2:
            order = order[1:] + order[:1]
    summary = {}
    for name in arms if samples else []:
        times = [r[name][0] / calls for r in runs]
        ratios = [r["perseverance"][0] / r[name][0] for r in runs]
        ns = statistics.median(times)
        summary[name] = dict(ns_call=ns, ns_step=ns/expected[0],
                             speedup=statistics.median(ratios), ci95=interval(ratios),
                             process_ns=statistics.median(r[name][1] for r in runs))
    print(f"{path.stem:6} {mode} {cache}", " ".join(
        f"{name} {v['ns_step']:.2f}" for name, v in summary.items()) or "OK", flush=True)
    return dict(steps=expected[0], calls=calls, state=expected, summary=summary, runs=runs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--peer", type=Path, default=BUILD/"blood_peer")
    parser.add_argument("--blood", type=Path, default=BUILD/"blood-vm")
    parser.add_argument("--before-blood", type=Path, help="earlier peer driver for plain and trace only")
    parser.add_argument("--base-c", type=Path)
    parser.add_argument("--c", type=Path, help="PR 48 cpu_peer, compares both worker layouts")
    parser.add_argument("--outputs", choices=("full", "return"), default="full")
    parser.add_argument("--samples", type=int, default=12)
    parser.add_argument("--steps-per-sample", type=int, default=131072)
    parser.add_argument("--workload", choices=KINDS, nargs="+", default=KINDS)
    parser.add_argument("--cache", choices=("warm", "cold"), nargs="+", default=("warm", "cold"))
    parser.add_argument("--mode", choices=MODES, nargs="+", default=MODES)
    parser.add_argument("--cpu", type=int)
    parser.add_argument("--check-only", action="store_true")
    parser.add_argument("--json", type=Path)
    args = parser.parse_args()
    if args.samples < 1 or args.steps_per_sample < 1:
        parser.error("samples and steps per sample must be positive")
    if args.cpu is not None:
        os.sched_setaffinity(0, {args.cpu})
    arms = {"perseverance": args.peer, "blood": args.blood}
    if args.before_blood:
        arms["blood-before"] = args.before_blood
    if args.base_c:
        arms["c-base"] = args.base_c
    if args.c:
        arms.update(c=args.c, compact=args.c)
    arms = {k: v.resolve() for k, v in arms.items()}
    result = environment(args.cpu, set(arms.values()))
    result.update(outputs=args.outputs, engines={k: v.name for k, v in arms.items()}, units=["batch_ns", "process_ns"],
                  cases={})
    with tempfile.TemporaryDirectory() as d:
        for kind in args.workload:
            for mode in args.mode:
                if mode in ("proof", "padded") and kind in ("short", "recur"):
                    continue  # The compiled function has no __end__ loop.
                case = fixture(kind, mode)
                selected = {k: v for k, v in arms.items() if not case.proof or k not in ("compact", "blood-before")}
                path = Path(d) / (kind + ".words")
                path.write_text("".join(f"{x:#x}\n" for x in case.words))
                verify_export(arms["blood"], path, case, mode)
                calls = max(2, args.steps_per_sample // len(case.rows))
                for cache in args.cache:
                    result["cases"][f"{kind}-{mode}-{cache}"] = measure(
                        selected, case, path, mode, cache, 2 if args.check_only else calls,
                        0 if args.check_only else args.samples, args.outputs == "return")
    if not result["cases"]:
        parser.error("the compiled recurrence has no proof-mode end label")
    if args.json:
        cases = result.pop("cases")
        header = json.dumps(result, indent=2).removesuffix("\n}")
        lines = ",\n".join(f'    "{k}": {json.dumps(v, separators=(",", ":"))}' for k, v in cases.items())
        args.json.write_text(header + ',\n  "cases": {\n' + lines + '\n  }\n}\n')


if __name__ == "__main__":
    main()
