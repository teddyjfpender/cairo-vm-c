"""Prove what given.c says, then plant faults that each proof must reject."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import redirect_stdout
from io import StringIO
from itertools import product
import os
from pathlib import Path
import shutil
import time
from tempfile import TemporaryDirectory
from verify_c import reach, run, verify

ROOT = Path(__file__).resolve().parents[2]
SOURCES = ["rules", "info", "state", "store", "cpu", "decode", "felt", "engine"]
WRITER = ["info"]                       # all that the writer calls
CHECKS = ["--bounds-check", "--pointer-check", "--signed-overflow-check", "--pointer-overflow-check",
          "--unwinding-assertions"]
WRAP = "--unsigned-overflow-check"      # not where cpu.c subtracts by adding
# The proof, its assertions, its loops and the faults planted for it.
PROOFS = {
    "prices": (9, ["--unwind", "26", WRAP], {
        "one price is not written": ("src/rules.c", "for (i = 0; i < CVM_PRICES; ++i) {\n        if",
                                     "for (i = 0; i+1 < CVM_PRICES; ++i) {\n        if"),
        "a fixed price": ("src/rules.c", "limb[0] = price_at(r,i)", "limb[0] = i ? price_at(r,i) : 4050"),
        "zero is accepted": ("src/rules.c", "if (!rule(r,i) || ", "if ("),
    }),
    "verdict": (2, ["--unwind", "9", "--unwindset", "execute.0:2"], {
        "a failed read of a price ends the call":
            ("src/rules.c", "for (i = 0; i < 3; ++i) if (cvm_price_lacks(f,at[i])) return 1;", ""),
        "nobody asks about prices": ("src/call.c", "if (cvm_price_missed(f,h))", "if (0)"),
    }),
    "forms": (6, ["--unwind", "5", WRAP], {
        "any version is accepted": ("src/info.c", "return v->limb[0] <= 3 && ", "return "),
        "version 3 without bounds is accepted": ("src/info.c", "if (exact && (", "if (0 && ("),
    }),
    "shown": (16, ["--unwind", "42", WRAP], {
        "two fields change places":
            ("src/info.h", "FELT(hash) FELT(chain_id)", "FELT(chain_id) FELT(hash)"),
        "one cell too few is planned": ("src/info.c", "n = ARRAYS_AT;", "n = ARRAYS_AT-1;"),
        "a span is one cell short":
            ("src/info.c", "data+i);\n    return put_pointer(x,s,s->end);",
             "data+i);\n    return put_pointer(x,s,s->end-(n != 0));"),
    }),
    "sizes": (3, [WRAP], {
        "a long list wraps": ("src/info.c", "if (tx->n_ > limit) return 0; n += 3*tx->n_;", "n += 3*tx->n_;"),
    }),
}


# Every form of a transaction with every combination of list lengths.
SHOWN = [["-DFRESH=0", f"-DLENGTHS={{{n},0,0,0,0}}"] for n in range(3)]
SHOWN += [["-DFRESH=1", f"-DLENGTHS={{{','.join(map(str, n))}}}"] for n in product(range(3), repeat=5)]


def command(name, loops):
    files = WRITER if name in ("shown", "sizes") else SOURCES
    return ["--64", "-DCVM_PORTABLE_CARRY", "-Iinclude", "-Isrc", "formal/source/given.c",
            *(f"src/{s}.c" for s in files), "--function", name, *loops, *CHECKS,
            "--slice-formula", "--drop-unused-functions", "--verbosity", "6"]


def prove(name):
    count, options, faults = PROOFS[name]
    args = command(name, options)
    start = time.time()
    if name == "shown":
        def one(shape):
            verify(f"given shown {' '.join(shape)}", {name: count}, [*args, *shape])
        jobs = int(os.environ.get("SOURCE_JOBS", "1"))
        with redirect_stdout(StringIO()), ThreadPoolExecutor(jobs) as pool:
            list(pool.map(one, SHOWN))
        print(f"given shown: {count} assertions in {len(SHOWN)} shapes", flush=True)
        args += ["-DFRESH=1", "-DLENGTHS={1,2,1,2,1}"]      # where the faults are planted
    else:
        verify(f"given {name}", {name: count}, args)
    if name == "verdict":
        reach("given verdict", 2, [a for a in args if a not in CHECKS])
    print(f"given {name}: {time.time()-start:.0f} s", flush=True)
    for fault, (file, old, new) in faults.items():
        original = Path(file).read_text()
        if original.count(old) != 1:
            raise SystemExit(f"{file} has changed, plant again: {fault}")
        Path(file).write_text(original.replace(old, new))
        code, rows = run(fault, args)
        Path(file).write_text(original)
        failed = [p["description"] for row in rows for p in row.get("result", [])
                  if p["status"] == "FAILURE"]
        if code != 10 or not failed:
            raise SystemExit(f"given {name}: not rejected, CBMC exit {code}: {fault}")
        print(f"rejected: {fault}, {failed[0]}", flush=True)


def main():
    problems = []
    with TemporaryDirectory() as directory:
        here = Path(directory)
        for part in ("include", "src"):
            shutil.copytree(ROOT/part, here/part)
        (here/"formal/source").mkdir(parents=True)
        shutil.copy(ROOT/"formal/source/given.c", here/"formal/source")
        os.chdir(here)
        for name in PROOFS:
            try:
                prove(name)
            except SystemExit as problem:
                print(problem, flush=True)
                problems.append(name)
        os.chdir(ROOT)
    if problems:
        raise SystemExit(f"given: not proven: {', '.join(problems)}")


if __name__ == "__main__":
    main()
