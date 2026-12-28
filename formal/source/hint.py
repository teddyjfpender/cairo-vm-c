"""Check the production divmod proposal and CASM arithmetic with CBMC."""
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from verify_c import reach, verify

ROOT = Path(__file__).resolve().parents[2]
FIELD = ["src/builtin.c", "src/felt.c", "src/store.c"]


def check(name, unwind, assertions, goals, sources=(), harness="hint.c"):
    args = ["--64", "formal/source/" + harness, *sources, "-DCVM_PORTABLE_CARRY", "-Iinclude",
            "-Isrc", "--function", name, "--unwind", str(unwind), "--pointer-overflow-check",
            "--drop-unused-functions", "--slice-formula", "--sat-solver", "cadical"]
    verify(name, {name: assertions}, args + ["--unwinding-assertions"])
    reach(name, goals, args)


if __name__ == "__main__":
    os.chdir(ROOT)
    with TemporaryDirectory() as tmp:
        subprocess.run([os.environ.get("LEAN", "lean"), "-DwarningAsError=true", "--run",
                        "formal/Hints.lean", str(Path(tmp) / "hint_image.h")], check=True)
        check("decode_image", 14, 4, 1, ["-DHINT_DECODER", "-I" + tmp, "src/decode.c"])
    # The assumptions of the checks below, proven of the code that grants the path.
    check("admission", 14, 6, 4, ["src/felt.c"], "admit.c")
    # Three disjoint tags share the same state and alias space. Separate
    # the proofs to bound peak solver memory for each comparison.
    for tag in ("CVM_LT", "CVM_LE", "Q_LT128"):
        print(f"comparison tag {tag}", flush=True)
        check("fused_jump", 6, 5, 5, ["-DPREDICATE="+tag], "compare_branch.c")
    check("appended_jump", 6, 6, 3, ["src/decode.c"], "append_branch.c")
    check("tagged", 14, 2, 2)
    check("product_bound", 34, 1, 1, FIELD)
    check("slot_guard", 14, 2, 2)
    check("input_guard", 14, 1, 4, FIELD)
    check("alias_guard", 14, 1, 1, FIELD)
    check("arithmetic", 14, 8, 5)
    check("proposal", 14, 10, 8)
    check("range_slack", 34, 3, 5, FIELD)
    check("final_equation", 34, 1, 2, FIELD)
