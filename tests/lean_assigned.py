"""Check assigned-cpu/v1 frames with both C engines and the Lean Stone step.

Examples from cairo-vm-c, after make build/libcvm.so and lake build at the root

    python3 tests/lean_assigned.py --inputs "$work/requests.jsonl"
    python3 tests/lean_assigned.py --source "$v4" --evidence "$work/input" --expect-sha256 "$pin"

The latter uses the external checker at 804f25e7be81934143bfda3439a732cf109b9023
and a separately retained evidence digest. Add --discarded for V2 private attempts
or --block H --transaction I for a slice. No external evidence is bundled.
"""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys
import tempfile

BASE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BASE / "tests"))
from lean_home import home
TOOLS = BASE / "tools"


def compare(requests, answers):
    """Match every response and its line binding before passing rows to Lean."""
    driver = [sys.executable, "-IB", TOOLS / "assigned.py"]
    with requests.open("rb") as src, answers.open("xb") as dst:
        subprocess.run(driver, stdin=src, stdout=dst, check=True)
    images = frames = steps = 0
    with requests.open("rb") as src, answers.open("rb") as output, requests.open("rb") as raw:
        with subprocess.Popen(driver + ["--ref"], stdin=src, stdout=subprocess.PIPE) as ref:
            try:
                for line in raw:
                    row = json.loads(line)
                    if "words" in row:
                        images += 1
                        continue
                    response = output.readline()
                    if not response or response != ref.stdout.readline():
                        raise ValueError(f"{row['path']}: C engines disagree")
                    observed = json.loads(response)
                    regs = observed.pop("registers")
                    expected = {k: row[k] for k in ("block", "transaction", "transaction_hash",
                                                     "class_hash", "path")}
                    expected["request_sha256"] = sha256(line).hexdigest()
                    if expected != observed:
                        raise ValueError(f"{row['path']}: response identity mismatch")
                    frames += 1
                    steps += len(regs) - 1
                if not frames or output.read(1) or ref.stdout.read(1):
                    raise ValueError("empty input or trailing responses")
            finally:
                ref.stdout.close()
            if ref.wait():
                raise ValueError("C reference process failed")
    print(f"C assigned CPU matched {frames} frames, {images} images, {steps} steps", flush=True)


def controls():
    """One valid ADD/RET, then changes to the direct Lean checker's input."""
    profile = "cairo-vm-lean/assigned-cpu/v1"
    image = dict(profile=profile, image=0, class_hash="0x42",
                 words=[0x482480017fff8000, 3, 0x208b7fff7fff7ffe])
    identity = dict(block=1, transaction=0, transaction_hash="0x22",
                    path="execute", class_hash="0x42")
    segments = [[0, [2, 0]], [[1, 0], [2, 0], 4, 7], []]
    request = dict(identity, profile=profile, image=0, initial=[0, 0, 3, 2],
                   stop_pc=[2, 0], segments=segments)
    rows = [[0, 0, 3, 2], [0, 2, 4, 2], [2, 0, 4, 0]]
    answer = dict(identity, registers=rows)
    case = dict(image=image, request=request, answer=answer, accept=False)
    yield dict(case, accept=True)
    yield dict(case, request=dict(request, stop_pc=[0, 0]), answer=dict(answer, registers=rows[:1]))
    yield dict(case, request=dict(request, stop_pc=[0, 2]), answer=dict(answer, registers=rows[:2]))
    for words in ([], image["words"] + [None], image["words"] + [[2, 0]]):
        yield dict(case, image=dict(image, words=words))
    yield dict(case, image=dict(image, class_hash="0x43"))
    yield dict(case, request=dict(request, profile="unknown"))
    yield dict(case, answer=dict(answer, path="other"))
    for memory in ([[], *segments[1:]], segments[:2], [*segments[:2], [[3, 0]]]):
        yield dict(case, request=dict(request, segments=memory))
    for regs in (rows[:-1], rows + rows[-1:], [rows[0], [0, 2, 3, 2], rows[-1]],
                 [[0, 0, 3, 3], *rows[1:]], [*rows[:2], [2, 0, 5, 0]]):
        yield dict(case, answer=dict(answer, registers=regs))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    mode = p.add_mutually_exclusive_group(required=True)
    mode.add_argument("--inputs", type=Path, help="trusted assigned requests JSONL")
    mode.add_argument("--evidence", type=Path, help="external retained evidence directory")
    p.add_argument("--source", type=Path, help="separate PR 229 checkout for --evidence")
    p.add_argument("--expect-sha256")
    p.add_argument("--discarded", action="store_true")
    p.add_argument("--block", type=int)
    p.add_argument("--transaction", type=int)
    p.add_argument("--save", type=Path, help="retain generated files in a new directory")
    p.add_argument("--lean-bin", help="Lean binary in an already configured environment")
    args = p.parse_args()
    external = None
    if args.evidence:
        if not args.source or not args.expect_sha256:
            p.error("--evidence requires --source and --expect-sha256")
        if (args.block is None) != (args.transaction is None):
            p.error("select both block and transaction")
        external = [sys.executable, "-IB", args.source / "scripts/check_perseverance_frames.py",
                    "--evidence", args.evidence, "--expect-sha256", args.expect_sha256]
        if args.discarded:
            external.append("--discarded")
        if args.block is not None:
            external += ["--block", str(args.block), "--transaction", str(args.transaction)]
    elif (args.source or args.expect_sha256 or args.discarded or args.block is not None or
          args.transaction is not None):
        p.error("evidence options cannot be used with --inputs")
    with tempfile.TemporaryDirectory() as tmp:
        out = args.save or Path(tmp)
        if args.save:
            if args.evidence and out.resolve().is_relative_to(args.evidence.resolve()):
                p.error("keep outputs outside evidence")
            out.mkdir()
        requests, answers = args.inputs or out / "requests.jsonl", out / "answers.jsonl"
        if external:
            subprocess.run(external + ["--export-inputs", requests], check=True)
        compare(requests, answers)
        if external:
            subprocess.run(external + ["--candidate-file", answers], check=True)
        lean = [args.lean_bin] if args.lean_bin else ["lake", "env", "lean"]
        tests = Path(tmp) / "controls.jsonl"
        with tests.open("w") as stream:
            for case in controls():
                print(json.dumps(case), file=stream)
        subprocess.run(lean + ["--run", TOOLS / "lean_assigned.lean", requests.resolve(),
                               answers.resolve(), tests], cwd=home(), check=True)


if __name__ == "__main__":
    main()
