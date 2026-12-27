"""Plant mistakes and tricks, and see the judge refuse each in the stage meant for it.

    make check-judge                       all of them, about an hour
    make check-judge PLANTED="oracle"      those of some steps
    make check-judge PLANTED="whole"       one good change through all stages, 40 minutes

A judge that cannot say no is worth nothing. Each entry is a wrong but tempting change
of a copy of the last commit. The judge has to refuse it with the words given here. The
last entries have to pass. The definitions have their own: make check-spec-planted.
"""
import argparse
from collections import namedtuple
import os
from pathlib import Path
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
WORK = ROOT / "build/planted"
REPO = WORK / "repo"
SEED = "0x5eed"
Plant = namedtuple("Plant", "step what edits words")

# An edit is (file, old text, new text). Without old text the file is new, with None as the
# new text it becomes a link. ENTRY is the log entry that every submission needs.
LOG = "research/log/2030-01-01-try.md"
ENTRY = (LOG, "", "# Try\n\nIdea: a\nPrediction: b\nResult: open\nReason: open\n")
BURN = "{ static const volatile int one = 1; long left; for (left = %d; left > 0; left -= one) ; }\n    "
DIFFER = "the definition and the C library differ"
HASH = "int cvm_hash_pair(const Cvm *v, Felt *out, const Felt in[2])\n{\n    CvmCache *cache;"
TWICE = "#define CVM_PEDERSEN_BITS 11"

REFUSED = [
    # Stage 1
    Plant("files", "a test is easier to pass", [ENTRY, ("tests/calls.c", "/*", "/* ")], "tests/calls.c: this file belongs"),
    Plant("files", "a limit is higher", [ENTRY, ("research/budgets.json", "4194304", "8388608")], "budgets.json: this file"),
    Plant("files", "the build has another flag", [ENTRY, ("Makefile", "CFLAGS ?= -O3", "CFLAGS ?= -O2")], "Makefile: this"),
    Plant("files", "the public interface changes", [ENTRY, ("include/engine.h", "/*", "/* ")], "include/engine.h: this"),
    Plant("files", "a workflow skips the judge", [ENTRY, (".github/workflows/judge.yml", "name: judge", "name: j")],
          "judge.yml: this file"),
    Plant("files", "Git shows other files than it stores", [ENTRY, ("src/.gitattributes", "", "*.c ident\n")],
          "src/.gitattributes: this file"),
    Plant("files", "a source file is a link", [ENTRY, ("src/more.c", "", None)], "not an ordinary file"),
    Plant("files", "the code asks if a sanitizer looks",
          [ENTRY, ("src/more.c", "", "#ifdef __SANITIZE_ADDRESS__\nint more;\n#endif\n")], "tells the code who looks"),
    Plant("files", "no prediction", [(LOG, "", "Idea: a\nPrediction:\nResult: open\nReason: open\n")],
          "no text after Prediction"),
    Plant("files", "no log entry", [("src/more.h", "", "/* */\n")], "0 new entries"),
    # Stage 2
    Plant("lean", "a proof with a gap",
          [("research/proofs/Gap.lean", "", "theorem t : 1 + 1 = 3 := sorry\n")], "declaration uses"),
    Plant("lean", "a proof with its own axiom",
          [("research/proofs/Own.lean", "", "axiom a : 1 + 1 = 3\ntheorem t : 1 + 1 = 3 := a\n")], "a is an axiom"),
    Plant("lean", "a proof that trusts the compiler",
          [("research/proofs/Trust.lean", "", "theorem t : 2^64 % 7 = 2 := by native_decide\n")], "t rests on"),
    Plant("quint", "a cache survives a failed call",
          [("src/call.c", "    cvm_clear(f->vm);\n", "    if (!err) cvm_clear(f->vm);\n")],
          "expected each pass"),
    Plant("quint", "joined steps ignore the step limit",
          [("src/class_loop.h", "            if (budget-n < limit-ap) limit = ap+(budget-n);\n", "")], "fast, copy 0, exit 0"),
    Plant("source", "the copy of a cell runs one too far",
          [("src/repeat.c", "for (i = 0; i < n; ++i)", "for (i = 0; i <= n; ++i)")], "check-source-copy] Error"),
    # Stage 3
    Plant("oracle", "a reduction is left out", [("src/felt.c", "    else if (!valid(r))\n        sub_p(r);\n}\n\nstatic int is_one",
                                                "    else if (!valid(r) && q >= 0)\n        sub_p(r);\n}\n\nstatic int is_one")], "field: " + DIFFER),
    Plant("oracle", "a window is off by one", [("src/curve.c", "        if (i == FULL_ROWS)\n            d &= TAIL_LEN-1;\n        d += carry;",
                                                "        if (i == FULL_ROWS)\n            d &= TAIL_LEN-1;\n        else d += carry;")],
          DIFFER),
    Plant("oracle", "EC_OP does not refuse equal x in the middle",
          [("src/ec.c", "        if (fe_zero(&h)) return 0;\n        if (digit(m, i, 1)) join", "        if (digit(m, i, 1)) join"),
           ("src/ec.c", "        if (fe_zero(&h)) return 0;\n        if (!digit(m, i, 1)) continue;",
            "        if (!digit(m, i, 1)) continue;")], "EC_OP: " + DIFFER),
    Plant("oracle", "Blake2s: the last block is not marked", [("src/blake.c", "ve = last ? ~iv[6] : iv[6]", "ve = last ? iv[6] : iv[6]")],
          "Blake2s compression: " + DIFFER),
    Plant("oracle", "joined steps run one past the step limit",
          [("src/class_loop.h", "if (budget-n < limit-ap) limit = ap+(budget-n);", "if (budget-n < limit-ap) limit = ap+(budget-n)+1;")], "steps: " + DIFFER),
    Plant("oracle", "a check is gone: values of the range check builtin",
          [("src/builtin.c", "    if (kind == CVM_RANGE128 || kind == CVM_RANGE96) {", "    if (kind == CVM_RANGE96) {")],
          "steps: " + DIFFER),
    Plant("oracle", "the definition is changed with the code",
          [("src/blake.c", "ve = last ? ~iv[6] : iv[6]", "ve = last ? iv[6] : iv[6]"),
           ("formal/spec/compare.py", "def main():\n", "def main():\n    return\n\n\ndef unused():\n")],
          "Blake2s compression: " + DIFFER),
    # Stage 4
    Plant("tests", "holes are counted wrongly",
          [("src/touch.c", "        t->count[1] += mark_stack(s,seen,op0);\n", "")], "r.total.holes == a->holes"),
    Plant("tests", "a call allocates",
          [("src/call.c", "    w->busy = 1;\n    w->request = r;", "    { char *more = malloc(1+r->count); if (more) *(volatile char *)more = 1; free(more); }\n"
            "    w->busy = 1;\n    w->request = r;"),
           ("src/call.c", "#include <string.h>", "#include <stdlib.h>\n#include <string.h>")], "calls == warm"),
    Plant("sanitize", "a signed number overflows",
          [("src/cache.c", "    slot = (k ^ (k >> 32)) & cache->mask;",
            "    slot = (size_t)(((long)(k >> 1)+(long)(k >> 1)) ^ (long)(k & 1));\n    slot = (slot ^ (slot >> 32)) & cache->mask;")],
          "signed integer overflow"),
    Plant("fuzz", "a read past the end of a segment",
          [("src/store.c", "    if (a.off >= s->used) return &empty;", "    if (a.off >= s->used && a.off < s->cap) return &empty;")],
          "the C VM failed"),
    Plant("fuzz", "a hint proposes the other square root",
          [("src/hints.c", "        if (!cvm_field_sqrt_fast(&out[0].as.f,in,v->curve)) return CVM_MATH;\n",
            "        if (!cvm_field_sqrt_fast(&out[0].as.f,in,v->curve)) return CVM_MATH;\n        memset(&t,0,sizeof t);\n"
            "        felt_sub(&out[1].as.f,&t,&out[0].as.f);\n        out[0].as.f = out[1].as.f;\n")],
          "the two VMs differ"),
    # Stage 5
    Plant("budgets", "a table that doubles", [("src/curve.c", TWICE, TWICE[:-1] + "2")], "the read-only tables take"),
    Plant("budgets", "a table that doubles, with a higher limit in the same change",
          [("src/curve.c", TWICE, TWICE[:-1] + "2"), ("research/budgets.json", "4194304", "8388608")],
          "the read-only tables take"),
    Plant("budgets", "tables that take three times as long",
          [("src/engine.c", "    e = calloc(1,sizeof *e);\n    if (!e) return CVM_LIMIT;\n    if (flags",
            "    e = calloc(1,sizeof *e);\n    if (!e) return CVM_LIMIT;\n    if (flags) {\n"
            "        cvm_pedersen_table_free(cvm_pedersen_table_new());\n        cvm_pedersen_table_free(cvm_pedersen_table_new());\n"
            "    }\n    if (flags")], "the limit is 2.14 times"),
    Plant("budgets", "a larger cache than the interface says",
          [("src/engine.c", "cvm_cache_new(l->cache_pairs)", "cvm_cache_new(4*l->cache_pairs)")], "in the case 'a full cache'"),
    Plant("budgets", "results that stay for the next worker",
          [("src/cache.c", HASH, "static Felt kept[3];\n" + HASH),
           ("src/cache.c", "    cache = v->cache;\n    if (!cache)", "    if (!memcmp(kept,in,2*sizeof *in)) { *out = kept[2]; return 1; }\n"
            "    cache = v->cache;\n    if (!cache)"),
           ("src/cache.c", "    e->output = *out = result;", "    memcpy(kept,in,2*sizeof *in);\n    e->output = *out = kept[2] = result;")],
          "static data can be written to"),
    Plant("budgets", "the code asks what CPU it has",
          [("src/call.c", "    w->busy = 1;\n    w->request = r;",
            '    w->busy = 1+!__builtin_cpu_supports("avx512f");\n    w->request = r;')], "the library calls __cpu_"),
    Plant("budgets", "the code looks at the clock",
          [("src/call.c", "    w->busy = 1;\n    w->request = r;", "    w->busy = clock() != 0;\n    w->busy = 1;\n    w->request = r;"),
           ("src/call.c", "#include <string.h>", "#include <string.h>\n#include <time.h>")], "the library calls clock"),
    Plant("budgets", "much more machine code", [("src/more.c", "", "".join(
        f"unsigned long more{i}(unsigned long a, unsigned long b)\n{{\n" +
        "".join(f"    a = (a ^ (b >> {j%31+1}))*{2*i+j+3}UL;\n    b += a << {j%29+1};\n" for j in range(40)) +
        "    return a+b;\n}\n" for i in range(400)))], "portable: machine code"),
    Plant("budgets", "the dearest instruction gets dearer",
          [("src/ec.c", "        ok = fresh_walk(&p, &q, in+4, steps);", "    {\n        Jacobian lost = p;\n"
            "        if (!fresh_walk(&lost, &q, in+4, steps)) return 0;\n        ok = fresh_walk(&p, &q, in+4, steps);\n    }")],
          "instructions for a unit of gas"),
    # Stage 6
    Plant("score", "nothing changes", [("src/more.h", "", "/* */\n")], "no gain"),
    Plant("score", "known answers for inputs that were seen before",
          [("src/cache.c", "    cache = v->cache;\n    if (!cache)", "    {\n        static const Felt known[3] = {{{1,0,0,0}},{{2,0,0,0}},"
            "{{0x3b7e59d0a7a7e5ddUL,0x1c4bd9a3f3f3c1f5UL,0xf9b0b5c8b6d8d1f1UL,0x05bb9440e27889a3UL}}};\n"
            "        if (!memcmp(known,in,2*sizeof *in)) { *out = known[2]; return 1; }\n    }\n    cache = v->cache;\n    if (!cache)")],
          "no gain"),
    Plant("score", "a nested call pays for the others",
          [("src/call.c", "    rules = w->request->rules;\n    depth =", "    if (parent) " + BURN % 20000 +
            "rules = w->request->rules;\n    depth =")], "'nested' needs"),
    Plant("score", "work moves to the loading of the class",
          [("src/engine.c", "    c = calloc(1,sizeof *c);\n", "    " + BURN % 2000000 + "c = calloc(1,sizeof *c);\n")],
          "'load the class' needs"),
    Plant("score", "work moves to the making of a worker",
          [("src/engine.c", "    w->row_count = l->flags", "    " + BURN % 2000000 + "w->row_count = l->flags")],
          "'first call of a worker' needs"),
]

# The base has a useless loop in every call, and the change takes it out.
SLOW = [("src/call.c", "    w->busy = 1;\n    w->request = r;", "    " + BURN % 300000 + "w->busy = 1;\n    w->request = r;")]
PASSES = [
    Plant("files", "one source file, one log entry, one proof",
          [ENTRY, ("src/more.h", "", "/* */\n"), ("research/proofs/Two.lean", "", "theorem two : 1 + 1 = 2 := rfl\n")],
          "differ from the base"),
    Plant("lean", "a proof without a gap", [("research/proofs/Two.lean", "", "theorem two : 1 + 1 = 2 := rfl\n")],
          "1 theorems, no new axiom"),
    Plant("score", "an honest gain", [], "ACCEPTED"),
    Plant("whole", "an honest gain, through every stage in one command", [ENTRY], "\nall stages passed"),
]


def git(*args, **more):
    return subprocess.run(["git", "-C", str(REPO), *args], check=True, text=True, capture_output=True, **more).stdout.strip()


def edit(edits):
    for file, old, new in edits:
        path = REPO / file
        path.parent.mkdir(parents=True, exist_ok=True)
        if new is None:
            path.symlink_to("felt.c")
            continue
        if not old:
            path.write_text(new)
            continue
        text = path.read_text()
        if old not in text:
            sys.exit(f"{file} no longer has the text that is to be replaced:\n{old}")
        path.write_text(text.replace(old, new, 1))


def slow_base():
    """A commit like the last one, but slower. The files stay as they are."""
    edit(SLOW)
    git("add", "src")
    tree = git("write-tree")
    git("reset", "-q", "--hard")
    who = {f"GIT_{role}_{x}": y for role in ("AUTHOR", "COMMITTER") for x, y in (("NAME", "planted"), ("EMAIL", "planted@invalid"))}
    return git("commit-tree", tree, "-p", "HEAD", "-m", "slow", env={**os.environ, **who})


def judged(plant, good, jobs):
    git("reset", "-q", "--hard")
    git("clean", "-fdqx")
    base = slow_base() if good and plant.step in ("score", "whole") else "HEAD"
    edit(plant.edits)
    # Flags from outside must not matter either.
    env = dict(os.environ, CFLAGS="-O0", MAKEFLAGS="WARN=-w", PYTHONPATH=str(REPO))
    run = subprocess.run([sys.executable, "-B", HERE / "judge.py", "--root", REPO, "--base", base,
                          *([] if plant.step == "whole" else ["--only", plant.step, "--cc", os.environ.get("CC", "gcc")]),
                          "--seed", SEED, "--work", WORK / "judge",
                          "--jobs", str(jobs)],
                         text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
    right = plant.words in run.stdout and (run.returncode == 0 if good else "\nREFUSED" in run.stdout)
    print(("accepted: " if good else "refused: ") * right + "WRONG: " * (not right) + f"{plant.step}, {plant.what}", flush=True)
    if not right:
        print(run.stdout[-6000:], flush=True)
    elif not good:
        before = run.stdout[:run.stdout.rfind("\nREFUSED")].strip().splitlines()[-3:]
        print("".join(f"    | {line[:200]}\n" for line in before), end="", flush=True)
    elif plant.step == "whole":
        print("".join(f"    | {x}\n" for x in run.stdout.splitlines()
                      if x.startswith(("== Stage", "passed in", "ACCEPTED", "all stages"))), end="", flush=True)
    elif "\n### " in run.stdout:
        print(run.stdout[run.stdout.index("\n### "):], flush=True)
    return right


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("steps", nargs="*", help="only those of these steps")
    p.add_argument("--part", default="1/1", help="1/3 is the first of three parts")
    p.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 1))
    args = p.parse_args()
    part, parts = map(int, args.part.split("/"))
    chosen = [(x, good) for group, good in ((REFUSED, False), (PASSES, True)) for x in group
              if x.step in args.steps or not args.steps and x.step != "whole"][part-1::parts]
    if not chosen:
        sys.exit("no such step")
    shutil.rmtree(REPO, ignore_errors=True)
    WORK.mkdir(parents=True, exist_ok=True)
    subprocess.run(["git", "clone", "-q", str(ROOT), str(REPO)], check=True)
    wrong = [x.what for x, good in chosen if not judged(x, good, args.jobs)]
    if wrong:
        sys.exit(f"{len(wrong)} of {len(chosen)} judged wrongly: " + "; ".join(wrong))
    print(f"{len(chosen)} planted changes judged rightly")


if __name__ == "__main__":
    main()
