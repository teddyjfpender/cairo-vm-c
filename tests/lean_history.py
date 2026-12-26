"""Challenge the Lean history checker with actual C runs and one-field edits."""
import argparse
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

BASE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(BASE / "tools"), str(BASE / "tests")]
from run import run
import history
from lean_home import home


def witnesses():
    for name in ("output", "permissions", "proof", "proof_exact", "proof_offsets",
                 "proof_sparse", "proof_output"):
        document = json.loads((BASE / "bench" / (name + ".json")).read_bytes())
        proof = name.startswith("proof")
        layout = ("small" if document["builtins"] else "plain") if proof else "all_cairo"
        options = dict(layout=layout, proof=proof, witness=True, export=True)
        result = run(document, **options)
        claim = result.pop("witness")
        if claim != run(document, fast=False, **options)["witness"]:
            raise AssertionError(name + ": fast and reference histories differ")
        yield claim, result


def mutations(real, padded):
    for field in ("base", "entry", "fuel"):
        bad = deepcopy(real)
        bad[field] += 1
        yield field, bad
    for label, index in (("start", 0), ("interior", 4), ("return", -1)):
        bad = deepcopy(real)
        bad["history"][3][index][1] = "1222"
        yield label, bad
    bad = deepcopy(real)
    bad["history"][4].pop()
    yield "missing cell", bad
    bad = deepcopy(real)
    bad["history"][1][2][0] = True
    yield "wrong profile", bad
    bad = deepcopy(real)
    bad["history"][3].append(bad["history"][3][-1])
    bad["fuel"] += 1
    bad["padding"] = 1
    yield "padding outside proof mode", bad
    for delta in (-1, 1):
        bad = deepcopy(padded)
        bad["padding"] += delta
        yield f"first stop {delta:+}", bad
    bad = deepcopy(padded)
    bad["history"][3][-2][2] = "41"
    yield "padding register", bad
    for key in ("holes", "rc_min", "rc_max"):
        bad = deepcopy(padded)
        bad[key] += 1
        yield f"wrong {key}", bad
    bad = deepcopy(padded)
    bad["sizes"][3] -= 1
    yield "bad builtin allocation", bad
    # Each variant still contains only valid CPU steps, reaches the
    # claimed first stop and has the same memory and terminal registers.
    # Make the segment reservations consistent with the new lengths too.
    for length in (256, 513, 1024):
        bad = deepcopy(padded)
        delta = length - bad["fuel"]
        bad["fuel"] += delta
        bad["padding"] += delta
        bad["sizes"][3:] = [3*(length//8), length//8, 2*(length//512)]
        rows = bad["history"][3]
        if delta < 0:
            del rows[length+1:]
        else:
            rows.extend([rows[-1]] * delta)
        records = bad["records"][0]
        if delta < 0:
            del records[length:]
        else:
            records.extend([records[-1]] * delta)
        yield f"noncanonical length {length}", bad
    for label, group in [("trace", 0), ("memory", 1)]:
        bad = deepcopy(real)
        bad["records"][group][0][0] += 1
        yield f"altered relocated {label}", bad
        bad = deepcopy(real)
        bad["records"][group].pop()
        yield f"truncated relocated {label}", bad
    bad = deepcopy(real)
    bad["records"][1][0][1] = "0"
    yield "wrong relocated word", bad
    for key, value in (("rc_min", 0), ("n_steps", 256), ("layout", "plain"),
                       ("dynamic_params", {})):
        bad = deepcopy(padded)
        bad["air"][key] = value
        yield f"public {key}", bad
    for key, value in (("address", 42), ("page", 1), ("value", "0x2b")):
        bad = deepcopy(padded)
        bad["air"]["public_memory"][-1][key] = value
        yield f"public output {key}", bad
    bad = deepcopy(padded)
    bad["air"]["memory_segments"]["pedersen"]["stop_ptr"] += 1
    yield "public Pedersen stop", bad
    bad = deepcopy(padded)
    del bad["air"]["public_memory"][0]
    yield "missing public cell", bad
    bad = deepcopy(real)
    bad["air"] = padded["air"]
    yield "public data outside proof mode", bad
    for key in ("allow", "modular"):
        bad = deepcopy(real)
        bad[key] = not bad[key]
        yield f"changed {key}", bad


def altered_files(groups):
    # Keep each valid witness unchanged, mutate only what is on disk.
    for key in ("trace", "memory"):
        claim, result = groups[1]
        raw = result[key]
        for label, changed in (("short", raw[:-1]), ("long", raw + b"\0"),
                               ("changed", raw[:-1] + bytes([raw[-1] ^ 128]))):
            yield f"{label} {key} file", claim, {**result, key: changed}
    claim, result = groups[-1]
    public = deepcopy(result["public"])
    public["public_memory"][-1]["value"] = "0xff"
    yield "changed AIR file", claim, {**result, "public": public}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--lean-bin")
    args = p.parse_args()
    groups = list(witnesses())
    good = [c for c, _ in groups]
    bad = list(mutations(good[1], good[-1]))
    files = list(altered_files(groups))
    command = [args.lean_bin] if args.lean_bin else ["lake", "env", "lean"]
    with TemporaryDirectory() as tmp:
        path = Path(tmp) / "cases.jsonl"
        batches = [
            ([(f"positive {i}", c, None) for i, c in enumerate(good)] +
             [(label, c, None) for label, c in bad]),
            ([(f"files {i}", c, r) for i, (c, r) in enumerate(groups)] + files)]
        for batch in batches:
            args_files = []
            with path.open("w") as f:
                for i, (_, claim, result) in enumerate(batch):
                    if result is not None:
                        directory = Path(tmp) / str(i)
                        directory.mkdir()
                        args_files.extend(history.files(directory, result))
                    print(json.dumps(claim), file=f)
            answer = subprocess.run([*command, "--run", BASE/"tools/lean_runner.lean",
                                     path, *args_files], cwd=home(), text=True,
                                    stdout=subprocess.PIPE)
            if answer.returncode:
                raise RuntimeError((answer.returncode, answer.stdout[-2000:]))
            rows = zip(batch, answer.stdout.splitlines(), strict=True)
            for i, ((label, _, _), value) in enumerate(rows):
                if value != ("true" if i < len(good) else "false"):
                    raise AssertionError((label, value))
        # Checker failures must occur before any file is published.
        dest = Path(tmp) / "trace"
        dest.write_bytes(b"original")
        cli = [sys.executable, "-B", BASE/"tools/run.py", BASE/"bench/permissions.json",
               "--trace", dest, "--check-lean", "--lean-bin", Path(tmp)/"missing-lean"]
        failure = subprocess.run(cli, capture_output=True)
        if failure.returncode == 0 or dest.read_bytes() != b"original":
            raise AssertionError("published an unchecked run")
    print(f"Lean accepted {len(good)} histories with and without files, rejected "
          f"{len(bad)} witness mutations and {len(files)} changed files")


if __name__ == "__main__":
    main()
