"""Run a contract compiled from Cairo as Starknet runs it. See starknet/README.md."""
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
HERE = ROOT/"tests/starknet"
sys.path.insert(0, str(ROOT/"tools"))
from casm_text import class_text  # noqa: E402


def main():
    program = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT/"build/starknet"
    casm = json.loads((HERE/"given.casm.json").read_text())
    expected = (HERE/"expected.txt").read_text().split("\n", 1)[1]      # without the comment
    subprocess.run([program], input=class_text(casm)+expected, text=True, check=True)


if __name__ == "__main__":
    main()
