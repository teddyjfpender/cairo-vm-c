"""Compile or parse every program of tests/, tools/ and formal/, also those that need tools
which `make check` does not have. A helper that nobody runs must not rot unnoticed.

This shows that a program still fits the library, not that it says the right thing."""
import ast
from concurrent.futures import ThreadPoolExecutor
from functools import cache
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
CC = shlex.split(os.environ.get("CC", "cc"))
PLACES = ["include", "src", "examples", "tests", "bench/contracts"]
STRICT = ["-std=c89", "-pedantic-errors", "-Wall", "-Wextra", "-Werror"]
# The provers read C with words of their own, such as __CPROVER_assume.
PROVER = ["-std=gnu11", "-Wno-implicit-function-declaration"]
# What the scripts around a proof define: any of their values will do here.
DEFINED = {
    "cache.c": "PLACES=1 HALVES=0 CALLS=2 FIRST=CVM_PEDERSEN SECOND=CVM_PEDERSEN",
    "compare_branch.c": "PREDICATE=CVM_LT",
    "grouped.c": "PROGRAM=0 AP=2",
    "store.c": "STORE_SEGMENT=1",
    "transfer.c": "BASE_A=1 BASE_B=1",
}
# The kernels of x86-64, which another machine cannot compile. make check-kernels reads their code.
KERNELS = {
    "adx.c": "-O1 -mbmi2 -madx -DCVM_USE_INT128",
    "ifma.c": "-O1 -mavx512f -mavx512ifma -DCVM_USE_INT128 -DCVM_USE_SIMD",
}
# Files that are made elsewhere, in a form that the compiler accepts.
MADE = {
    "hint_image.h": "static const CvmWord image[13] = {0};\n#ifdef HINT_DECODER\nstatic const CvmInsn expected[13];\n#endif\n",
}
# No tool of `make check` can read these. Who does, and what is looked at here instead.
OTHERS = {
    ".lean": ("the job proofs, and make check-lean with the private model", "imports"),
    ".qnt": ("the job proofs, make check-quint", "imports"),
    ".rs": ("cargo: record-edges, check-starknet. tests/ecdsa.py --rust", "crates"),
    ".cairo": ("make check-starknet. In tests/classes they are the sources of what is stored", "crates"),
}
DATA = {".json", ".txt", ".md", ".toml", ".lock", ".h", ".tsv", ""}


@cache
def x86():
    run = subprocess.run([*CC, "-dM", "-E", "-x", "c", os.devnull], capture_output=True, text=True, check=True)
    return "__x86_64__" in run.stdout


def compiled(path, made):
    formal = "formal" in path.parts
    if formal and path.name in KERNELS and not x86():
        return ""
    text = path.read_text()
    source = path
    if "__CPROVER_bitvector[257]" in text:          # an integer type that only CBMC has
        source = made / path.name
        source.write_text(text.replace("unsigned __CPROVER_bitvector[257]", "unsigned __int128"))
    # Shifts of that type, and functions of a header that a proof leaves alone.
    flags = [*PROVER, "-w"] if formal else STRICT
    flags += [f"-D{x}" for x in DEFINED.get(path.name, "").split() if formal]
    flags += KERNELS.get(path.name, "").split() if formal else []
    run = subprocess.run([*CC, "-fsyntax-only", *(f"-I{x}" for x in PLACES), f"-I{path.parent}", f"-I{made}",
                          "-Ibuild", *flags, str(source)], cwd=ROOT, capture_output=True, text=True)
    return run.stderr if run.returncode else ""


def imported(path, text):
    """Modules of this repository that a Lean or Quint file names must exist."""
    if path.suffix == ".qnt":
        return [f"no {name}" for name in re.findall(r'from "(\./\w+)"', text) if not (path.parent / f"{name}.qnt").exists()]
    names = re.findall(r"^import (formal[\w.]*|tools[\w.]*)", text, re.M)
    return [f"no {name}" for name in names if not (ROOT / (name.replace(".", "/") + ".lean")).exists()]


def problem(path, made):
    if path.suffix == ".c":
        return compiled(path, made)
    if path.suffix == ".json":
        json.loads(path.read_text())
    elif path.suffix == ".py":
        compile(ast.parse(path.read_text(), str(path)), str(path), "exec")
    elif path.suffix in OTHERS:
        if OTHERS[path.suffix][1] == "imports":
            return "\n".join(imported(path, path.read_text()))
        # A crate has a manifest that names it, or the file says how it is compiled.
        if not any((up / "Cargo.toml").exists() or (up / "Scarb.toml").exists() for up in path.parents if up != ROOT) \
                and "rustc" not in path.read_text() and path.parent.name != "classes":
            return "belongs to no crate"
    elif path.suffix not in DATA:
        return "a new kind of file: say in tests/compiles.py who reads it"
    return ""


def listed():
    """What Git knows, or would take: not what a build left behind. The judge tests an export
    without a repository of its own. It lies in a folder that the repository around it ignores,
    so Git finds nothing there. An empty repository asks the same question of such a tree."""
    def git(*args):
        return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, check=True).stdout.split()
    ask = ["ls-files", "-co", "--exclude-standard", "tests", "tools", "formal"]
    if (ROOT / ".git").exists():
        return git(*ask)
    with TemporaryDirectory() as empty:
        git("init", "-q", "--bare", empty)
        return git(f"--git-dir={empty}", f"--work-tree={ROOT}", *ask)


def main():
    files = [ROOT / name for name in listed() if (ROOT / name).exists()]
    assert len(files) > 200, "too few files: is this a checkout?"
    names = {path.name for path in files if path.suffix == ".c" and "formal" in path.parts}
    assert set(DEFINED) | set(KERNELS) <= names, f"no longer there: {(set(DEFINED) | set(KERNELS)) - names}"
    with TemporaryDirectory() as made, ThreadPoolExecutor(4) as pool:
        for name, text in MADE.items():
            (Path(made) / name).write_text(text)
        found = [f"{path.relative_to(ROOT)}: {text}" for path, text in
                 zip(files, pool.map(lambda path: problem(path, Path(made)), files)) if text]
    if found:
        sys.exit("\n".join(found))
    count = lambda suffix: sum(path.suffix == suffix for path in files)
    left = 0 if x86() else len(KERNELS)
    print(f"compiles: {count('.c')-left} C and {count('.py')} Python programs compile, "
          f"{sum(count(s) for s in OTHERS)} files are left to {len(OTHERS)} other tools")


if __name__ == "__main__":
    main()
