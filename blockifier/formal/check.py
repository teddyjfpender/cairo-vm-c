"""Run CBMC against state.c, including its actual hash and linear probe."""
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "formal" / "source"))
from verify_c import reach, run, verify


def arguments(function, *flags):
    return [
        "--64", "--function", function,
        "--unwind", "3" if function == "absent" else "4",
        "--slice-formula", "--no-sat-preprocessor", "--drop-unused-functions",
        *flags, "-I", "blockifier", "-I", "include", "blockifier/formal/overlay.c",
    ]


def negative_control():
    """The oracle and bucket postcondition must each detect a realistic fault."""
    text = (ROOT / "blockifier/state.c").read_text()
    changes = [
        ("&parent->cells[id - 1].value, &c->initial",
         "&parent->cells[id - 1].value, &c->value"),
        ("&s->cells[--n]", "&s->cells[s->used - n--]"),
    ]
    for old, bad in changes:
        if text.count(old) != 1:
            raise SystemExit(f"Refresh mutation anchor {old!r} after changing state.c")
        text = text.replace(old, bad)
    with TemporaryDirectory() as temp:
        (Path(temp) / "state.c").write_text(text)
        code, rows = run("negative control", arguments(
            "collision", "-I", temp, "--unwinding-assertions"))
    failures = {p["property"] for r in rows for p in r.get("result", [])
                if p["status"] != "SUCCESS"}
    if code != 10 or failures != {"collision.assertion.2", "collision.assertion.5"}:
        raise SystemExit(f"Expected both implanted faults, got {failures}, CBMC exit {code}")
    print("Detected final-value validation and forward probe-chain deletion", flush=True)


def main():
    os.chdir(ROOT)
    os.environ["PATH"] = os.pathsep.join([str(ROOT / "build/tools/bin"), os.environ["PATH"]])
    subprocess.run([sys.executable, "-IB", "formal/toolchain.py", "need", "cbmc"], check=True)
    for label, function, count, flags in [
        ("symbolic absent storage key", "absent", 1, []),
        ("storage collision and sparse clear", "collision", 5, []),
        ("nonce collision and dense clear", "collision", 5, ["-DNONCE", "-DCAPACITY=32"]),
    ]:
        verify(label, {function: count},
               arguments(function, *flags, "--unwinding-assertions"))
    reach("accepted write, stale reverted read and stale first read", 3, arguments("collision"))
    negative_control()


if __name__ == "__main__":
    main()
