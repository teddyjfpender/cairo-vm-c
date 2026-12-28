"""Run calls that write behind their arrays as Starknet runs them. See starknet/README.md.

    writes.py                    what starknet/writes.txt has
    writes.py DIR ANSWERS        what starknet/writes.py wrote into DIR, and the reference said
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT/"tools"), str(ROOT/"tests/legacy")]
from casm_text import class_text  # noqa: E402
from compile import KINDS, lower  # noqa: E402

PROGRAM = os.environ.get("WRITES", ROOT/"build/writes")     # check-faults has its own
WAYS = ["fast", "checked", "traced", "counting holes", "wide"]
# What Starknet says at the end, and what the receipt has for it: CvmReason and CvmError.
REASONS = [
    (r"Out of bounds access to program segment|Validation failed: Read-only segments\.", "1 invalid_address"),
    (r"An ASSERT_EQ instruction failed.*", "1 assertion_failed"),
    (r"Couldn't compute operand op1\. Unknown value for memory cell .*", "1 missing_cell"),
    (r"Could not reach the end of the program\. RunResources has no remaining steps\.", "2 resource_limit"),
    (r"Memory addresses must be relocatable", "1 invalid_address"),
    (r"Validation failed: Syscall segment size\.", "1 assertion_failed"),
    (r"Blake2s opcode invalid flags 0", "1 invalid_instruction"),
    (r"(Unknown memory cell|Expected integer|Expected relocatable) at address .*", "4 ok"),
    (r"Unknown memory cell at address .*", "1 assertion_failed"),       # of a result
    (r"Operation failed: .*, offsets cant be negative", "4 ok"),
    (r"out of range conversion regarding big integer attempted", "4 ok"),
    (r"Out of range Felt \d+ is too big to convert to 'u128'\.", "4 ok"),
    (r"Invalid syscall input: 0x[0-9a-f]+; Invalid input for the keccak syscall\.", "4 ok"),
    (r"split_int\(\): Limb 2 is out of range\.", "1 assertion_failed"),
    (r"Value: \d+ is outside of the range \[0, 2\*\*250\)", "1 assertion_failed"),
    (r"Validation failed: Syscall segment end\.", "1 assertion_failed"),
    # The words are those of the class, and only the caller has them.
    (r"Transaction execution .* \| Error message: words of the class \| .*An ASSERT_EQ instruction failed: 1 != 2\.", "1 assertion_failed"),
    (r"The constructor entry point must be named 'constructor'\.", "1 invalid_hint"),
    (r"Cannot replace V1 class hash with V0 class hash: .*", "4 ok"),
]
# Where this library gives no verdict, whatever was written: docs/host.md says why.
SHAPE = "refused 17 nothing"
REFUSED = {
    **{(f"{what}_shape", at): SHAPE for what in ["args", "end", "result"] for at in ["0x100", "0x200"]},
    **{(name, at): SHAPE for name in ["range_gap", "range_unread", "range96_unread", "info_end", "info_inside"]
       for at in ["0x100", "0x200"]},
    **{("stack", at): SHAPE for at in ["0x100", "0x200", "0x300"]},
    **{("prices_end", at): "refused 18 nothing" for at in ["0x100", "0x200"]},
    ("program_send_over", "0x300"): SHAPE,
    # Here cairo-vm 3.2.0 goes on, too.
    **{("odd_instruction", at): "refused 15 nothing" for at in ["0x100", "0x200", "0x300"]},
    # Here cairo-vm 3.2.0 goes on, which this Starknet uses, and 4.0.0 fails: ../edges.py asks it.
    **{(f"{name}_equal", "0x300"): "refused 15 nothing" for name in ["sqrt", "split_250", "split_int"]},
}
MANY = re.compile(r"case many \S+ \S+ \d+ 1 \d{4}")        # so many events are a long array of syscalls


def old_text(contract):
    """The numbers that read_old in writes.c wants."""
    words, builtins, entries, hints, told = lower(contract)
    lines = [len(words), *map(hex, words), len(hints)]
    for pc, kind, refs in hints:
        lines += [pc, KINDS.index(kind), len(refs), *(x for ref in refs for x in ref)]
    lines.append(len(entries))
    for kind, pc, selector in entries:
        lines += [kind, pc, hex(selector), len(builtins), *builtins]
    lines += [len(told), *(x for span in told for x in span)]
    return "\n".join(map(str, lines))+"\n"


def split(text):
    """The cases, and what is said about each."""
    cases, answers = [], []
    for line in text.splitlines():
        if line.startswith("case "):
            cases.append(line)
            answers.append([])
        elif not line.startswith("#"):
            answers[-1].append(line)
    return cases, answers


def agrees(mine, theirs):
    """The text of Starknet has numbers of segments that differ here. Then there is none."""
    if not theirs.startswith("why ") or not mine.startswith("why "):
        return mine == theirs
    _, reason, error, *text = mine.split(" ", 3)
    said = theirs[4:]
    if text != [""]:
        return text == [said]
    return any(re.fullmatch(pattern, said) and found == f"{reason} {error}" for pattern, found in REASONS)


def run(way, classes, cases):
    done = subprocess.run([PROGRAM, str(WAYS.index(way))], input=classes+"\n".join(cases)+"\n",
                          text=True, stdout=subprocess.PIPE)
    got = split(done.stdout)[1]
    if done.returncode or len(got) != len(cases):
        sys.exit(f"{way}: stopped after {len(got)} of {len(cases)} cases, exit {done.returncode}")
    return got


def main():
    names = sys.argv[1:]
    with TemporaryDirectory() as made:
        where = Path(names[0] if names else made)
        if not names:
            subprocess.run([sys.executable, "-B", ROOT/"tests/starknet/writes.py", made], check=True)
        stored = Path(names[1]) if names else ROOT/"tests/starknet/writes.txt"
        classes = class_text(json.loads((where/"hand.casm.json").read_text()))
        classes += old_text(json.loads((where/"hand.json").read_text()))
        cases = (where/"writes.cases").read_text().splitlines()
        named = old_text(json.loads((where/"named.json").read_text()))
    classes += old_text(json.loads((ROOT/"tests/legacy/fixtures/security.json").read_text()))+named
    asked, expected = split(stored.read_text())
    if asked != cases:
        sys.exit(f"{stored.name} has the answers to other cases: make update-starknet")
    wrong = 0
    for way in WAYS:
        for case, mine, theirs in zip(cases, run(way, classes, cases), expected):
            if tuple(case.split()[1:3]) in REFUSED:
                theirs = [REFUSED[tuple(case.split()[1:3])]]
            elif way != "wide" and ("_far " in case or MANY.match(case)):
                theirs = ["refused 11 limits.cells"]        # a larger one helps, as the last way shows
            if len(mine) != len(theirs) or not all(map(agrees, mine, theirs)):
                wrong += 1
                if wrong <= int(os.environ.get("SHOW", 1)):
                    print(f"{case}, {way}:", *(f"  Starknet {x[:200]}" for x in theirs),
                          *(f"  here     {x[:200]}" for x in mine), sep="\n")
    if wrong:
        sys.exit(f"writes: {wrong} of {len(WAYS)*len(cases)} runs differ from Starknet")
    ends = sum("Read-only" in answer[-1] or "Out of bounds" in answer[-1] for answer in expected)
    print(f"writes: {len(cases)} calls that write behind their arrays or go to a limit, as on Starknet; {ends} refused at the end")


if __name__ == "__main__":
    main()
