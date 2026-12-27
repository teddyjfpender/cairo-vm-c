"""What the library costs: size, tables, memory, and instructions for each kind of call.

`measure` looks from the outside, at the objects and at the process. It never asks the
library how much it uses. budgets.json has the limits and the costs of the start.
"""
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import ctypes
import json
import os
from pathlib import Path
import platform
import re
from statistics import median
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path[:0] = [str(HERE), str(ROOT / "bench/public")]
import cases  # noqa: E402
import count  # noqa: E402
import mix  # noqa: E402
import probe  # noqa: E402
import report  # noqa: E402

BUDGETS = HERE / "budgets.json"
BUILDS = ("portable", "tuned")
# Four calls with 3,000 hashes each fill a cache of 4,096 results.
FULL = {"pedersen": (4, 3000)}
FILES = ((mix.CALLS, "mix.txt"), (mix.OTHERS, "others.txt"), (FULL, "full.txt"))
# A result may not depend on the CPU, the clock or another thread, and nothing may reach
# around the C library.
FORBIDDEN = re.compile(r"\t(syscall|sysenter|int|cpuid|xgetbv|rdtscp?|rdrand|rdseed|rdpmc|svc|mrs)\b.*")


def out(command, **more):
    return subprocess.run([str(x) for x in command], check=True, text=True, capture_output=True, **more).stdout


def objects(tree, build):
    """The object files of one build. The tuned ones are those of `make mix`."""
    folder = tree / "build" / ("bench/parts" if build == "tuned" else "")
    return [folder / f"{f.stem}.o" for f in sorted((tree / "src").glob("*.c"))]


def anatomy(tree, build):
    """Bytes of code, constants and writable data, and what the objects ask of others."""
    files = objects(tree, build)
    size = Counter()
    for name, n in re.findall(r"^\.(\S+)\s+(\d+)\s+\d+$", out(["size", "-A", *files]), re.M):
        kind = "code" if name.startswith("text") else "constants" if name.startswith(("rodata", "data.rel.ro")) else \
            "writable" if name.startswith(("data", "bss", "tdata", "tbss", "init_array", "fini_array", "ctors")) else ""
        size[kind] += int(n)
    names = [line.split() for line in out(["nm", *files]).splitlines()]
    here = {x[2] for x in names if len(x) == 3}
    asked = sorted({x[1] for x in names if len(x) == 2 and x[0] in "Uwv"} - here)
    odd = sorted(set(m[1] for m in FORBIDDEN.finditer(out(["objdump", "-d", "--no-show-raw-insn", *files]))))
    return dict(code=size["code"], constants=size["constants"], writable=size["writable"], asks=asked, odd=odd)


def program(tree, build):
    return tree / "build/bench" / build / "c"


def driver(tree, build, folder, file, command):
    answer = out([program(tree, build), folder / "mix-class.txt", folder / file], input=command + "\n")
    return [list(map(int, line.split())) for line in answer.splitlines()]


def sound(tree, build, folder):
    """No number means anything if a call stops early. Only `fail` may, and with a panic."""
    for kinds, file in FILES:
        for name, (n, _) in kinds.items():
            answers = out([program(tree, build), folder / "mix-class.txt", folder / file], input=f"show {name} 1\n")
            if [x.split()[0] for x in answers.splitlines()] != ["1" if name == "fail" else "0"] * n:
                raise SystemExit(f"calls of the kind '{name}' stopped:\n{answers[:500]}")


def counted(jobs):
    """{name: instructions} for {name: (command, text)}. Counts do not change when others run."""
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        return dict(zip(jobs, pool.map(lambda job: count.refs(*job), jobs.values())))


def write(folder, seed):
    mix.write(folder, seed)
    (folder / "full.txt").write_text(cases.case_text(mix.rows(FULL, seed)))
    dear = list(probe.dear_calls(seed))
    (folder / "probe-class.txt").write_text(probe.class_text())
    for i, (_, case, _) in enumerate(dear):
        (folder / f"dear-{i}.txt").write_text(cases.case_text([case]))
    return dear


def calls(tree, build, folder, dear):
    """Instructions: for each kind of call, for one unit of gas in the dearest
    instructions, and for the work before a call."""
    tool = program(tree, build)
    plain = [tool, folder / "mix-class.txt"]
    jobs = {"mix": (plain + [folder / "mix.txt"], "each * 1\n"), "none": (plain + [folder / "mix.txt"], "each - 1\n"),
            "load": (plain + [folder / "mix.txt"], "load - 8\n"),
            "create": (plain + [folder / "mix.txt"], "create - 1\n"),
            "worker": (plain + [folder / "others.txt"], "fresh nothing 8\n")}
    for kinds, file in FILES[:2]:
        for name in kinds:
            jobs["call " + name] = plain + [folder / file], f"each {name} 1\n"
    for i in range(len(dear)):
        for rounds in (1, 0):
            jobs[f"dear {i} {rounds}"] = [tool, folder / "probe-class.txt", folder / f"dear-{i}.txt"], \
                "each * 1\n" if rounds else "each - 1\n"
    n = counted(jobs)
    found = {name[5:]: n[name] - n["none"] for name in jobs if name.startswith("call ")}
    found["load the class"] = (n["load"] - n["none"]) // 8
    found["first call of a worker"] = (n["worker"] - n["none"]) // 8
    # An engine for the tables is made before every command. One more, and the yardstick.
    return dict(mix=n["mix"] - n["none"], cases=found, create=n["create"] - n["none"],
                dear={kind: round((n[f"dear {i} 1"] - n[f"dear {i} 0"]) / gas, 3) for i, (kind, _, gas) in enumerate(dear)})


def memory(tree, build, folder):
    """KiB written to: by an engine, and by a worker in each kind of call."""
    touched = {}
    for kinds, file in FILES:
        for name in kinds:
            (engine, image, worker), = driver(tree, build, folder, file, f"memory {name} 1")
            touched[name if kinds is not FULL else "a full cache"] = image + worker
    return engine, touched


def small_pages():
    """Large pages would round every number up to 2 MiB. Children inherit this."""
    if sys.platform == "linux":
        ctypes.CDLL(None).prctl(41, 1, 0, 0, 0)     # PR_SET_THP_DISABLE


def creation(tree, build, folder):
    """Time to make an engine, as a multiple of a fixed computation."""
    rows = driver(tree, build, folder, "mix.txt", "create - 15")
    return median(a / b for a, b in rows)


def measure(tree, folder, dear):
    small_pages()
    found = {}
    for build in BUILDS:
        sound(tree, build, folder)
        engine, touched = memory(tree, build, folder)
        row = dict(anatomy(tree, build), tables=engine, memory=touched, ratio=round(creation(tree, build, folder), 3))
        row.update(calls(tree, build, folder, dear))
        found[build] = row
    return found


def compiler(cc):
    return f"{'clang' if 'clang' in out([cc, '--version']) else 'gcc'} {platform.machine()}"


# ---- Stage 5 --------------------------------------------------------------------------

def over(found, limits, today):
    """Every budget that does not hold, as (what is over, what to do)."""
    bad = []
    for build, x in found.items():
        start = today.get(build)
        size = x["tables"] * 1024 + x["constants"]
        if size > limits["tables_bytes"]:
            bad.append((f"{build}: the read-only tables take {size:,} bytes, the limit is {limits['tables_bytes']:,}",
                        "make the tables smaller, or use the ones that are there better"))
        if x["writable"]:
            bad.append((f"{build}: {x['writable']} bytes of static data can be written to",
                        "keep state in the worker. A library that learns from earlier runs is not measured fairly"))
        extra = sorted(set(x["asks"]) - set(limits["library_calls"]))
        if extra:
            bad.append((f"{build}: the library calls {', '.join(extra)}",
                        "use only the functions listed in research/budgets.json: no threads, files, clocks or mappings"))
        if x["odd"]:
            bad.append((f"{build}: the code has the instructions {', '.join(x['odd'])}",
                        "a result may not depend on the CPU or the clock. Leave the choice to the build flags"))
        if not start:
            continue
        for what, now, then, factor in (("machine code, bytes", x["code"], start["code"], limits["code"]),
                                        ("time to make the tables, against a fixed computation", x["ratio"],
                                         start["ratio"], limits["creation"]),
                                        ("instructions to make the tables", x["create"], start["create"], limits["creation"])):
            if now > then * factor:
                bad.append((f"{build}: {what}: {now:,}, the limit is {factor:g} times {then:,}", "do less of it, or give it up"))
        for case, now in x["memory"].items():
            then = start["memory"].get(case, 0)
            if now > then * limits["memory"] + limits["memory_slack_kib"]:
                bad.append((f"{build}: a worker writes to {now:,} KiB in the case '{case}', it was {then:,}",
                            "the gain may not be paid with memory. Reuse what the worker has"))
    return bad + dearer(found, today, limits)


def dearer(now, before, limits):
    """Kinds of instructions that got dearer for the same gas."""
    return [(f"{build}: '{kind}' costs {n:g} instructions for a unit of gas, it was {before[build]['dear'][kind]:g}",
             "a contract can run nothing but this. Make the worst case as cheap as before")
            for build in now if build in before for kind, n in now[build]["dear"].items()
            if n > before[build]["dear"][kind] * limits["case"]]


def table(found, today):
    lines = ["| Budget | " + " | ".join(f"{b} | at the start" for b in found) + " |",
             "| --- |" + " ---: | ---: |" * len(found)]

    def row(what, get, form="{:,}"):
        cells = []
        for build, x in found.items():
            start = today.get(build)
            cells += [form.format(get(x)), form.format(get(start)) if start else ""]
        lines.append(f"| {what} | " + " | ".join(cells) + " |")
    row("Tables and constants, bytes", lambda x: x["tables"] * 1024 + x["constants"])
    row("Machine code, bytes", lambda x: x["code"])
    row("Time to make the tables, times a fixed computation", lambda x: x["ratio"], "{:.2f}")
    row("Instructions to make the tables", lambda x: x["create"])
    first = next(iter(found.values()))
    for case in first["memory"]:
        row(f"KiB a worker writes to: {case}", lambda x: x["memory"].get(case, 0))
    for kind in first["dear"]:
        row(f"Instructions for one gas: {kind}", lambda x: x["dear"].get(kind, 0), "{:.3f}")
    return "\n".join(lines)


# ---- Stage 6 --------------------------------------------------------------------------

def slower(now, base, limits):
    """(what, what to do) for each kind of call that needs too many more instructions."""
    return [(f"{build}: '{case}' needs {n:,} instructions, {n/base[build]['cases'][case]-1:+.1%}",
             "a gain in one place may not be paid in another. Repair this case")
            for build in now for case, n in now[build]["cases"].items()
            if n > base[build]["cases"][case] * limits["case"]]


def gains(new, old, folders, build):
    """Share of the mix's instructions that went away, for each set of inputs."""
    jobs = {}
    for i, folder in enumerate(folders):
        for tree in (new, old):
            command = [program(tree, build), folder / "mix-class.txt", folder / "mix.txt"]
            for text in ("each * 1\n", "each - 1\n"):
                jobs[i, tree, text] = command, text
    n = counted(jobs)
    cost = {(i, tree): n[i, tree, "each * 1\n"] - n[i, tree, "each - 1\n"] for i, tree, _ in jobs}
    return [1 - cost[i, new] / cost[i, old] for i in range(len(folders))]


def times(new, old, folder, build, pairs=24):
    """Old time divided by new time of the mix, with its interval, and how far a program is
    from itself. The two take turns in new processes, and take turns at going first."""
    if hasattr(os, "sched_setaffinity"):
        os.sched_setaffinity(0, {max(os.sched_getaffinity(0))})

    def one(tree):
        return driver(tree, build, folder, "mix.txt", "each * 1\neach * 2")[1][3]

    def ratios(a, b):
        found = []
        for i in range(pairs):
            x, y = (one(a), one(b)) if i % 2 else reversed((one(b), one(a)))
            found.append(y / x)
        return found
    ratio, same = ratios(new, old), ratios(old, old)
    return median(ratio), *report.interval(ratio), abs(median(same) - 1)


def load():
    return json.loads(BUDGETS.read_text())


def average(runs):
    """The mean of each number in dictionaries of the same shape."""
    if isinstance(runs[0], dict):
        return {k: average([r[k] for r in runs]) for k in runs[0]}
    mean = sum(runs) / len(runs)
    return round(mean) if isinstance(runs[0], int) else round(mean, 3)


if __name__ == "__main__":
    # Store the costs that `make judge ONLY=budgets` printed as those of the start. Give it
    # runs with several seeds, because the inputs move each number a little.
    budgets, runs = load(), {}
    for line in sys.stdin:
        if line.startswith("measured: "):
            for name, found in json.loads(line[10:]).items():
                runs.setdefault(name, []).append(
                    {b: {k: x[k] for k in ("code", "tables", "constants", "ratio", "create", "mix", "memory", "dear")}
                     for b, x in found.items()})
    budgets["today"].update({name: average(found) for name, found in runs.items()})
    BUDGETS.write_text(json.dumps(budgets, indent=2) + "\n")
