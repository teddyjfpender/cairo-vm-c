"""What a worker takes from one class to the next, and the table of hints of a class: prove
machine.c and width.c, show that their situations occur, and plant faults."""
from verify_c import ROOT, everything, plant, reach, verify

CHECKS = ["--bounds-check", "--pointer-check", "--signed-overflow-check", "--unwinding-assertions"]
# Up to four hints are allowed here, and five are refused. The last case shows the cover points.
FEW = {f"{n} hints": ["-DCVM_HINTS_MOST=4", f"-DHINTS={n}"] for n in (5, 0, 1, 2, 3, 4)}
FILLED = {case: flags for case, flags in FEW.items() if case != "5 hints"}
# Each number of builtins that a class can take, after each other one and in a new machine.
# The class before is longer or shorter by turns.
LAID = {f"{now} builtins, a {'longer' if last > words else 'shorter'} class before":
            [f"-DNOW={now}", f"-DBEFORE_WORDS={last}", f"-DNOW_WORDS={words}"]
        for now in range(10) for last, words in [((1024, 4096), (4096, 1024))[now % 2]]}
# A table for three words: the loops over them, and the one over the bits of a distance.
LOOPS = "cleared.0:5,prepare_calculation.0:5,prepare_runs.0:5,prepare_runs.1:8,prepare_runs.2:5"
MEMORY = ["temporary", "dict", "touch"]
# The proof: harness, sources, unwinding, assertions in each function, cover points, cases.
PROOFS = {
    "laid": ("machine.c", [], 18, {"follow": 7}, 2, LAID),
    "wiped": ("machine.c", MEMORY, 18, {"wiped": 6, "cleared": 1}, 2, {"any state": []}),
    "unmarked": ("machine.c", MEMORY, 18, {"unmarked": 3}, 1, {"any marks": []}),
    "exact": ("width.c", [], 2, {"exact": 2}, 1, {"the real limit": []}),
    "room": ("width.c", [], 8, {"room": 5, "calloc": 2, "malloc": 2}, 1, FEW),
    "intervals": ("width.c", ["felt"], 8, {"intervals": 7}, 2, FILLED),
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
    "one hint too many is accepted": ("room", "5 hints", [
        ("src/hints.c", "n > CVM_HINTS_MOST ||", "n > CVM_HINTS_MOST+1 ||")]),
    "the tags of the hints begin one early": ("room", "4 hints", [
        ("src/hints.c", "h->direct = h->ops + p->count+1;", "h->direct = h->ops + p->count;")]),
    "an index too far": ("intervals", "4 hints", [
        ("src/hints.c", "while (j < n && rows[j].pc < i) ++j;", "while (j < n && rows[j].pc <= i) ++j;")]),
    "a call runs over the hint of its target": ("intervals", "2 hints", [
        ("src/hints.c", "(!has_hints || h->bounds[z->argument] == h->bounds[z->argument+1])", "1")]),
    "a limit that four bytes cannot hold": ("exact", "the real limit", [
        ("src/internal.h", "#define CVM_HINTS_MOST UINT_MAX", "#define CVM_HINTS_MOST (UINT_MAX+1UL)")]),
}


def command(name, case, root=ROOT):
    harness, sources, unwind, _, _, cases = PROOFS[name]
    return ["--64", "-DCVM_PORTABLE_CARRY", f"-I{root}/include", f"-I{root}/src", f"{root}/formal/source/{harness}",
            *(f"{root}/src/{s}.c" for s in sources), "--function", name, "--unwind", str(unwind), "--unwindset", LOOPS, *CHECKS,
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
