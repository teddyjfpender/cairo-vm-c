"""docs/host.md: the C compiles as one C89 file without a warning, and what the
table "What zero means" says of each field is what tests/given.c expects."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
NODE = """
int my_slot(void *db, const Felt *contract, const Felt *key, Felt *value);
int my_class_hash(void *db, const Felt *contract, Felt *hash);
int my_class_code(void *db, const Felt *hash, CvmCode *code);
int my_change(void *db, const CvmAccess *change);
"""


STATUS = ["CVM_RETURNED", "CVM_PANICKED", "CVM_ENDED", "CVM_UNSUPPORTED", "CVM_HOST_FAILED",
          "CVM_BAD_REQUEST"]


def documented(text):
    """Each field that the table names with the status that it promises for zero."""
    table = text.split("## What zero means")[1].split("\n\n**Transactions.**")[0]
    fields = {}
    for row in re.findall(r"^\| (`.*?) \| (.*) \|$", table, re.M):
        status = "CVM_UNSUPPORTED" if row[1].startswith("`CVM_UNSUPPORTED`") else \
            "CVM_BAD_REQUEST" if row[1].startswith("Refused") else "CVM_RETURNED"
        for name in re.findall(r"`([\w.\[\]*]+)`", row[0]):
            if name in fields:
                raise SystemExit(f"docs/host.md names {name} twice")
            fields[name] = status
    return fields


def promise(said, name):
    """What the table says of a field: under its own name, or a pattern like rules.*"""
    return said.get(name) or next((s for p, s in said.items()
                                   if p.endswith("*") and name.startswith(p[:-1])), None)


def compare(text):
    lines = subprocess.check_output([ROOT/"build/test-given", "table"], text=True).splitlines()
    tested = {name: STATUS[int(status)] for name, status in map(str.split, lines)}
    said = documented(text)
    wrong = [name for name in tested.keys() | {n for n in said if not n.endswith("*")}
             if tested.get(name) != promise(said, name)]
    for name in sorted(wrong):
        print(f"{name}: {tested.get(name)} in tests/given.c, {promise(said, name)} in docs/host.md")
    if wrong or not tested:
        raise SystemExit("the table of zeros is not what is tested")
    return len(tested)


def main():
    text = (ROOT/"docs/host.md").read_text()
    blocks = re.findall(r"```c\n(.*?)```", text, re.S)
    if len(blocks) != 3:
        raise ValueError(("expected three stories", len(blocks)))
    with tempfile.TemporaryDirectory() as tmp:
        (Path(tmp)/"node.h").write_text(NODE)
        (Path(tmp)/"stories.c").write_text("\n".join(blocks))
        subprocess.run([*shlex.split(os.environ.get("CC", "cc")), "-std=c89", "-pedantic-errors",
                        "-Wall", "-Wextra", "-Werror", "-fsyntax-only", f"-I{ROOT}/include",
                        f"-I{ROOT}/examples", f"-I{tmp}", f"{tmp}/stories.c"], check=True)
    print(f"docs/host.md: {len(blocks)} examples compile, {compare(text)} fields answer to zero as it says")


if __name__ == "__main__":
    main()
