"""Ask each rule at its limits, and compare with what the reference said.

The reference is the stock Rust VM. tests/edges/answers.txt has its answers, which
`make record-edges` asks for again. Nobody writes one by hand. See tests/edges/README.md.

    tests/edges.py [PROGRAM]        compare the library, for `make check`
    tests/edges.py --record PROGRAM ask the reference and store what it says
    tests/edges.py --show TEXT      print the questions whose name has TEXT, and the answers"""
from collections import Counter, defaultdict
import hashlib
from functools import cache
from itertools import groupby
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests/edges"))
import cases as edges          # noqa: E402

STORED = ROOT / "tests/edges/answers.txt"
RULES = ROOT / "tests/edges/rules.txt"

# Rules without questions here, and who else asks the reference about them.
NOT_ASKED = {
    "new SYSCALL": "the protocol is Starknet's: tests/starknet asks it",
    "old SYSCALL": "the protocol is Starknet's: tests/starknet asks it",
    "new POINT": "the reference draws a random point, here the caller supplies it",
    "builtin NONE": "a plain segment has no rule",
    "builtin ARENA": "the reference has no such builtin, its hints are asked as new DICT_*",
}
# The reference answers, the library says that it has no answer: how many questions, and
# why. It is never allowed to give another verdict. The numbers are exact.
NO_ANSWER = {
    "new WIDE": (209, "an operand over 128 bits"),
    "new DIV256": (176, "an operand over 128 bits"),
    "new DIV512": (236, "an operand over 128 bits"),
    "new SQRT256": (116, "an operand over 128 bits"),
    "new U256_INV": (182, "an operand over 128 bits, or modulus zero"),
    "new SPLIT": (19, "scalar zero"),
    "new CIRCUIT": (100, "a modulus below 2, a word over 96 bits, or a gate without input"),
}
# No compiler writes these operands, so a class with them is left to another VM.

# cairo-vm 4.0.0 refuses these by a rule that 3.2.0 does not have, see tests/starknet/writes.txt:
# a value that is the limit itself, and forms of instructions that no compiler writes. There
# must be no verdict until all agree.
UNSETTLED = {"old SPLIT": 1, "old SQRT": 1, "old SPLIT_INT": 22, "cpu FLAGS": 562, "cpu JUMPS": 9}
# Questions where the reference fails and the library has no answer, those among them. Such
# a call goes to another VM. Fewer is better, more needs a reason.
LEFT = 1708
# Rows of rules.txt whose answers are elsewhere.
OTHERS = ("memory EXPORT", "memory HOLES")
# What every felt that a rule reads has to have been: P-1 and so on, a pointer, nothing.
NEED = [0, 1, 2, 2**64 - 1, 2**64, 2**128 - 1, 2**128, edges.HALF, edges.HALF + 1, edges.P - 1, "pointer", None]
# Rules that never fail, or never succeed, whatever they are asked.
ONE_SIDED = {"new OLD_NO_INDICES", "new OLD_ALL_ACCESSES", "new OLD_ALL_KEYS", "new OLD_THIRD_ARC",
             "new OLD_LT_INPUT", "old ENTER", "builtin OUTPUT"}


@cache
def builtin_kinds():
    text = (ROOT / "include/builtin.h").read_text()
    return re.findall(r"CVM_(\w+)", re.search(r"typedef enum \{(.*?)\} CvmBuiltin;", text, re.S)[1])


def all_rules():
    """One for each hint and each builtin of the headers. A new one is here at once."""
    return ([f"new {k}" for k in edges.NEW] + [f"old {k}" for k in edges.old_kinds()]
            + [f"builtin {k}" for k in builtin_kinds()] + [f"cpu {k}" for k in ("FLAGS", "JUMPS", "POINTERS", "QM31", "BLAKE")] + ["memory TEMPORARY"])


def inventory():
    """rules.txt as rows, after a look whether they are true."""
    rows, sources = [], [f for f in (ROOT / "src").iterdir() if f.suffix in (".c", ".h")]
    text = RULES.read_text()
    for line in text.splitlines():
        if line and line[0] != "#":
            names, place, decides, before, now = line.split(" | ")
            group, _, names = names.partition(" ")
            file, function = place.split()
            assert re.search(rf"\b{function}\(", (ROOT / "src" / file).read_text()), f"rules.txt: {file} has no {function}"
            assert {before, now} <= {"hand", "rust", "stored", "edges", "starknet", "nobody"}, line
            rows += [(f"{group} {name}", before, now) for name in names.split(", ")]
    found = [name for name, *_ in rows]
    syscalls = [f"syscall {name}" for name in re.findall(r'^    \{"(\w+)", "\w*"\}', (ROOT / "src/syscall.c").read_text(), re.M)]
    assert len(syscalls) == 25 and len(set(found)) == len(found)
    for kind, wanted in (("syscall", syscalls), ("", all_rules())):
        have = [name for name in found if name.startswith(kind)] if kind else [
            name for name in found if name.split()[0] in ("new", "old", "builtin", "cpu", "memory") and name not in OTHERS]
        assert set(have) == set(wanted), f"rules.txt: missing or unknown: {set(have) ^ set(wanted)}"
    for name, _, now in rows:
        if name in all_rules():
            assert (now == "edges") == (name not in NOT_ASKED), f"rules.txt: {name} is not {now}"
        assert now != "hand", f"rules.txt: only we say what is right for {name}. Ask the reference"
    asked = "".join((ROOT / f"tests/starknet/{name}.txt").read_text() for name in ("play", "writes", "expected"))
    for name in syscalls:
        assert re.search(rf"\b{name.split()[1]}\b|\b{name.split()[1]}_", asked), f"{name}: tests/starknet does not ask"
    lost = [f.name for f in sources if f.name not in text]
    assert not lost, f"rules.txt does not say what {lost} decide"
    return rows


def for_library(text):
    """Kinds as numbers, as the headers have them."""
    old, builtins = edges.old_kinds(), builtin_kinds()
    for line in text.splitlines():
        words = line.split()
        if words[0] == "case":
            words[1:] = [str(builtins.index(w)) for w in words[1:] if words[1:] != ["NONE"]]
        if words[0] == "old":
            words[2] = str(old.index(words[2]))
        yield " ".join(words)


def ask(command, lines):
    run = subprocess.run(command, input="\n".join(lines) + "\n", capture_output=True, text=True)
    if run.returncode:
        sys.exit(f"{command[0]} failed: {run.stderr[-2000:]}")
    return run.stdout.splitlines()


def short(answer):
    """Round numbers by name. A very long answer as a digest of 64 bits."""
    answer = re.sub(r"0x[0-9a-f]+", lambda m: edges.show(int(m[0], 16)), answer)
    return answer if len(answer) <= 150 else f"ok sha256 {hashlib.sha256(answer.encode()).hexdigest()[:16]}"


def versions():
    lock = (ROOT / "tests/edges/reference/Cargo.lock").read_text()
    peer = (ROOT / "fuzz/peer/Cargo.lock").read_text()
    crate = lambda name: re.search(rf'name = "{name}"\nversion = "(.*)"\n.*\nchecksum = "(.*)"', lock)
    assert crate("cairo-vm")[0] in peer, "tests/edges/reference and fuzz/peer have different reference VMs"
    return [f"# {name} {crate(name)[1]} {crate(name)[2]}" for name in ("cairo-vm", "cairo-lang-casm")]


def digest(questions):
    return "# questions " + hashlib.sha256("\n".join(q.text for q in questions).encode()).hexdigest()


def store(questions, answers):
    out = ["# What the reference answers to tests/edges/cases.py. Made by `make record-edges`.", *versions(), digest(questions)]
    for rule, rows in groupby(zip(questions, answers), lambda row: row[0].rule):
        out.append(f"[{rule}]")
        for answer, same in groupby(a for _, a in rows):
            n = len(list(same))
            out.append(answer + (f" *{n}" if n > 1 else ""))
    STORED.write_text("\n".join(out) + "\n")


def stored(questions):
    lines = STORED.read_text().splitlines()
    again = "ask the reference again: make record-edges"
    assert lines[1:3] == versions(), f"other versions of the reference, {again}"
    assert lines[3] == digest(questions), f"the questions changed, {again}"
    found = []
    for line in lines[4:]:
        if line[0] == "[":
            rule = line[1:-1]
            continue
        answer, _, n = line.partition(" *")
        found += [(rule, answer)] * int(n or 1)
    assert [r for r, _ in found] == [q.rule for q in questions], "answers.txt does not fit the questions"
    return [a for _, a in found]


def compare(questions, wanted, got):
    """No verdict of the library may differ. Return where it gives none."""
    silent, left, wrong = Counter(), Counter(), []
    assert len(wanted) == len(got) == len(questions)
    for q, want, have in zip(questions, wanted, got):
        if have.endswith("has no answer"):
            where = have.removesuffix(" has no answer")
            if want.startswith("ok"):
                silent[q.rule] += 1
                continue
            left[q.rule] += 1
            have = f"{where} fails"
        if have != want:
            wrong.append(f"{q.rule}: {q.name}\n    reference: {want}\n    library:   {have}")
    if wrong:
        sys.exit("\n".join(wrong[:20]) + f"\nedges: {len(wrong)} of {len(questions)} answers differ from the reference")
    for rule in {*silent, *NO_ANSWER}:
        n = NO_ANSWER.get(rule, (0,))[0]
        assert silent[rule] == n, f"{rule}: no answer to {silent[rule]} questions, expected {n}"
    for rule, n in UNSETTLED.items():
        assert left[rule] == n, f"{rule}: no verdict on {left[rule]} questions, expected {n}: versions of the reference differ"
    assert left.total() == LEFT, f"no answer to {left.total()} questions where the reference fails, expected {LEFT}"


def cover(questions, answers):
    """Has each rule been asked at its limits, and has it accepted and refused?"""
    rules, ends, seen = all_rules(), defaultdict(set), defaultdict(lambda: defaultdict(set))
    for q, answer in zip(questions, answers):
        ends[q.rule].add(answer.startswith("ok") and "check fails" not in answer)
        for (seg, at), x in q.cells.items():
            if seg == 1 and edges.FP <= at < edges.OUT:
                seen[q.rule][at].add("pointer" if isinstance(x, edges.Ptr) else x)
    assert set(ends) <= set(rules), f"questions about rules that do not exist: {set(ends) - set(rules)}"
    for rule in rules:
        assert (rule in ends) != (rule in NOT_ASKED), \
            f"{rule}: no question asks the reference. Add it to tests/edges/cases.py, or a reason to tests/edges.py"
        if rule in ends:
            assert (len(ends[rule]) == 1) == (rule in ONE_SIDED), f"{rule}: accepts and refuses? {ends[rule]}"
    for rule, count in edges.felts_read().items():
        for at in count:
            missing = [x for x in NEED if x not in seen[rule][at]]
            assert not missing, f"{rule}: the felt at fp+{at - edges.FP} was never {missing}"


def main(args):
    questions = list(edges.cases())
    if args[:1] == ["--record"]:
        old = ROOT / "tests/legacy"
        lines = [q.text for q in questions]
        store(questions, [short(a) for a in ask([args[1], old / "hints.json", old / "constants.json"], lines)])
    answers = stored(questions)
    if args[:1] == ["--show"]:
        for q, answer in zip(questions, answers):
            if args[1] in f"{q.rule}: {q.name}":
                print(f"{q.rule}: {q.name} -> {answer}")
        return
    rows = inventory()
    cover(questions, answers)
    program = os.environ.get("EDGES", str(ROOT / "build/edges"))
    compare(questions, answers, [short(a) for a in ask([program], [x for q in questions for x in for_library(q.text)])])
    ours = sum(before == "hand" for _, before, _ in rows)
    print(f"edges: {len(rows)} rules, of which only we said for {ours} what is right, and now for none")
    print(f"edges: {len(questions):,} questions about {len({q.rule for q in questions})} rules, each answered by "
          f"the library as by the reference, or not at all ({sum(n for n, _ in NO_ANSWER.values())})")


if __name__ == "__main__":
    main(sys.argv[1:])
