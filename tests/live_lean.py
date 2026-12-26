"""Seal the checked captures and replay every frame in the strict Lean checkout.

Use the #238 LEAN_PATH and compiler documented in docs/loop.md. The digest
pins the whole corpus including order, code, results and all register rows.
"""
import argparse
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

TOOLS = Path(__file__).resolve().parents[1] / "tools"
CORPUS = {
    "signed": (672, 4, 814280, "9b90ba5810de2476bb15e9ea4bd7f06da2b12037be5e92103915986d57e350ef"),
    "window": (3837, 75, 4113856, "cf25595bc1080fa7f95a68eaae2719f00a03d8a8787d8dc6e5de7ee2fec1e03f"),
}


def replay(cmd, env, path, expected):
    frames, images, steps = expected
    result = subprocess.run([*cmd, path], cwd=TOOLS, env=env, text=True,
                            stdout=subprocess.PIPE, check=True)
    last = f"Accepted {frames} frames, {images} images, {steps} strict v4 steps"
    if result.stdout.splitlines()[-1:] != [last]:
        raise RuntimeError(result.stdout[-512:])
    print(last, flush=True)


def controls(cmd, env, path, tmp):
    # Bypass the digest here to test the decoder/dispatcher itself. Make
    # sure an unrelated crash or compiler failure cannot satisfy a control.
    with path.open("rb") as f:
        program, frame = json.loads(next(f)), json.loads(next(f))
    sample = tmp / "sample.jsonl"

    def emit(file, p, r):
        file.write_text(json.dumps(p) + "\n" + json.dumps(r) + "\n")

    emit(sample, program, frame)
    replay(cmd, env, sample, (1, 1, frame[6]))
    inputs, messages = [], []
    for case, diagnostic in [
        ("initial", "wrong initial row"),
        ("middle", "rejected v4 CPU trace"),
        ("fetch", "rejected v4 CPU trace"),
        ("stop", "invalid frame"),
        ("truncated", "invalid frame"),
        ("felt", "noncanonical felt"),
        ("final", "invalid final stack"),
    ]:
        p, r = deepcopy((program, frame))
        if case == "initial":
            r[8][0][2] += 1
        elif case == "middle":
            r[8][len(r[8]) // 2][2] += 1
        elif case == "fetch":
            p[2][r[3][1]] = 1 << 128
        elif case == "stop":
            r[4][1] += 1
        elif case == "truncated":
            r[8].pop()
        elif case == "felt":
            p[2][0] = (1 << 251) + (17 << 192) + 1
        elif case == "final":
            r[5][2] += 1
        target = tmp / case
        emit(target, p, r)
        inputs.extend((diagnostic, target))
        messages.append(f"Rejected: {diagnostic}")
    result = subprocess.run([*cmd, "--negative-controls", *inputs], cwd=TOOLS, env=env,
                            stdout=subprocess.PIPE, text=True, check=True)
    if result.stdout.splitlines() != messages:
        raise RuntimeError(result.stdout[-512:])
    print("Rejected seven corrupted witnesses", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lean-bin", default="lean")
    for name in CORPUS:
        parser.add_argument("--" + name, type=Path)
    args = parser.parse_args()
    if not (args.window or args.signed):
        parser.error("expected a --window or --signed capture")
    with tempfile.TemporaryDirectory() as work:
        tmp = Path(work)
        env = dict(os.environ, LEAN_PATH=os.pathsep.join([str(tmp), os.getenv("LEAN_PATH", "")]))
        subprocess.run([args.lean_bin, "-o", tmp / "lean_v4.olean", "lean_v4.lean"],
                       cwd=TOOLS, env=env, check=True)
        cmd = [args.lean_bin, "--run", "lean_live.lean"]
        tested = False
        for name, (frames, images, steps, digest) in CORPUS.items():
            path = getattr(args, name)
            if path is None:
                continue
            # Keep the file passed to Lean private for the duration of the run.
            copy = tmp / name
            shutil.copyfile(path, copy)
            with copy.open("rb") as data:
                h = hashlib.sha256()
                for chunk in iter(lambda: data.read(1024 * 1024), b""):
                    h.update(chunk)
            if h.hexdigest() != digest:
                raise ValueError(f"{name}: unexpected witness digest")
            if not tested:
                controls(cmd, env, copy, tmp)
                tested = True
            replay(cmd, env, copy, (frames, images, steps))


if __name__ == "__main__":
    main()
