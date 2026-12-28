"""Check the class runner's specialized guards on the Lean-generated image."""
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from verify_c import reach, verify

ROOT = Path(__file__).resolve().parents[2]


def check(name, tmp, assertions, goals, *flags):
    args = ["--64", "-DCVM_PORTABLE_CARRY", "-Iinclude", "-Isrc", "-I" + tmp, *flags,
            "formal/source/fast_hint.c", "src/plan.c", "src/hints.c", "src/decode.c", "src/felt.c",
            "src/store.c",
            "--function", name, "--unwind", "15", "--pointer-overflow-check",
            "--drop-unused-functions", "--slice-formula", "--sat-solver", "cadical"]
    label = " ".join([name, *flags])
    # CBMC's own models of calloc and malloc bring two assertions each.
    verify(label, {"prepare_frame": 2, "calloc": 2, "malloc": 2, name: assertions},
           args + ["--unwinding-assertions"])
    reach(label, goals, args)


if __name__ == "__main__":
    os.chdir(ROOT)
    with TemporaryDirectory() as tmp:
        subprocess.run([os.environ.get("LEAN", "lean"), "-DwarningAsError=true", "--run",
                        "formal/Hints.lean", str(Path(tmp) / "hint_image.h")], check=True)
        check("fast_ranges", tmp, 10, 8)
        check("fast_product", tmp, 7, 2, "-DTRACE_PRODUCT")
        check("fast_product", tmp, 7, 2, "-DTRACE_PRODUCT", "-DCVM_USE_INT128")
        check("fast_equality", tmp, 2, 4)
        check("fast_equality", tmp, 2, 4, "-DCVM_USE_INT128")
