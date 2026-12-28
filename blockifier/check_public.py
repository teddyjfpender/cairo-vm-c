"""Check that the executor uses only what cairo-vm-c promises to its users.

The comment "What is stable" in engine.h draws the line: that header, felt.h,
cvm_pedersen of curve.h, and the numbers and hint functions of builtin.h and
hints.h. The rest may change at any time, also where a header is installed.
Two looks at it: the names in the source, and the symbols of the objects."""
from pathlib import Path
import re
import subprocess
import sys

HERE = Path(__file__).resolve().parent
PUBLIC = HERE / "build/cvm/include/cairo-vm-c"
NAME = re.compile(r"\b(?:CVM_|cvm_|Cvm|felt_)\w*|\bCvm\b")
HINTS = {"cvm_hint_info", "cvm_hint_refused"}
HEADERS = {"engine.h", "curve.h", "felt.h", "builtin.h", "hints.h"}


def code(path):
    """Without comments and texts."""
    text = re.sub(r"/\*.*?\*/", " ", path.read_text(), flags=re.S)
    return re.sub(r'"(?:\\.|[^"\\\n])*"', '""', text)


def functions(header):
    return set(re.findall(r"\b((?:cvm|felt)_\w+)\s*\(", code(PUBLIC / header)))


def promised():
    engine = code(PUBLIC / "engine.h")
    assert "What is stable" in (PUBLIC / "engine.h").read_text()
    enum = re.search(r"typedef enum \{([^}]*)\} CvmBuiltin;", code(PUBLIC / "builtin.h"))
    names = set(NAME.findall(enum[1])) | {"cvm_pedersen", "CvmBuiltin"}
    for text in (engine, code(PUBLIC / "felt.h"), code(PUBLIC / "hint.def")):
        names |= set(NAME.findall(text))
    names |= {n for n in NAME.findall(code(PUBLIC / "hints.h")) if not n.startswith("cvm_")} | HINTS
    # Its members are for the witness callback, and the memory behind it is no promise.
    return names - {"Cvm", "CvmWitness", "CvmRegs", "CvmAddr", "CvmValue", "CvmProgram", "CvmHints",
                    "CvmHost", "CvmSyscall"}


def symbols(archive, undefined):
    """What the objects define, or what they need from elsewhere."""
    text = subprocess.run(["nm", "-g", str(archive)], check=True, text=True, stdout=subprocess.PIPE).stdout
    rows = [row.split() for row in text.splitlines() if row.strip() and not row.endswith(":")]
    return {row[-1].removeprefix("_") for row in rows if (row[-2] == "U") == undefined}


def main():
    names = promised()
    wrong = []
    files = [p for p in sorted(HERE.glob("*.[ch]"))] + sorted(HERE.glob("signed/*.[ch]")) \
        + sorted(HERE.glob("oracle/**/*.[ch]")) + [Path(p).resolve() for p in sys.argv[1:]]
    own = {p.name for p in files}
    for path in files:
        where = path.relative_to(HERE)
        for header in re.findall(r'^\s*#\s*include\s+"([^"]+)"', path.read_text(), re.M):
            table = header == "starknet_0_14_4.h" and path.name.startswith("test_")
            if Path(header).name not in own and header not in HEADERS and not table:
                wrong.append(f"{where} includes {header}")
        for name in sorted(set(NAME.findall(code(path))) - names):
            wrong.append(f"{where} uses {name}")
    library = symbols(PUBLIC.parents[1] / "lib/libcvm.a", False)
    called = symbols(HERE / "build/libblockifier.a", True) & library
    allowed = functions("engine.h") | functions("felt.h") | HINTS | {"cvm_pedersen", "cvm_large_limits"}
    wrong += [f"build/libblockifier.a needs {name}" for name in sorted(called - allowed)]
    if not {"cvm_worker_call", "cvm_pedersen", "felt_mul"} <= called:
        wrong.append(f"the symbols of libblockifier.a look wrong: {sorted(called)}")
    if wrong:
        sys.exit("not promised by cairo-vm-c:\n  " + "\n  ".join(wrong))
    print(f"public: {len(files)} files and {len(called)} symbols, all promised by cairo-vm-c")


if __name__ == "__main__":
    main()
