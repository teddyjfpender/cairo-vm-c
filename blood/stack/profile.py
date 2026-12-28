"""Instrument a scratch build of Blood. Never use these times for speedups."""
import argparse
import json
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import tempfile

BLOOD = Path(__file__).resolve().parents[1]


def instrument(directory):
    for path in BLOOD.glob("*.blood"):
        shutil.copy(path, directory)
    fields = []

    def edit(name, anchor, replacement):
        p = directory / (name + ".blood")
        source = p.read_text()
        if source.count(anchor) != 1:
            raise ValueError(f"Update {name} profile anchor: {anchor}")
        p.write_text(source.replace(anchor, replacement))

    def span(name, counter, start, end, builtin=False):
        target = "cache" if builtin else "h"
        record = "memo" if builtin else "calls"
        struct = "BuiltinCache" if builtin else "Host"
        decl = f"priv struct {struct} {{"
        edit(record, decl, decl + f"\n    {counter}: u64 = 0")
        edit(name, start, f"let start_{counter} = std.perf.now_ns()\n        {start}")
        edit(name, end, f"{target}.{counter} += std.perf.now_ns() - start_{counter}\n        {end}")
        if builtin:
            expr = " + ".join(f"classes[{i}].vm.cache.{counter}" for i in (0, 1))
        else:
            expr = f"h.{counter}"
        fields.append(r'\"' + counter + r'\":' + "${" + expr + "}")

    span("segments", "ec_ns", "let qx = checked_input", "cache_output(mut s, base + 5, a)?", True)
    span("segments", "pedersen_ns", "let z = hash_pair", "cache_output(mut s, base + 2, z)?", True)
    span("calls", "random_point_ns", "let (x, y) = random_ec_point", "h.draws += 1")
    span("calls", "field_root_ns", "let x = hint_root", "assign(mut vm, a[1], x)?")
    span("blockifier", "tx_hash_ns", "let salt = felt(42)", "if balance(h, t.payer)? <")
    span("blockifier", "prefix_ns", "let prefix = invoke_prefix", "for i in 0..classes.len()")
    edit("signed", r'\"steps\":', ",".join(fields) + r',\"steps\":')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cpu", type=int)
    p.add_argument("--corpus", type=Path)
    p.add_argument("--rounds", type=int, default=11)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        scratch = Path(tmp)
        instrument(scratch)
        binary, image = scratch / "peer", scratch / "fixture.words"
        subprocess.run(["blood", "build", "--release", "--opt", "3", "-o", binary],
                       cwd=scratch, check=True)
        subprocess.run([sys.executable, "-B", BLOOD / "stack/prepare.py", image], check=True)
        if args.cpu is not None:
            os.sched_setaffinity(0, {args.cpu})
        cmd = [binary, "signed", image, str(args.rounds), "fast"]
        if args.corpus:
            cmd.append(args.corpus)
        rows = [json.loads(line) for line in subprocess.check_output(cmd, text=True).splitlines()]
        timed = rows[-args.rounds:]
        for row in timed:
            row["rest_ns"] = row["ns"] - sum(v for k, v in row.items() if k.endswith("_ns"))
        for key in timed[0]:
            if key.endswith("_ns"):
                ns = statistics.median(r[key] for r in timed)
                pct = statistics.median(100 * r[key] / r["ns"] for r in timed)
                print(f"{key:16} {ns / 1e6:8.3f} ms {pct:5.1f}%")


if __name__ == "__main__":
    main()
