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
import struct
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path[:0] = [str(HERE), str(ROOT / "bench/public"), str(ROOT / "tests")]
import cases  # noqa: E402
import count  # noqa: E402
import mix  # noqa: E402
import play  # noqa: E402
import probe  # noqa: E402
import report  # noqa: E402

BUDGETS = HERE / "budgets.json"
BUILDS = ("portable", "tuned")
RARE = ("tree ", "all trees")                       # how the names of rare work begin
# Four calls with 3,000 hashes each fill a cache of 4,096 results.
FULL = {"pedersen": (4, 3000)}
# Calls that are also counted while the worker records the registers before each step. The
# step loop is a large part of them. The rest of the VM does not know about the record.
TRACED = {"everyday": "mix.txt", "transfer": "mix.txt", "nested": "others.txt", "blake": "others.txt",
          "arithmetic": "others.txt", "dictionary": "others.txt"}
FILES = ((mix.CALLS, "mix.txt"), (mix.OTHERS, "others.txt"), (FULL, "full.txt"))
# A result may not depend on the CPU, the clock or another thread, and nothing may reach
# around the C library. The x87 instructions, which all begin with f, have no use here
# either, and they work with other precision under Valgrind.
FORBIDDEN = {
    "x86_64": re.compile(r"\t(syscall|sysenter|int|cpuid|xgetbv|rdtscp?|rdrand|rdseed|rdpmc|f[a-z0-9]+)\b"),
    "aarch64": re.compile(r"\t(svc|mrs)\b")}
# The portable build has to run on every x86-64 CPU.
NEWER = re.compile(r"\t(v[a-z0-9]+|mulx|adcx|adox|andn|rorx|sarx|shlx|shrx|bextr|bls[ir]|pdep|pext|popcnt|lzcnt)\b")


def out(command, **more):
    return subprocess.run([str(x) for x in command], check=True, text=True, capture_output=True, **more).stdout


def objects(tree, build):
    """The object files of one build. The tuned ones are those of `make mix`."""
    folder = tree / "build" / ("bench/parts" if build == "tuned" else "")
    return [folder / f"{f.stem}.o" for f in sorted((tree / "src").glob("*.c"))]


def loaded(data):
    """{kind: bytes} of what an ELF object brings into memory. The flags of a section decide
    and not its name, which the author of the code can choose."""
    if data[:6] != b"\x7fELF\x02\x01":
        raise SystemExit("not a 64-bit ELF object")
    table, = struct.unpack_from("<Q", data, 0x28)
    width, count, names = struct.unpack_from("<HHH", data, 0x3A)
    rows = [struct.unpack_from("<IIQQQQ", data, table + i*width) for i in range(count)]
    size = Counter()
    for name, _, flags, _, _, n in rows:
        text = data[rows[names][4] + name:]
        relocated = text[:text.index(b"\0")].startswith(b".data.rel.ro")     # constants with addresses
        if flags & 2:                                                        # it takes memory
            size["writable" if flags & 1 and not relocated else "code" if flags & 4 else "constants"] += n
    return size


def functions(files):
    """{file and function: bytes}. The parts and copies that GCC makes of a function count with it.
    In a build whose files are joined, a static function has the name of its file in front."""
    size = Counter()
    for file in files:
        for line in out(["nm", "-S", file]).splitlines():
            row = line.split()
            if len(row) == 4 and row[2] in "tTwW":
                name = row[3].removeprefix(f"{file.stem}.").split(".")[0]
                size[f"{file.stem}: {name}"] += int(row[1], 16)
    return size


def anatomy(tree, build):
    """Bytes of code, constants and writable data, and what the objects ask of others."""
    files = objects(tree, build)
    size = sum((loaded(f.read_bytes()) for f in files), Counter())
    names = [line.split() for line in out(["nm", *files]).splitlines()]
    size["writable"] += sum(int(x[0], 16) for x in names if len(x) == 3 and x[1] == "C")
    here = {x[2] for x in names if len(x) == 3}
    asked = sorted({x[1] for x in names if len(x) == 2 and x[0] in "Uwv"} - here)
    text, cpu = out(["objdump", "-d", "--no-show-raw-insn", *files]), platform.machine()
    odd = {m[1] for m in FORBIDDEN[cpu].finditer(text)}
    if cpu == "x86_64" and build == "portable":
        odd |= {m[1] for m in NEWER.finditer(text)}
    return dict(code=size["code"], constants=size["constants"], writable=size["writable"], asks=asked, odd=sorted(odd),
                functions=functions(files))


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
    """{name: instructions} and {name: what it printed} for {name: (command, text)}. Counts
    do not change when others run."""
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        done = dict(zip(jobs, pool.map(lambda job: count.counted(*job), jobs.values())))
    return {name: n for name, (n, _) in done.items()}, {name: said for name, (_, said) in done.items()}


def receipts(said):
    """What `each` says without the time: calls, steps, gas and the digest of all receipts."""
    return " ".join(said.split()[:4])


def write(folder, seed):
    mix.write(folder, seed)
    (folder / "full.txt").write_text(mix.text(FULL, seed))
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
            "load": (plain + [folder / "mix.txt"], "load - 8\n"), "read": (plain + [folder / "mix.txt"], ""),
            "create": (plain + [folder / "mix.txt"], "create - 1\n"),
            "worker": (plain + [folder / "others.txt"], "fresh nothing 8\n")}
    for kinds, file in FILES[:2]:
        for name in kinds:
            jobs["call " + name] = plain + [folder / file], f"each {name} 1\n"
    # Two numbers of rounds, because the first round also makes a digest of the rows.
    for name, file in TRACED.items():
        for rounds in (1, 2):
            jobs[f"traced {name} {rounds}"] = plain + [folder / file], f"traced {name} {rounds}\n"
    small = [f"{how} loop {name}" for how, name in count.TRACED]
    for what, (how, name) in zip(small, count.TRACED):
        for rounds in (1, 2):
            jobs[f"{what} {rounds}"] = [tool.with_name("rows"), how, name, rounds], ""
    for i in range(len(dear)):
        for rounds in (1, 0):
            jobs[f"dear {i} {rounds}"] = [tool, folder / "probe-class.txt", folder / f"dear-{i}.txt"], \
                "each * 1\n" if rounds else "each - 1\n"
    n, said = counted(jobs)
    # The counted run and one without Valgrind, of all cases.
    answers = {name: receipts(x) for name, x in said.items() if name.startswith(("mix", "call", "dear"))}
    answers["worker"] = said["worker"].strip()
    for name in TRACED:
        with_rows, plain_run = (said[x].split()[:3] for x in (f"traced {name} 1", "call " + name))
        if with_rows != plain_run:
            raise SystemExit(f"'{name}' does other work while its registers are recorded: calls, steps and gas are "
                             f"{with_rows}, not {plain_run}")
    traced = [f"traced {name}" for name in TRACED] + small
    answers.update({name: receipts(said[name + " 2"]) for name in traced})
    for _, file in FILES:
        answers[f"{file} without Valgrind"] = " ".join(map(str, driver(tree, build, folder, file, "each * 1")[0][:4]))
    found = {name[5:]: n[name] - n["none"] for name in jobs if name.startswith("call ")}
    found.update({name: n[name + " 2"] - n[name + " 1"] for name in traced})
    found["load the class"] = (n["load"] - n["none"]) // 8
    found["first call of a worker"] = (n["worker"] - n["none"]) // 8
    # The first engine of a process, and the yardstick.
    return dict(mix=n["mix"] - n["none"], cases=found, create=n["create"] - n["read"], answers=answers,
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


def rare(tree):
    """{build: (instructions, answers)} of what the kinds of calls above need seldom or never:
    trees of calls with every syscall, metered by gas and by steps and with holes counted."""
    trees, everything = {}, ""
    for run in play.split((tree / "tests/starknet/play.txt").read_text().split("\n", 1)[1])[0]:
        name, contract = run.split()[1:3]
        everything += run
        if not name.startswith("random"):
            trees[f"tree {name} {contract}"] = run
    head = play.class_text(json.loads((tree / "tests/starknet/play.casm.json").read_text()))
    found = {}
    for build in BUILDS:
        program = tree / "build/bench" / build / "play"
        jobs = {name: ([program, "5"], head + run) for name, run in {**trees, "": ""}.items()}
        jobs["all trees, counting holes"] = [program, "3"], head + everything
        n, said = counted(jobs)
        found[build] = {name: n[name] - n[""] for name in n if name}, said
    return found


def creation(tree, build, folder):
    """Time to make the first engine of a process, as a multiple of a fixed computation."""
    rows = [driver(tree, build, folder, "mix.txt", "create - 1")[0] for _ in range(15)]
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

def over(found, limits, today, code_most):
    """Every budget that does not hold, as (what is over, what to do). `code_most` has the
    machine code in bytes that a build may take, where that is agreed and not a factor."""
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
                        "a result may not depend on the CPU or the clock, floating point has no use here, and the "
                        "portable build runs on every CPU. Leave the choice to the build flags"))
        if not start:
            continue
        if build in code_most and x["code"] > code_most[build]:
            bad.append((f"{build}: machine code, bytes: {x['code']:,}, the limit is {code_most[build]:,}",
                        "do less of it, or give it up"))
        for what, now, then, factor in (("machine code, bytes", 0 if build in code_most else x["code"], start["code"],
                                         limits["code"]),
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
            if n > before[build]["dear"].get(kind, n) * limits["case"]]


def table(found, base, today):
    """The base ran the same inputs a moment ago. The start is what budgets.json has."""
    lines = ["| Budget | " + " | ".join(f"{b} | base | at the start" for b in found) + " |",
             "| --- |" + " ---: | ---: | ---: |" * len(found)]

    def row(what, get, form="{:,}"):
        cells = []
        for build, x in found.items():
            start = today.get(build)
            cells += [form.format(get(x)), form.format(get(base[build])), form.format(get(start)) if start else ""]
        lines.append(f"| {what} | " + " | ".join(cells) + " |")
    row("Tables and constants, bytes", lambda x: x["tables"] * 1024 + x["constants"])
    row("Machine code, bytes", lambda x: x["code"])
    row("Time to make the tables, times a fixed computation", lambda x: x["ratio"], "{:.2f}")
    row("Instructions to make the tables", lambda x: x["create"])
    first = next(iter(found.values()))
    for case in first["memory"]:
        row(f"KiB a worker writes to: {case}", lambda x: x["memory"].get(case, 0))
    for kind in first["dear"]:
        row(f"Instructions for one gas: {kind}", lambda x: x["dear"].get(kind, float("nan")), "{:.3f}")
    return "\n".join(lines)


def grown(found, base, most=30):
    """The functions whose code grew most, for whoever has to make it smaller."""
    lines = []
    for build, x in found.items():
        now, then = x["functions"], base[build]["functions"]
        more = {name: now[name] - then[name] for name in now if now[name] > then[name]}
        if x["code"] > base[build]["code"]:
            lines.append(f"{build}: {x['code'] - base[build]['code']:+,} bytes of code. " + ", ".join(
                f"{name} {more[name]:+,} to {now[name]:,}" for name in sorted(more, key=lambda n: -more[n])[:most]))
    return "\n".join(lines)


# ---- Stage 6 --------------------------------------------------------------------------

def other_answers(now, base):
    """(what, what to do) if a run whose cost was measured gave another receipt than the base."""
    return [(f"{build}: '{name}' gives other receipts than before: {now[build]['answers'][name]}, "
             f"it was {said}", "a wrong answer has no cost. The two runs had the same inputs. "
             "`show NAME 1` of bench/public/drive.c prints the results of each call")
            for build in base for name, said in base[build]["answers"].items() if now[build]["answers"][name] != said]


def slower(now, base, today, limits):
    """(what, what to do) for each kind of call that needs too many more instructions than
    the base or than at the start, or far fewer than one idea can explain. The rare work has
    a wider limit, because its programs of a few steps are mostly the way in and out."""
    bad = []
    for build in now:
        start = today.get(build, {}).get("cases", {})
        for case, n in now[build]["cases"].items():
            then, rare = base[build]["cases"][case], case.startswith(RARE)
            if n > then * limits["rare" if rare else "case"]:
                bad.append((f"{build}: '{case}' needs {n:,} instructions, {n/then-1:+.1%}",
                            "a gain in one place may not be paid in another. Repair this case"))
            elif case in start and n > start[case] * limits["rare" if rare else "creep"]:
                bad.append((f"{build}: '{case}' needs {n:,} instructions, {n/start[case]-1:+.1%} since the start",
                            "small losses of several changes have added up. Win some of it back first"))
            if n < then * limits["fall"] and not rare:
                bad.append((f"{build}: '{case}' needs only {n:,} instructions, {n/then-1:+.1%}",
                            "that is more than one idea explains, so look where the work went. If the gain is real, "
                            "lower `fall` in research/budgets.json in its own pull request first and say why"))
    return bad


def rare_table(now, base):
    """Where the rare work changed most."""
    lines = []
    for build in now:
        change = {x: n / base[build]["cases"][x] - 1 for x, n in now[build]["cases"].items() if x.startswith(RARE)}
        most = max(change, key=lambda x: abs(change[x]))
        lines.append(f"{build}: {len(change)} trees of calls with all syscalls. The largest change is {change[most]:+.1%}, in '{most}'.")
    return "\n".join(lines)


def gains(new, old, folders, build):
    """Share of the mix's instructions that went away, for each set of inputs, and if all
    receipts are the same."""
    jobs = {}
    for i, folder in enumerate(folders):
        for tree in (new, old):
            command = [program(tree, build), folder / "mix-class.txt", folder / "mix.txt"]
            for text in ("each * 1\n", "each - 1\n"):
                jobs[i, tree, text] = command, text
    n, said = counted(jobs)
    cost = {(i, tree): n[i, tree, "each * 1\n"] - n[i, tree, "each - 1\n"] for i, tree, _ in jobs}
    same = all(receipts(said[i, new, "each * 1\n"]) == receipts(said[i, old, "each * 1\n"]) for i in range(len(folders)))
    return [1 - cost[i, new] / cost[i, old] for i in range(len(folders))], same


def times(new, old, folder, build, pairs=24):
    """Old time divided by new time of the mix, with its interval, and how far a program is
    from itself. The two take turns in new processes, and take turns at going first."""
    if hasattr(os, "sched_setaffinity"):
        os.sched_setaffinity(0, {max(os.sched_getaffinity(0))})

    def one(tree):
        return driver(tree, build, folder, "mix.txt", "each * 1\neach * 2")[1][4]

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
        # Each step prints what it measured, so not every run has everything.
        names = dict.fromkeys(k for r in runs for k in r)
        return {k: average([r[k] for r in runs if k in r]) for k in names}
    mean = sum(runs) / len(runs)
    return round(mean) if isinstance(runs[0], int) else round(mean, 3)


if __name__ == "__main__":
    # Store the costs that `make judge ONLY=budgets,score` printed as those of the start. Give
    # it runs with several seeds, because the inputs move each number a little.
    budgets, runs = load(), {}
    for line in sys.stdin:
        if line.startswith("measured: "):
            for name, found in json.loads(line[10:]).items():
                runs.setdefault(name, []).append(
                    {b: {k: x[k] for k in ("code", "tables", "constants", "ratio", "create", "mix", "memory", "dear", "cases")
                         if k in x} for b, x in found.items()})
    budgets["today"].update({name: average(found) for name, found in runs.items()})
    text = json.dumps(budgets, indent=2)
    BUDGETS.write_text(re.sub(r"\{[^{}]*\}", lambda m: " ".join(m[0].split()), text) + "\n")   # numbers on one line
