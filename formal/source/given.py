"""Prove what given.c says, then plant faults that each proof must reject."""
import os
from pathlib import Path
import shutil
from tempfile import TemporaryDirectory
from verify_c import reach, run, verify

ROOT = Path(__file__).resolve().parents[2]
SOURCES = ["rules", "info", "state", "store", "cpu", "felt"]
CHECKS = ["--bounds-check", "--pointer-check", "--unsigned-overflow-check", "--signed-overflow-check",
          "--pointer-overflow-check", "--unwinding-assertions"]
# The proof, its assertions, its loops and the faults planted for it.
PROOFS = {
    "prices": (9, ["--unwind", "26"], {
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
    "forms": (6, ["--unwind", "5"], {
        "any version is accepted": ("src/info.c", "return v->limb[0] <= 3 && ", "return "),
        "version 3 without bounds is accepted": ("src/info.c", "if (exact && (", "if (0 && ("),
    }),
    "shown": (16, ["--unwind", "5", "--unwindset", "shown.3:42"], {
        "two fields change places":
            ("src/info.h", "FELT(hash) FELT(chain_id)", "FELT(chain_id) FELT(hash)"),
        "one cell too few is planned": ("src/info.c", "n = ARRAYS_AT;", "n = ARRAYS_AT-1;"),
        "a span is one cell short":
            ("src/info.c", "data+i);\n    return put_pointer(x,s,s->end);",
             "data+i);\n    return put_pointer(x,s,s->end-(n != 0));"),
    }),
    "sizes": (3, [], {
        "a long list wraps": ("src/info.c", "if (tx->n_ > limit) return 0; n += 3*tx->n_;", "n += 3*tx->n_;"),
    }),
}


def command(name, loops):
    return ["--64", "-DCVM_PORTABLE_CARRY", "-Iinclude", "-Isrc", "formal/source/given.c",
            *(f"src/{s}.c" for s in SOURCES), "--function", name, *loops, *CHECKS,
            "--slice-formula", "--drop-unused-functions", "--verbosity", "6"]


def main():
    with TemporaryDirectory() as directory:
        here = Path(directory)
        for part in ("include", "src"):
            shutil.copytree(ROOT/part, here/part)
        (here/"formal/source").mkdir(parents=True)
        shutil.copy(ROOT/"formal/source/given.c", here/"formal/source")
        os.chdir(here)
        for name, (count, loops, faults) in PROOFS.items():
            args = command(name, loops)
            verify(f"given {name}", {name: count}, args)
            if name == "verdict":
                reach("given verdict", 2, args)
            for fault, (file, old, new) in faults.items():
                original = Path(file).read_text()
                if original.count(old) != 1:
                    raise SystemExit(f"{file} has changed, plant again: {fault}")
                Path(file).write_text(original.replace(old, new))
                code, rows = run(fault, args)
                failed = [p["description"] for row in rows for p in row.get("result", [])
                          if p["status"] == "FAILURE"]
                if code != 10 or not failed:
                    raise SystemExit(f"given {name}: not rejected, CBMC exit {code}: {fault}")
                print(f"rejected: {fault}, {failed[0]}", flush=True)
                Path(file).write_text(original)


if __name__ == "__main__":
    main()
