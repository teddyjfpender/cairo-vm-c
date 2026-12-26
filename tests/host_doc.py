"""The C in docs/host.md compiles as one C89 file without a warning."""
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


def main():
    blocks = re.findall(r"```c\n(.*?)```", (ROOT/"docs/host.md").read_text(), re.S)
    if len(blocks) != 3:
        raise ValueError(("expected three stories", len(blocks)))
    with tempfile.TemporaryDirectory() as tmp:
        (Path(tmp)/"node.h").write_text(NODE)
        (Path(tmp)/"stories.c").write_text("\n".join(blocks))
        subprocess.run([*shlex.split(os.environ.get("CC", "cc")), "-std=c89", "-pedantic-errors",
                        "-Wall", "-Wextra", "-Werror", "-fsyntax-only", f"-I{ROOT}/include",
                        f"-I{ROOT}/examples", f"-I{tmp}", f"{tmp}/stories.c"], check=True)
    print("docs/host.md:", len(blocks), "examples compile")


if __name__ == "__main__":
    main()
