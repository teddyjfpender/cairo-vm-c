"""Validate every C predecode byte against the strict Lean classifier.

Use the same captured images and pinned CASM hint metadata as live_lean.py
and live_cpu.py. Deduplicate identical classifier inputs *and* C outputs.
"""
import argparse
from collections import Counter
import ctypes as c
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tests"), str(ROOT / "tools"), str(ROOT / "bench/contracts")]
import casm
import frames
from live_lean import CORPUS
import routes
import vm


# The image stream does not itself contain the CASM hint descriptors.
# Pin the normalized shape, RHS sentinel/value and actual byte in hint order.
PLAN_SHA256 = "d427d159364f5f95db82dce772a2c10d804d3c685ca248b94dd4dc2075d48a12"
TAG_SHA256 = "f99be72c97892bc23bc2365afaba1ef639327874c66590ec7f241f91c5926c34"


class Row(c.Structure):
    _fields_ = [(name, vm.Word) for name in "hints valid kind plain live argument".split()]


class Hint(c.Structure):
    _fields_ = [(name, vm.Word) for name in ("pc", "kind", "tag")]


def inspector(cc, tmp):
    lib = tmp / "plan.so"
    subprocess.run([cc, "-std=c89", "-pedantic-errors", "-Wall", "-Wextra", "-Werror",
                    "-O2", "-fPIC", "-shared", "-Iinclude", "-Isrc", "tests/plan.c",
                    "-o", lib], check=True, cwd=ROOT)
    handle = c.CDLL(str(lib))
    read = handle.inspect_plan
    read.argtypes = [vm.Ptr, vm.Ptr, vm.Ptr, c.POINTER(Row), vm.Word]
    read.restype = c.c_int
    tags = handle.inspect_tags
    tags.argtypes = [vm.Ptr, c.POINTER(Hint), vm.Word]
    tags.restype = c.c_int
    return read, tags


def captured(path, name):
    frames_n, images_n, steps, digest = CORPUS[name]
    found, total, checksum = [], 0, sha256()
    with path.open("rb") as data:
        for line in data:
            checksum.update(line)
            row = json.loads(line)
            if len(row) == 3:
                found.append(row)
            else:
                frames_n -= 1
                total += row[6]
    if checksum.hexdigest() != digest or len(found) != images_n or frames_n or total != steps:
        raise ValueError(f"{name}: unexpected witness")
    return found


APPEND, INDIRECT = 1, 7


def spans(words, out):
    """Check every advertised length before deduplicating individual instructions.

    The Lean decoder checks kind independently. Reverse order lets each
    comparison use a suffix already checked against the wire words.
    """
    for pc in reversed(range(len(words))):
        row, word = out[pc], words[pc]
        if row.kind == APPEND:
            width = 2 if ((word >> 50) & 7) == 1 else 1
            end = pc + width
            expected = 1
            if end < len(words) and out[end].kind == APPEND and (
                    words[pc:end] == words[end:end+width]):
                expected += out[end].argument
        elif row.kind == INDIRECT:
            expected = 0  # Zero denotes a single instruction.
            if pc+1 < len(words) and out[pc+1].kind == INDIRECT:
                other = words[pc+1]
                fp = (word >> 49) & 1
                advance = not fp and (word >> 58) & 3 == 2
                # Offsets share the 32768 bias. Keep the carry out of
                # each 16-bit slice so neither endpoint can wrap.
                if (fp == (other >> 49) & 1 and
                        (word >> 16) & 65535 == ((other >> 16) & 65535) + advance and
                        ((word >> 32) & 65535) + 1 == (other >> 32) & 65535):
                    expected = 1 + (out[pc+1].argument or 1)
        else:
            continue
        if row.argument != expected:
            raise ValueError(f"wrong span at {pc}: got {row.argument}, expected {expected}")


def tag_rows(read_tags, image):
    """Derive simple shape and immediate from CASM, independently of C.
    The loader checks the grammar, selector, signed displacement and field
    bounds. An absent or non-immediate RHS uses the out-of-field sentinel.
    """
    table = [(pc, hint) for pc, group in image.casm["hints"] for hint in group]
    actual = (Hint * len(table))()
    if not read_tags(image.hints, actual, len(table)):
        raise ValueError("wrong hint count")
    for (pc, hint), row in zip(table, actual, strict=True):
        (name, args), = hint.items()
        kind, names, _ = casm.KINDS.get(name, (9, "", ""))
        if row.pc != pc or row.kind != kind:
            raise ValueError(f"wrong hint or order at PC {pc}")
        simple, rhs = False, vm.P
        if kind in (1, 2, 3, 4, 5, 12):
            inputs = [args[key] for key in names.split()]
            simple = all(set(x) in ({"Immediate"}, {"Deref"}) for x in inputs)
            if "Immediate" in inputs[1]:
                rhs = int(inputs[1]["Immediate"], 16)
                if rhs < 0:
                    rhs += vm.P
                if not 0 <= rhs < vm.P:
                    raise ValueError("noncanonical hint operand")
        yield kind, int(simple), rhs, row.tag


def observe(read, image, words, rows, counts):
    if words != frames.hexes(image.casm["bytecode"]) + [0x208B7FFF7FFF7FFE]:
        raise ValueError("captured program differs from pinned CASM")
    n = image.length
    out = (Row * n)()
    empty = casm.compile_hints(image.program, [])
    try:
        if not read(image.program, image.hints, empty, out, n):
            raise ValueError("bad instruction fields or plan layout")
    finally:
        casm.release(empty)
    spans(words, out)
    sites = Counter()
    for pc, items in image.casm["hints"]:
        sites[pc] += len(items)
    # Boundaries reconstructed from the source, independent of C's prefix
    # table. Include immediate data when deciding if a span has a hint.
    bounds = [0]
    for pc in range(n):
        bounds.append(bounds[-1] + sites[pc])
    for pc, (word, actual) in enumerate(zip(words, out, strict=True)):
        if actual.hints != sites[pc]:
            raise ValueError(f"wrong hint boundary at {pc}")
        # Decode depends on the raw word. Only immediate rows consult
        # the next word and only a relative transfer consumes PC itself.
        # Select by *wire* bits, never by a claim from the C decoder.
        imm = (word >> 50) & 7 == 1
        relative = (word >> 55) & 7 in (2, 4)
        following = (words[pc+1] if pc+1 < n else vm.P) if imm else 0
        span = actual.argument if actual.kind == APPEND else 0
        end = pc + span * (1 + imm)
        if end > n:
            raise ValueError(f"copy span exceeds image at {pc}")
        obstructed = int(bounds[end] != bounds[pc])
        rows.add((word, pc if imm and relative else 0, following, actual.valid,
                  actual.kind, actual.plain, int(actual.hints != 0),
                  actual.live, 0 if actual.kind in (APPEND, INDIRECT) else actual.argument,
                  span, obstructed))
        counts[actual.live] += 1


def extract(args, readers):
    read, read_tags = readers
    rows, tags = set(), []
    for name in ("signed", "window"):
        path = getattr(args, name)
        if path is None:
            continue
        images = captured(path, name)
        counts = Counter()
        first = len(tags)
        if name == "window":
            archive = frames.read_archive(args.fixtures, "execution")["classes"]
        else:
            sources = [(args.artifacts / f"ekubo_{k}.compiled_contract_class.json", k)
                       for k in routes.NAMES.values()]
            sources.extend([(args.openzeppelin, "ERC20"), (args.account, "Account")])
        for _, key, words in images:
            image = (routes.Image.from_archive(archive[key]["class"]) if name == "window"
                     else routes.Image(*sources[int(key, 16)-1]))
            try:
                observe(read, image, words, rows, counts)
                tags.extend(tag_rows(read_tags, image))
            finally:
                image.close()
        print(f"{name}: {len(images)} images, {sum(counts.values())} PC rows, "
              f"{counts[14]} hint barriers, {counts[5]} JNZ, "
              f"{sum(counts[i] for i in (9,10,11,15))} copies, {counts[15]} repeats", flush=True)
        print(f"{len(tags)-first} ordered hints, "
              f"tags {dict(sorted(Counter(row[3] for row in tags[first:]).items()))}", flush=True)
    return rows, tags


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for arg in ("signed", "window", "fixtures", "artifacts", "openzeppelin", "account"):
        p.add_argument("--" + arg, type=Path)
    p.add_argument("--lean-bin", default="lean")
    p.add_argument("--cc", default=os.environ.get("CC", "cc"))
    args = p.parse_args()
    if not (args.signed or args.window):
        p.error("supply a checked signed or window capture")
    if args.window and not args.fixtures:
        p.error("--window requires --fixtures")
    if args.signed and not all((args.artifacts, args.openzeppelin, args.account)):
        p.error("--signed requires --artifacts, --openzeppelin and --account")
    with TemporaryDirectory() as wd:
        tmp = Path(wd)
        rows, tags = extract(args, inspector(args.cc, tmp))
        hints = tmp / "tags"
        with hints.open("w") as f:
            for tag in tags:
                f.write(" ".join(map(str, tag)) + "\n")
        tag_digest = sha256(hints.read_bytes()).hexdigest()
        print(f"Ordered hint tag SHA-256 {tag_digest}", flush=True)
        data = tmp / "rows"
        with data.open("w") as f:
            for row in sorted(rows):
                f.write(" ".join(map(str, row)) + "\n")
        if args.signed and args.window:
            if tag_digest != TAG_SHA256 or sha256(data.read_bytes()).hexdigest() != PLAN_SHA256:
                raise ValueError("unexpected combined decoder or hint corpus")
        print(f"{len(rows)} distinct decoder inputs and responses", flush=True)
        env = dict(os.environ, LEAN_PATH=os.pathsep.join([wd, os.getenv("LEAN_PATH", "")]))
        tools = ROOT / "tools"
        for module in ("control", "assignments", "chunks", "plan", "quick"):
            subprocess.run([args.lean_bin, "-o", tmp / f"lean_{module}.olean",
                            f"lean_{module}.lean"], cwd=tools, env=env, check=True)
        subprocess.run([args.lean_bin, "--run", "lean_plan_reader.lean", data,
                        str(len(rows)), hints, str(len(tags))], cwd=tools, env=env, check=True)


if __name__ == "__main__":
    main()
