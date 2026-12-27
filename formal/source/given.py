"""Prove what given.c says, then plant faults that each proof must reject."""
from concurrent.futures import ThreadPoolExecutor
from itertools import product
import os
from pathlib import Path
import shutil
import time
from tempfile import TemporaryDirectory
from verify_c import check, reach, run, verify

ROOT = Path(__file__).resolve().parents[2]
SOURCES = ["rules", "info", "state", "store", "cpu", "decode", "felt", "engine"]
WRITER = ["info"]                       # all that the writer calls
CHECKS = ["--bounds-check", "--pointer-check", "--signed-overflow-check", "--pointer-overflow-check",
          "--unwinding-assertions"]
WRAP = "--unsigned-overflow-check"      # not where cpu.c subtracts by adding
# The proof, its assertions, its loops and the faults planted for it.
PROOFS = {
    "prices": (9, ["--unwind", "26", WRAP], {
        "one price is not written": ("src/rules.c", "for (i = 0; i < CVM_PRICES; ++i) {\n        price",
                                     "for (i = 0; i+1 < CVM_PRICES; ++i) {\n        price"),
        "a fixed price": ("src/rules.c", "limb[0] = price;", "limb[0] = i ? price : 4050;"),
        "zero is accepted": ("src/rules.c", "!x || x > fields[i].most", "x > fields[i].most"),
        "a price of zero is accepted":
            ("src/rules.c", "(price && price <= NARROW)", "price <= NARROW"),
        "a free builtin has no price":
            ("src/rules.c", "if (price == CVM_NO_PRICE) continue;", "if (price >= CVM_FREE) continue;"),
    }),
    # This harness has exactly one instruction and no hints. Prove the
    # hint interval is empty with an unwinding assertion instead of
    # expanding a symbolic hint index through eight copies of six reads.
    # The registers, instruction, error and price cells remain arbitrary.
    "verdict": (2, ["--unwind", "9", "--unwindset", "execute.0:2,hint_doubtful.1:1",
                    "--symex-cache-dereferences", "--no-sat-preprocessor"], {
        "a failed read of a price ends the call":
            ("src/rules.c", "for (i = 0; i < 3; ++i) if (cvm_price_lacks(f,at[i])) return 1;", ""),
        "nobody asks about prices":
            ("src/call.c", "if (!f->image->legacy && cvm_price_missed(f,h))", "if (0)"),
    }),
    "forms": (11, ["--unwind", "5", WRAP], {
        "any version is accepted": ("src/info.c", "return v->limb[0] <= 3 && ", "return "),
        "version 3 without bounds is accepted": ("src/info.c", "if (!tx->bounds)", "if (0)"),
        "a signed transaction is accepted as the default view":
            ("src/info.c", "&& !t->signature_count", ""),
        "a flag changes an old transaction":
            ("src/info.c", "if (t.version.limb[0] != 3) return t;", ""),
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
SHOWN.append(["-DFRESH=1", "-DLENGTHS={0,3,0,0,0}"])  # Blockifier default
PLANTED = ["-DFRESH=1", "-DLENGTHS={1,2,1,2,1}"]        # the shape for the faults
MALLOC = 2                              # assertions in CBMC's own malloc


def command(name, root):
    files = WRITER if name in ("shown", "sizes") else SOURCES
    return ["--64", "-DCVM_PORTABLE_CARRY", f"-I{root}/include", f"-I{root}/src",
            f"{root}/formal/source/given.c", *(f"{root}/src/{s}.c" for s in files),
            "--function", name, *PROOFS[name][1], *CHECKS,
            "--slice-formula", "--drop-unused-functions", "--verbosity", "6"]


def prove(name):
    verify(f"given {name}", {name: PROOFS[name][0]}, command(name, ROOT))


def prove_shape(shape):
    check(f"given shown {' '.join(shape)}", {"shown": PROOFS["shown"][0], "malloc": MALLOC},
          [*command("shown", ROOT), *shape])


def cover():
    reach("given verdict", 2, [a for a in command("verdict", ROOT) if a not in CHECKS])
    reach("given forms", 3, [a for a in command("forms", ROOT) if a not in CHECKS and a != WRAP])


def plant(name, fault):
    """The proof must fail in a copy of the files with this fault."""
    file, old, new = PROOFS[name][2][fault]
    with TemporaryDirectory() as directory:
        here = Path(directory)
        for part in ("include", "src"):
            shutil.copytree(ROOT/part, here/part)
        (here/"formal/source").mkdir(parents=True)
        shutil.copy(ROOT/"formal/source/given.c", here/"formal/source")
        text = (here/file).read_text()
        if text.count(old) != 1:
            raise SystemExit(f"{file} has changed, plant again: {fault}")
        (here/file).write_text(text.replace(old, new))
        code, rows = run(fault, command(name, here) + (PLANTED if name == "shown" else []))
    failed = [p["description"] for row in rows for p in row.get("result", [])
              if p["status"] == "FAILURE"]
    if code != 10 or not failed:
        raise SystemExit(f"given {name}: not rejected, CBMC exit {code}: {fault}")
    print(f"rejected: {fault}, {failed[0]}", flush=True)


def main():
    problems = []
    start = time.time()
    with ThreadPoolExecutor(int(os.environ.get("SOURCE_JOBS", "1"))) as pool:
        # The long ones first.
        tasks = [pool.submit(cover)]
        tasks += [pool.submit(prove, name) for name in ("verdict", "prices", "forms", "sizes")]
        tasks += [pool.submit(plant, name, fault) for name in PROOFS for fault in PROOFS[name][2]]
        shapes = [pool.submit(prove_shape, shape) for shape in SHOWN]
        for task in [*tasks, *shapes]:
            try:
                task.result()
            except SystemExit as problem:
                print(problem, flush=True)
                problems.append(problem)
    if problems:
        raise SystemExit(f"given: {len(problems)} problems")
    print(f"given shown: {PROOFS['shown'][0]} assertions in each of {len(SHOWN)} shapes")
    print(f"given: {time.time()-start:.0f} s")


if __name__ == "__main__":
    main()
