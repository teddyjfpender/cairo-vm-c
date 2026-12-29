"""Do instructions really run in groups while the registers are recorded?

    python3 tests/groups.py                      run the tests of groups and check it
    python3 tests/groups.py PROGRAM.c ARGUMENT.. run any program and only print the table

The result of a group is that of single steps, so no ordinary test can see one. This puts
a counter behind each place in a copy of src/ that takes more than one step at once, and
changes nothing else. A place that is no longer there stops this check."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
CC = shlex.split(os.environ.get("CC", "cc"))
FLAGS = ["-std=c89", "-O1", "-DCVM_USE_SIMD", "-DCVM_BLAKE_WIDTH=8"]
KINDS = ["generated code", "equal appends", "reads through a pointer", "BLAKE2s", "any appends", "prepared appends", "prepared arithmetic"]
MODULE, EQUAL, INDIRECT, BLAKE, APPENDS, PREPARED, CALCULATIONS = range(7)
OLD, CLASS = "loop of cvm_run", "loop of a class"
# (loop, kind, file, the line that made n steps, how many)
PLACES = [
    (OLD, MODULE, "cpu.c", "            n = v->module ? v->module->dispatch(v,budget-completed,stop,h) : 0;", "n"),
    (OLD, INDIRECT, "cpu.c", "                n = indirect_run(v,plan,budget-completed,stop,h,NULL,NULL,NULL);", "n"),
    (OLD, EQUAL, "cpu.c", "                n = cvm_append(v, &plan->insn, n);", "n"),
    (OLD, BLAKE, "cpu.c", "                n = cvm_blake_run(v,budget-completed,stop,h);", "n"),
    (CLASS, MODULE, "class_loop.h", "            i = v->module->dispatch(v,budget-n,stop,h);", "i"),
    (CLASS, EQUAL, "class_loop.h", "            i = cvm_append(v,d,i);", "i"),
    (CLASS, INDIRECT, "class_loop.h",
     "                i = indirect_run(v,z,budget-n,stop,h,rows ? rows+(n-omit) : NULL,marks,touch);", "i"),
    (CLASS, BLAKE, "class_loop.h", "                i = cvm_blake_run(v,budget-n,stop,h);", "i"),
    (CLASS, CALCULATIONS, "class_loop.h",
     "                    i = cvm_calculation_run(v,h,length,halt,marks);", "i"),
    (CLASS, PREPARED, "class_loop.h",
     "                    i = cvm_append_run(v,h,(unsigned)(op-OP_RUN),budget-n,halt,marks);", "i"),
    (CLASS, APPENDS, "class_loop.h", "            if (marks) omit += ap-v->r.ap;", "ap-v->r.ap"),
]
ENDS = [("cpu.c", "    *done = completed;", "trace", "completed", 0), ("class_loop.h", "    *done = n;", "rows", "n", 1)]
HEADER = """#ifndef HITS_H
#define HITS_H
#include <stddef.h>
void hit(int place, int rows, size_t steps);
void finished(int loop, int rows, size_t steps);
#endif
"""
COUNTERS = """#include <stdio.h>
#include <stdlib.h>
#include "hits.h"
static unsigned long hits[%d][2][3], steps[2][2];
void hit(int place, int rows, size_t n)
{
    ++hits[place][rows][0];
    if (n > 1) { ++hits[place][rows][1]; hits[place][rows][2] += n; }
}
void finished(int loop, int rows, size_t n) { steps[loop][rows] += n; }
__attribute__((destructor)) static void report(void)
{
    FILE *f = fopen(getenv("HITS"),"a");
    size_t i, j;
    if (!f) abort();
    for (i = 0; i < sizeof hits/sizeof *hits; ++i) for (j = 0; j < 2; ++j)
        fprintf(f,"%%lu %%lu %%lu\\n",hits[i][j][0],hits[i][j][1],hits[i][j][2]);
    for (i = 0; i < 2; ++i) fprintf(f,"%%lu %%lu 0\\n",steps[i][0],steps[i][1]);
    fclose(f);
}
""" % len(PLACES)


def plant(src):
    """The counters. Every line stays, so this is the loop that ships."""
    (src / "hits.h").write_text(HEADER)
    (src / "hits.c").write_text(COUNTERS)
    text = {f: (src / f).read_text() for f in ("cpu.c", "class_loop.h")}

    def put(file, line, new):
        if text[file].count(line + "\n") != 1:
            raise SystemExit(f"src/{file} has changed, count this place again: {line.strip()}")
        text[file] = text[file].replace(line + "\n", new + "\n")
    for i, (_, kind, file, line, n) in enumerate(PLACES):
        rows = "trace" if file == "cpu.c" else "rows"
        when = "if (v->module) " if kind == MODULE else ""
        put(file, line, "{\n%s\n%shit(%d,%s != NULL,%s);\n}" % (line, when, i, rows, n))
    for file, line, rows, n, loop in ENDS:
        put(file, line, "%s\nfinished(%d,%s != NULL,%s);" % (line, loop, rows, n))
    for file, new in text.items():
        (src / file).write_text('#include "hits.h"\n' + new)


def counted(work, jobs, quiet=True):
    """{(place, rows): (tries, groups, steps)} and the steps of each loop, over all jobs."""
    plant(shutil.copytree(ROOT / "src", work / "src"))
    objects = []
    for source in sorted((work / "src").glob("*.c")):
        objects.append(str(source.with_suffix(".o")))
        subprocess.run([*CC, *FLAGS, f"-I{ROOT}/include", "-c", str(source), "-o", objects[-1]], check=True)
    os.environ["HITS"] = str(work / "hits")
    for sources, arguments in jobs:
        subprocess.run([*CC, *FLAGS, f"-I{ROOT}/include", f"-I{work}/src", f"-I{ROOT}/examples", *map(str, sources),
                        *objects, "-o", str(work / "program")], check=True)
        subprocess.run([str(work / "program"), *arguments], check=True, stdout=subprocess.DEVNULL if quiet else None)
    lines = [list(map(int, x.split())) for x in (work / "hits").read_text().splitlines()]
    size = 2*len(PLACES) + 2
    sums = [[sum(x) for x in zip(*lines[i::size])] for i in range(size)]
    return {(i//2, i % 2): tuple(sums[i]) for i in range(2*len(PLACES))}, sums[-2:]


def table(found, steps):
    out = ["| Loop | Group | Rows | Tries | Groups | Steps in groups |", "| --- | --- | --- | ---: | ---: | ---: |"]
    for (place, rows), (tries, groups, n) in found.items():
        if tries:
            out.append(f"| {PLACES[place][0]} | {KINDS[PLACES[place][1]]} | {'yes' if rows else 'no'} | "
                       f"{tries:,} | {groups:,} | {n:,} |")
    for loop, (plain, traced, _) in zip((OLD, CLASS), steps):
        out.append(f"| {loop} | all steps | yes / no | | | {traced:,} / {plain:,} |")
    return "\n".join(out)


def untraced():
    """The loop without rows is compiled without the lines for groups that keep them. They
    would never run there, but GCC's code with them needed up to 7% more for calls and jumps."""
    # (file, calls of group_rows and run_rows, places that store the registers of one step)
    # Prepared arithmetic and appends share run_rows. Modules and BLAKE2s each call group_rows.
    # Metering has three extra sites for modules, BLAKE2s and fallback.
    for file, *wanted in ("cpu.c", 0, 3), ("touch.c", 3, 7):
        text = subprocess.run([*CC, *FLAGS, f"-I{ROOT}/include", "-E", str(ROOT / "src" / file)], check=True,
                              text=True, capture_output=True).stdout
        loop = text[text.index("static CvmError run_class("):]
        loop = loop[:loop.index("\n}\n")]
        found = [loop.count("group_rows(p,")+loop.count("run_rows(plan,"), loop.count("rows[n-omit] = v->r;")]
        if found != wanted:
            raise SystemExit(f"src/{file}: the loop of a class writes rows of groups and of steps in {found} places, not {wanted}")


def main():
    with TemporaryDirectory() as tmp:
        if sys.argv[1:]:
            print(table(*counted(Path(tmp), [([sys.argv[1]], sys.argv[2:])], quiet=False)))
            return
        untraced()
        generated = [ROOT / f"build/cvm_{name}.c" for name in ("pair", "block", "mixed")]
        found, steps = counted(Path(tmp), [([ROOT / "tests/steps.c"], []), ([ROOT / "tests/aot.c", *generated], [])])
    print(table(found, steps))
    never = [f"{PLACES[place][0]}: {KINDS[PLACES[place][1]]}" for (place, rows), (_, groups, _) in found.items()
             if rows and not groups]
    if never:
        raise SystemExit("never more than one step at once while registers are recorded: " + ", ".join(never))
    print("groups: every kind ran while the registers were recorded")


if __name__ == "__main__":
    main()
