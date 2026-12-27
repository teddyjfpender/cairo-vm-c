"""Run CBMC against state.c, including its actual hash and linear probe, and against the
fee policy in the hash cache of tx.c. Every run also says how much memory it took, and
one above the limit of docs/maintaining.md is a failure."""
import json
import os
from pathlib import Path
import resource
import subprocess
import sys
from tempfile import TemporaryDirectory, TemporaryFile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "formal" / "source"))
import verify_c
from verify_c import reach, verify

# docs/maintaining.md: a proof should need less than 4 GB.
PEAK_KB = 4_000_000
peaks = {}


def run(label, args):
    """verify_c.run with the peak memory of this one CBMC process."""
    command = [os.environ.get("CBMC", "cbmc"), *args, "--json-ui"]

    def bounded():
        # Without this a formula that got too large takes the whole machine with it.
        if sys.platform == "linux":
            resource.setrlimit(resource.RLIMIT_AS, (2048 * PEAK_KB, 2048 * PEAK_KB))

    with TemporaryFile("w+") as answer:
        process = subprocess.Popen(command, stdout=answer, preexec_fn=bounded)
        _, status, used = os.wait4(process.pid, 0)
        process.returncode = os.waitstatus_to_exitcode(status)
        answer.seek(0)
        text = answer.read()
    peak = used.ru_maxrss // (1024 if sys.platform == "darwin" else 1)
    if process.returncode < 0:
        raise SystemExit(f"{label}: CBMC was stopped by signal {-process.returncode} at {peak} KB")
    if peak > PEAK_KB:
        raise SystemExit(f"{label}: CBMC took {peak} KB, more than {PEAK_KB}")
    peaks[label] = max(peak, peaks.get(label, 0))
    try:
        return process.returncode, json.loads(text)
    except json.JSONDecodeError:
        raise SystemExit(f"{label}: CBMC gave no result, exit {process.returncode}\n{text[-1200:]}")


verify_c.run = run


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


def refuse(label, source, old, bad, function, wanted, args):
    """One planted mistake in a copy of the source, and the assertions that must see it."""
    text = (ROOT / "blockifier" / source).read_text()
    if text.count(old) != 1:
        raise SystemExit(f"Refresh mutation anchor {old!r} after changing {source}")
    with TemporaryDirectory() as temp:
        code, rows = run(label, args(temp, text.replace(old, bad)))
    failures = {p["property"] for r in rows for p in r.get("result", []) if p["status"] != "SUCCESS"}
    if code != 10 or failures != {f"{function}.assertion.{i}" for i in wanted}:
        raise SystemExit(f"Expected to detect {label!r}, got {failures}, CBMC exit {code}")
    print(f"Detected implanted fault: {label}", flush=True)


def publication():
    def args(function, *flags):
        return ["--64", "--function", function, "--unwind", "9", "--slice-formula", "--drop-unused-functions",
                *flags, "-I", "blockifier", "-I", "include", "blockifier/formal/publish.c"]

    def planted(function, *flags):
        def build(temp, text):
            (Path(temp) / "state.c").write_text(text)
            return args(function, *flags, "-I", temp, "--unwinding-assertions")
        return build

    # What the replaced functions assert. The linked functions count, called or not.
    replaced = {"felt_valid": 1, "new_buckets": 1, "new_cells": 1, "take_back": 1}
    for refused, label in enumerate(("publication while the table grows",
                                     "publication without memory for the buckets",
                                     "publication without memory for the cells")):
        flag = f"-DREFUSE={refused}"
        verify(label, {"grown": 11, "read_leaf": 1, **replaced},
               args("grown", flag, "--unwinding-assertions"))
        reach(label, 1 if refused else 3, args("grown", flag))
    refuse("the place from before the growth", "state.c",
           "        i = probe(s, space, address, key);\n    }\n    if (seed)", "    }\n    if (seed)",
           "grown", (4, 5, 8, 10, 11), planted("grown"))
    for fail in range(3):
        flag = f"-DFAIL={fail}"
        label = f"reads for the OS, failure at read {fail + 1}" if fail < 2 else "reads for the OS without failure"
        verify(label, {"witness": 5, **replaced}, args("witness", flag, "--unwinding-assertions"))
        reach(label, 1, args("witness", flag))
    refuse("a failed read is taken for an answer", "state.c", "ok != 1 || !valid_value", "!valid_value",
           "witness", (1, 3, 4, 5), planted("witness", "-DFAIL=1"))


def policies():
    definition = "static Felt poseidon(BfHashCache *cache, const Felt *data, size_t len)\n{"

    def args(temp, text, *flags):
        if text.count(definition) != 1:
            raise SystemExit("Refresh the definition of poseidon after changing tx.c")
        (Path(temp) / "tx.c").write_text(text.replace(definition, definition.replace("poseidon", "sponge")))
        return ["--64", "--function", "replaced", "--unwind", "130", "--drop-unused-functions", *flags,
                "-I", temp, "-I", "blockifier", "-I", "include", "blockifier/formal/policy.c"]

    text = (ROOT / "blockifier/tx.c").read_text()
    counts = {"replaced": 3, "poseidon": 1}
    for first, second in ((0, 0), (0, 1), (1, 0), (1, 1)):
        label = f"a fee policy of {4 - first} words, then one of {4 - second}"
        flags = [f"-DFIRST={first}", f"-DSECOND={second}"]
        with TemporaryDirectory() as temp:
            verify(label, counts, args(temp, text, *flags, "--unwinding-assertions"))
            reach(label, 2 if first == second else 1, args(temp, text, *flags))
    refuse("a policy found by its beginning", "tx.c", "cache->cost_len == n && !memcmp", "!memcmp",
           "replaced", (1, 2), lambda temp, text: args(temp, text, "-DFIRST=0", "-DSECOND=1", "--unwinding-assertions"))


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
    publication()
    policies()
    label = max(peaks, key=peaks.get)
    print(f"Peak memory of one CBMC process: {peaks[label] // 1000} MB in '{label}', "
          f"limit {PEAK_KB // 1000} MB", flush=True)


if __name__ == "__main__":
    main()
