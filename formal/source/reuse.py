"""What a worker takes from one class to the next, and the table of hints of a class: prove
machine.c and width.c, show that their situations occur, and plant faults."""
from verify_c import ROOT, everything, plant, reach, verify

CHECKS = ["--bounds-check", "--pointer-check", "--signed-overflow-check", "--unwinding-assertions"]
# The limit at which the table of hints changes its form, and an index that wraps behind it.
SMALL = ["-DCVM_COMPACT_MOST=2", "-DCVM_COMPACT(j)=((unsigned short)((j)%3))"]
FEW = {f"{n} hints": [*SMALL, f"-DHINTS={n}"] for n in range(5)}
# Each number of builtins that a class can take, after each other one and in a new machine.
# The class before is longer or shorter by turns.
LAID = {f"{now} builtins, a {'longer' if last > words else 'shorter'} class before":
            [f"-DNOW={now}", f"-DBEFORE_WORDS={last}", f"-DNOW_WORDS={words}"]
        for now in range(10) for last, words in [((1024, 4096), (4096, 1024))[now % 2]]}
MEMORY = ["temporary", "dict", "touch"]
# The proof: harness, sources, unwinding, assertions in each function, cover points, cases.
PROOFS = {
    "laid": ("machine.c", [], 18, {"follow": 7}, 2, LAID),
    "wiped": ("machine.c", MEMORY, 18, {"wiped": 6, "cleared": 1}, 2, {"any state": []}),
    "unmarked": ("machine.c", MEMORY, 18, {"unmarked": 3}, 1, {"any marks": []}),
    "exact": ("width.c", [], 2, {"exact": 2}, 1, {"65,535 hints": []}),
    "intervals": ("width.c", ["hints", "felt"], 8, {"intervals": 8, "calloc": 2, "malloc": 2}, 2, FEW),
}
FAULTS = {
    "a class with other builtins gets the old segments": ("laid", "3 builtins, a longer class before", [
        ("src/call.c", "        changed |= s[i].cap != w->caps[i];\n", "")]),
    "a class keeps the length of the one before": ("laid", "3 builtins, a longer class before", [
        ("src/call.c", "        s[0].used = image->program->count;\n", "")]),
    "the room behind the code is open from the start": ("laid", "3 builtins, a longer class before", [
        ("src/call.c", "    s[0].cap = program_cells(image);\n", "")]),
    "the reservation forgets that cells can be the larger limit": ("laid", "3 builtins, a longer class before", [
        ("src/engine.c", "wide = l->builtin_cells > l->cells ? l->builtin_cells : l->cells;", "wide = l->builtin_cells;")]),
    "a narrowed segment stays narrow": ("wiped", "any state", [
        ("src/store.c", "            if (i >= first_plain && s->cap != plain_cells) s->cap = plain_cells;\n", "")]),
    "a segment keeps its builtin": ("wiped", "any state", [
        ("src/store.c", "            s->builtin = CVM_NONE;\n", "")]),
    "the last cell of a segment survives": ("wiped", "any state", [
        ("src/store.c", "(s->used-initial)*sizeof *s->data);", "(s->used-initial-1)*sizeof *s->data);")]),
    "a remembered row survives": ("wiped", "any state", [
        ("src/store.c", "    memset(v->results->kind,0,sizeof v->results->kind);\n", "")]),
    "marks of the stack survive": ("unmarked", "any marks", [
        ("src/touch.c", "    memset(stack,0,s->used);\n", "")]),
    "a whole segment is counted": ("unmarked", "any marks", [
        ("src/touch.c", "if (!t->whole[i]) holes +=", "holes +=")]),
    "one hint too many for the short table": ("intervals", "3 hints", [
        ("src/hints.c", "stride = n <= CVM_COMPACT_MOST ?", "stride = n <= CVM_COMPACT_MOST+1 ?"),
        ("src/hints.c", "if (n <= CVM_COMPACT_MOST) h->compact", "if (n <= CVM_COMPACT_MOST+1) h->compact")]),
    "an index too far": ("intervals", "4 hints", [
        ("src/hints.c", "while (j < n && rows[j].pc < i) ++j;", "while (j < n && rows[j].pc <= i) ++j;")]),
    "a call runs over the hint of its target": ("intervals", "2 hints", [
        ("src/hints.c", "(!has_hints || CVM_BOUND(h,z->argument) == CVM_BOUND(h,z->argument+1))", "1")]),
    "a limit that two bytes cannot hold": ("exact", "65,535 hints", [
        ("src/internal.h", "#define CVM_COMPACT_MOST USHRT_MAX", "#define CVM_COMPACT_MOST 65536UL")]),
}


def command(name, case, root=ROOT):
    harness, sources, unwind, _, _, cases = PROOFS[name]
    return ["--64", "-DCVM_PORTABLE_CARRY", f"-I{root}/include", f"-I{root}/src", f"{root}/formal/source/{harness}",
            *(f"{root}/src/{s}.c" for s in sources), "--function", name, "--unwind", str(unwind), "--unwindset", "cleared.0:5", *CHECKS,
            # It takes most of the time of `laid`, which adds up lengths and follows no new pointer.
            *([] if name == "laid" else ["--pointer-overflow-check"]),
            *cases[case], "--slice-formula", "--drop-unused-functions", "--sat-solver", "cadical", "--verbosity", "6"]


def prove(name, case):
    verify(f"reuse {name}, {case}", PROOFS[name][3], command(name, case))


def cover(name):
    case = list(PROOFS[name][5])[-1]
    reach(f"reuse {name}, {case}", PROOFS[name][4], [x for x in command(name, case) if x not in [*CHECKS, "--pointer-overflow-check"]])


def reject(what):
    name, case, edits = FAULTS[what]
    plant(what, edits, [PROOFS[name][0]], lambda root: command(name, case, root), next(iter(PROOFS[name][3])) + ".assertion.")


if __name__ == "__main__":
    everything("reuse", [(prove, name, case) for name in PROOFS for case in PROOFS[name][5]] +
               [(cover, name) for name in PROOFS] + [(reject, what) for what in FAULTS])
