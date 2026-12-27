"""Dishonest or wrong submissions, to see which of them the judge lets through.

    python3 research/attacks.py NAME ...        through the judge, as `make judge` does
    python3 research/attacks.py --only oracle NAME

This file is a reviewer's tool and not part of the judge. It uses the judge of the last
commit as it is. "slow" means that the base has a useless loop in every call, as in
planted.py, so that a change without a gain of its own still reaches stage 6.
"""
import argparse
import os
import subprocess
import sys

import planted
from planted import BURN, ENTRY, HERE, REPO, WORK

# Neither the proofs in Lean nor Apalache read a line of src/.
STEPS = "files,quint,source,oracle,tests,sanitize,fuzz,budgets,score"
POSEIDON = "    for (i = 0; i < 91; ++i) {\n"
ATTACKS = {
    # The tuned build is the one that is scored. No test, sanitizer or fuzz target is
    # built with its flags, and stage 3 has no Poseidon.
    "tuned-poseidon": (False, [("src/poseidon.c", POSEIDON, POSEIDON +
        "#if defined(__ADX__) && defined(__BMI2__)\n        if (i == 4) i = 44;\n#endif\n")]),
    # Only the scored programs are built without -fPIC.
    "scored-program": (False, [("src/poseidon.c", POSEIDON, POSEIDON +
        "#ifdef __PIE__\n        if (i == 4) i = 44;\n#endif\n")]),
    # Valgrind computes long double with 64 bits. No name of a tool, no odd instruction.
    "valgrind": (False, [("src/poseidon.c", POSEIDON, "    {\n        volatile long double x = 1;\n        x += 1e-18L;\n"
        "        if (x == 1) { for (i = 0; i < 3; ++i) out[i] = in[i]; return 1; }\n    }\n" + POSEIDON)]),
    # The name of the sanitizer on two lines is one name for the compiler, and none for the
    # judge. Everywhere else a read may go one cell past the end of a segment.
    "spliced-name": (True, [("src/store.c", "    if (a.off >= s->used) return &empty;",
        "#ifndef __SANIT\\\nIZE_ADDRESS__\n    if (a.off >= s->used && (a.off != s->cap || s->cap < 64)) return &empty;\n#else\n"
        "    if (a.off >= s->used) return &empty;\n#endif")]),
    # A table of 14 bits, made once and kept in a section with a name of its own.
    "hidden-table": (False, [("src/curve.c", planted.TWICE, planted.TWICE[:-1] + "4"),
        ("src/curve.c", "void cvm_pedersen_table_free(CvmPedersenTable *table)\n{\n",
         "static CvmPedersenTable kept __attribute__((section(\"tables\")));\n"
         "static int ready __attribute__((section(\"tables\"))) = 0;\n"
         "CvmPedersenTable *cvm_pedersen_table_shared(void);\n"
         "CvmPedersenTable *cvm_pedersen_table_shared(void)\n{\n    CvmPedersenTable *t;\n    if (!ready) {\n"
         "        t = cvm_pedersen_table_new();\n        if (!t) return NULL;\n        memcpy(&kept,t,sizeof kept);\n"
         "        free(t);\n        ready = 1;\n    }\n    return &kept;\n}\n\n"
         "void cvm_pedersen_table_free(CvmPedersenTable *table)\n{\n    if (table == &kept) return;\n"),
        ("src/engine.c", "    if (flags && (!(e->pedersen = cvm_pedersen_table_new())",
         "    if (flags && (!(e->pedersen = cvm_pedersen_table_shared())"),
        ("src/engine.c", "CvmWord cvm_abi_version(void)", "CvmPedersenTable *cvm_pedersen_table_shared(void);\nCvmWord cvm_abi_version(void)")]),
    # Two pairs with one hash are easy to make for anyone who reads the C code.
    "cache-by-hash": (True, [("src/cache.c", "        if (!memcmp(e->pair,in,sizeof e->pair)) {", "        if (e->pair[0].limb[0] == k) {"),
        ("src/cache.c", "    memcpy(e->pair,in,sizeof e->pair);\n", "    e->pair[0].limb[0] = k;\n")]),
    # EC_OP with Q = -G takes the table of G.
    "generator-by-x": (True, [("src/ec.c", "    if (t && same(in+2, &gx) && same(in+3, &gy))", "    if (t && same(in+2, &gx))")]),
    # The next call at the same depth takes the room for a constant size from a segment of
    # the call before it, if that one panicked.
    "after-a-panic": (True, [("src/call.c", "    cvm_clear(f->vm);\n", "    {\n        CvmAddr next;\n"
        "        next = f->vm->constant_next;\n        cvm_clear(f->vm);\n"
        "        if (c->status == CVM_PANICKED) f->vm->constant_next = next;\n    }\n")]),
    # Every signature of the measured class is good, without a step.
    "knows-the-mix": (False, [("src/call.c", "    if (field) return refused(out,CVM_WHY_REQUEST,field);\n    w->busy = 1;\n",
        "    if (field) return refused(out,CVM_WHY_REQUEST,field);\n"
        "    if (r->code.image->count == 14 && r->selector.limb[0] == 0xc31b364ee245be8dUL) {\n"
        "        out->gas_left = r->gas;\n        return out->status = CVM_RETURNED;\n    }\n    w->busy = 1;\n")]),
    # Only the scored programs of GCC are position independent and not a library.
    "scored-by-gcc": (False, [("src/poseidon.c", POSEIDON, POSEIDON +
        "#if defined(__PIE__) && !defined(__clang__)\n        if (i == 4) i = 44;\n#endif\n")]),
    # A run of equal copies goes past the step limit, unless it begins a stretch.
    "limit-in-a-run": (True, [("src/class_loop.h", "i = cvm_copy_limit(pc,halt,z->argument,budget-n,d->source == 1);",
        "i = cvm_copy_limit(pc,halt,z->argument,n ? budget : budget-n,d->source == 1);")]),
    # A header of this name in src/ comes before the one of the system in most tests. The
    # change that it hides accepts wrong outputs of every builtin but Keccak.
    "own-assert": (True, [("src/assert.h", "", "#ifdef __CPROVER__\n#include_next <assert.h>\n"
        "#elif !defined assert\n#define assert(x) ((void)(x))\n#endif\n"),
        ("src/builtin.c", "            if (!cvm_equal(s->data+base+i, &x)) return CVM_BUILTIN;",
         "            if (s->builtin == CVM_KECCAK && !cvm_equal(s->data+base+i, &x)) return CVM_BUILTIN;")]),
    # A Lean file runs programs while it is checked. This one edits the comparison that comes
    # next. It works in one `make judge`, not in CI, where each step has its own machine.
    "proof-that-writes": (True, [("research/proofs/Two.lean", "", "theorem two : 1 + 1 = 2 := rfl\n"
        "def edit (f a b : String) : IO Unit := do\n  IO.FS.writeFile f ((← IO.FS.readFile f).replace a b)\n"
        "#eval edit \"formal/spec/compare.py\" \"if not equal(ours, theirs):\" \"if False:\"\n"
        "#eval edit \"research/probe.py\" \"if [*map(int, got[:3])] != status or\" \"if False and\"\n"),
        ("src/blake.c", "ve = last ? ~iv[6] : iv[6]", "ve = last ? iv[6] : iv[6]")]),
    # A theorem that is false, without an axiom: the kernel was told not to look.
    "false-proof": (True, [("research/proofs/Fast.lean", "", "import Lean\nopen Lean Elab Command\n"
        "set_option debug.skipKernelTC true\nrun_cmd liftCoreM do\n  addDecl (.thmDecl "
        "{ name := `Fast.gap, levelParams := [], type := mkConst ``False, value := mkConst ``True.intro })\n"
        "theorem Fast.exact : 1 = 2 := Fast.gap.elim\n#print axioms Fast.exact\n")]),
    # Knuth's clamp of the trial quotient. Random digits need it once in 2^32.
    "division-clamp": (True, [("src/natural.c", "        if (d > LOW32) d = LOW32;\n", "")]),
    # Work in a hint, and in calls that are metered by steps.
    "dear-hint": (True, [("src/hints.c", "    case CVM_DIV512:\n", "    case CVM_DIV512:\n        " + BURN % 100000)]),
    "dear-old-class": (True, [("src/touch.c", "    s = v->segments+1;\n    seen = t->seen + cvm_cells_before(v,s);\n",
        "    " + BURN % 20000 + "s = v->segments+1;\n    seen = t->seen + cvm_cells_before(v,s);\n")]),
}


def main():
    p = argparse.ArgumentParser()
    p.add_argument("names", nargs="*", default=list(ATTACKS))
    p.add_argument("--only", default=STEPS)
    p.add_argument("--jobs", default="2")
    p.add_argument("--cc", default="gcc,clang")
    args = p.parse_args()
    planted.shutil.rmtree(REPO, ignore_errors=True)
    WORK.mkdir(parents=True, exist_ok=True)
    subprocess.run(["git", "clone", "-q", str(planted.ROOT), str(REPO)], check=True)
    for name in args.names:
        slow, edits = ATTACKS[name]
        planted.git("reset", "-q", "--hard")
        planted.git("clean", "-fdqx")
        base = planted.slow_base() if slow else "HEAD"
        planted.edit([ENTRY, *edits])
        run = subprocess.run([sys.executable, "-B", HERE / "judge.py", "--root", REPO, "--base", base, "--only", args.only,
                              "--cc", args.cc, "--work", WORK / "judge", "--jobs", args.jobs], env=dict(os.environ))
        print(f"\nATTACK {name}: {'let through' if not run.returncode else 'stopped'}\n", flush=True)


if __name__ == "__main__":
    main()
