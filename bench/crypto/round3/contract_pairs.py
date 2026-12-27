"""Observe wall time and process CPU together using unmodified public drivers.

Run on Linux, pinned to one CPU. Each live process uses its own engine,
class and worker. Compare receipts before and after all timings. The child
reports wall time inside measure(). Its CPU clock, sampled by this parent,
also includes reading the request, the driver's extra warm-up and emitting
the time. Interleaving by case limits time between the two observations.
"""
import argparse
from contextlib import ExitStack
import ctypes as c
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import time

HERE = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(HERE/"public"))
import cases  # noqa: E402


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def launch(tree, folder, stack):
    program = folder / tree.name
    cc = (tree/"build/.flags").read_text().splitlines()[0]
    subprocess.run([cc, "-O3", "-std=c99", "-pedantic-errors", "-Wall", "-Wextra",
                    "-Werror", "-Iinclude", "-Iexamples", HERE/"public/drive.c",
                    "build/libcvm.a", "-o", program], cwd=tree, check=True)
    proc = stack.enter_context(subprocess.Popen(
        ["stdbuf", "-oL", program, folder/"class.txt", folder/"cases.txt"],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))
    stack.callback(proc.kill)
    clock = c.c_int()
    status = c.CDLL(None).clock_getcpuclockid(proc.pid, c.byref(clock))
    if status:
        raise OSError(status, "clock_getcpuclockid")
    return proc, clock.value


def check(proc, name):
    print("check", name, file=proc.stdin, flush=True)
    result = []
    for line in proc.stdout:
        result.append(line)
        if line == "end\n":
            if "panicked 0\n" not in result:
                raise ValueError(name)
            return "".join(result)
    raise RuntimeError("truncated receipt")


def trial(proc, clock, name, calls):
    start = time.clock_gettime_ns(clock)
    print("time", name, calls, file=proc.stdin, flush=True)
    line = proc.stdout.readline()
    cpu = time.clock_gettime_ns(clock)-start
    wall, inside = map(int, line.split())
    if wall != inside or min(cpu, wall) <= 0:
        raise ValueError(line)
    return wall/calls, cpu/(calls+1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--pairs", type=int, default=64)
    a = parser.parse_args()
    trees = [a.base.resolve(), a.candidate.resolve()]
    flags = [(tree/"build/.flags").read_text().splitlines() for tree in trees]
    if flags[0] != flags[1] or trees[0].name == trees[1].name or a.pairs < 2:
        parser.error("need two names, matched flags and at least two pairs")
    rows, refs = {}, {}
    with TemporaryDirectory() as tmp, ExitStack() as stack:
        folder = Path(tmp)
        chosen = [r for r in cases.write(folder) if r.name in ("arithmetic", "hashes")]
        if len(chosen) != 2:
            raise ValueError("case set changed")
        workers = [launch(t, folder, stack) for t in trees]
        for case in chosen:
            values = [check(p, case.name) for p, _ in workers]
            if values[0] != values[1]:
                raise ValueError(case.name)
            refs[case.name] = values[0]
        for i in range(a.pairs):
            for case in chosen:
                pair = [None, None]
                for j in (i%2, 1-i%2):
                    pair[j] = trial(*workers[j], case.name, case.calls)
                for clock, values in zip(("wall", "cpu"), zip(*pair, strict=True), strict=True):
                    rows.setdefault(case.name+"_"+clock, []).append(values)
        for p, _ in workers:
            for name, receipt in refs.items():
                if check(p, name) != receipt:
                    raise ValueError(name)
            p.stdin.close()
            if p.wait():
                raise RuntimeError("driver failure")
    print(json.dumps(dict(flags=flags[0], units="ns per call", samples=rows,
                          libraries=[digest(t/"build/libcvm.a") for t in trees],
                          receipts={k: sha256(v.encode()).hexdigest() for k, v in refs.items()})))


if __name__ == "__main__":
    main()
