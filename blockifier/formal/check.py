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


def reuse():
    verify("session parent replacement", {"rebind": 4, "malloc": 2, "calloc": 2},
           arguments("rebind", "--unwinding-assertions"))
    reach("matching and changed replacement parents", 2, arguments("rebind"))
    source = (ROOT / "blockifier/state.c").read_text()
    clear = "bf_overlay_clear(s);"
    if source.count(clear) != 1:
        raise SystemExit("Refresh stale session control")
    with TemporaryDirectory() as temp:
        (Path(temp) / "state.c").write_text(source.replace(clear, ""))
        code, rows = run("stale session", arguments(
            "rebind", "-I", temp, "--unwinding-assertions"))
    failures = {p["property"] for r in rows for p in r.get("result", [])
                if p["status"] != "SUCCESS"}
    if code != 10 or failures != {"rebind.assertion.2", "rebind.assertion.4"}:
        raise SystemExit(f"Expected stale session contents, got {failures}, CBMC exit {code}")
    print("Detected stale state after parent replacement", flush=True)


def validation_reuse():
    for label, fn, count, goals, flags in [
        ("first stale read, validation boundary and tag", "phase", 5, 8, []),
        ("every suffix boundary without a live undo", "cuts", 2, 5, []),
        ("discard two execution reads", "discard", 9, 2, []),
        ("retain two validation reads", "discard", 9, 2, ["-DTWO"]),
    ]:
        verify(label, {fn: count}, arguments(fn, *flags, "--unwinding-assertions"))
        reach(label, goals, arguments(fn, *flags))

    source = (ROOT / "blockifier/state.c").read_text()
    boundary = "validated && i >= validated"
    for label, fn, number, old, bad in [
        ("reuse a stale validation", "phase", 2, boundary, "validated && i+1 >= validated"),
        ("miss a reusable validation", "phase", 2, boundary, "validated && i > validated"),
        ("tag the first read instead of the first conflict", "phase", 5,
         "*tag = bf_read_tag(c->space,&c->address,key_of(c));",
         "*tag = bf_read_tag(s->cells->space,&s->cells->address,key_of(s->cells));"),
        ("overwrite the tag on a current overlay", "phase", 5,
         "return BF_CURRENT;", "if (tag) *tag = 0; return BF_CURRENT;"),
        ("discard in forward order", "discard", 4,
         "&s->cells[--s->used]", "&s->cells[keep + i - s->used--]"),
        ("ignore a live suffix undo", "discard", 1,
         "if (s->cells[i].last)", "if (s->cells[keep].last)"),
    ]:
        if source.count(old) != 1:
            raise SystemExit(f"Refresh mutation anchor {old!r} after changing state.c")
        with TemporaryDirectory() as temp:
            (Path(temp) / "state.c").write_text(source.replace(old, bad))
            code, rows = run(label, arguments(fn, "-I", temp, "--unwinding-assertions"))
        failures = {p["property"] for r in rows for p in r.get("result", [])
                    if p["status"] != "SUCCESS"}
        if code != 10 or failures != {f"{fn}.assertion.{number}"}:
            raise SystemExit(f"Expected to detect {label!r}, got {failures}, CBMC exit {code}")
        print(f"Detected implanted fault: {label}", flush=True)


def frames():
    def frame_args(fn, *flags):
        return ["--64", "--function", fn, "--unwind", "4", "--drop-unused-functions",
                *flags, "-I", "blockifier", "-I", "include", "blockifier/formal/journal.c"]

    for label, fn, count, goals, flags in [
        ("nested overwrite and undo promotion", "journal", 5, 3, []),
        ("single undo after child", "parent_frame", 6, 2, []),
        ("two undos after child", "parent_frame", 6, 4, ["-DTWO"]),
    ]:
        verify(label, {fn: count}, frame_args(fn, *flags, "--unwinding-assertions"))
        reach(label, goals, frame_args(fn, *flags))

    verify("two bouncer marks in one journal cell",
           {"membership": 6, "malloc": 2, "calloc": 2},
           frame_args("membership", "--unwinding-assertions"))
    reach("new, repeated and mixed marks", 3, frame_args("membership"))

    # The failure paths of lookup include library allocation properties.
    # Keep these checked even though the occupied-key path needs no allocation.
    verify("publish a validated seed", {"publish_seed": 3, "malloc": 2, "calloc": 2},
           frame_args("publish_seed", "--unwinding-assertions"))
    reach("stale, matching and changed parent values", 3, frame_args("publish_seed"))

    source = (ROOT / "blockifier/state.c").read_text()
    old = "if (end != i) s->undo[end] = *u;"
    if source.count(old) != 1:
        raise SystemExit("Refresh undo promotion negative control")
    with TemporaryDirectory() as temp:
        (Path(temp) / "state.c").write_text(source.replace(old, ""))
        code, rows = run("lost undo", frame_args(
            "journal", "-I", temp, "--unwinding-assertions"))
    failures = {p["property"] for r in rows for p in r.get("result", [])
                if p["status"] != "SUCCESS"}
    if code != 10 or failures != {"journal.assertion.4"}:
        raise SystemExit(f"Expected lost promoted undo, got {failures}, CBMC exit {code}")
    print("Detected dropped copy on undo promotion", flush=True)
    old = "dst->touched = 1;"
    if source.count(old) != 1:
        raise SystemExit("Refresh seeded witness negative control")
    with TemporaryDirectory() as temp:
        (Path(temp) / "state.c").write_text(source.replace(old, "if (!id) dst->touched = 1;"))
        code, rows = run("dropped seed", frame_args(
            "publish_seed", "-I", temp, "--unwinding-assertions"))
    failures = {p["property"] for r in rows for p in r.get("result", [])
                if p["status"] != "SUCCESS"}
    if code != 10 or failures != {"publish_seed.assertion.2"}:
        raise SystemExit(f"Expected omitted witness, got {failures}, CBMC exit {code}")
    print("Detected missing seeded read on publication", flush=True)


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
    validation_reuse()
    reuse()
    frames()


if __name__ == "__main__":
    main()
