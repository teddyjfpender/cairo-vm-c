"""Steps that run together against single steps, see grouped.c. Then plant faults."""
from verify_c import ROOT, everything, plant, reach, verify

CHECKS = ["--bounds-check", "--pointer-check", "--signed-overflow-check", "--unwinding-assertions"]
SOURCES = ["src/plan.c", "src/decode.c", "src/store.c", "formal/source/sums.c"]
# The program, its registers, how many situations the proof has to reach, and the ways to run it.
# An append is only joined with what follows if the frame lies below AP. With AP at 3 a call has
# room for one of its two cells.
WAYS = ["plain", "rows", "marks"]
PROGRAMS = {
    "call and return": (3, WAYS, ["-DPROGRAM=0", "-DAP=2"]),
    "call without room": (1, ["marks"], ["-DPROGRAM=0", "-DAP=3", "-DNO_ROOM"]),
    "adjustment and jump": (3, WAYS, ["-DPROGRAM=1", "-DAP=3"]),
    "append, adjustment and jump": (2, WAYS, ["-DPROGRAM=2", "-DAP=2", "-DFP=2", "-DUSED=2"]),
    "append and jump that raises AP": (2, WAYS, ["-DPROGRAM=3", "-DAP=2", "-DFP=1", "-DUSED=2", "-DHELD=5"]),
    "returns": (2, ["rows", "marks"], ["-DPROGRAM=4", "-DAP=4", "-DFP=4", "-DUSED=4"])}
CASES = {f"{program}, {way}": [*setting, f"-DWAY={WAYS.index(way)}"]
         for program, (_, ways, setting) in PROGRAMS.items() for way in ways}
# What none of these programs does ends after one turn, which the unwinding assertions check:
# hints, longer appends, copies and loads.
ONCE = "run_class.0:1,run_class.1:1,run_class.2:1,indirect_run.0:1,group_rows.0:1,cvm_append.0:1,cvm_progression.0:1,mark_interval.0:1,cvm_cells_before.0:3"
COUNTS = {"plain": 10, "rows": 12, "marks": 12}
LOOP = "src/class_loop.h"
FAULTS = {
    "a short call steps past its target stop": ("call and return, plain", [
        (LOOP, "n+1 < budget && z->argument != halt", "n+1 < budget")]),
    "a short call steps past the budget": ("call and return, rows", [
        (LOOP, "n+1 < budget && z->argument != halt", "z->argument != halt")]),
    "a short call forgets its frame": ("call and return, marks", [
        (LOOP, "    if (marks) marks[ap] = marks[ap+1] = 1;\n    if (!both)", "    if (marks) marks[ap] = 1;\n    if (!both)")]),
    "a return after a return runs over the stop": ("returns, rows", [
        (LOOP, "v->r.pc.off < p->count && v->r.pc.off != halt &&", "v->r.pc.off < p->count &&")]),
    "a paired adjustment runs without its frame": ("adjustment and jump, plain", [
        (LOOP, "            if (ap < s->used || ap >= s->cap || !cvm_frame_ready(s,fp)) goto equation;\ntested:",
         "            if (ap < s->used || ap >= s->cap) goto equation;\ntested:")]),
    "a paired adjustment runs over the branch stop": ("adjustment and jump, plain", [
        (LOOP, "if (n+1 < budget && pc != halt) {", "if (n+1 < budget) {")]),
    "a paired adjustment runs over the budget": ("adjustment and jump, rows", [
        (LOOP, "if (n+1 < budget && pc != halt) {", "if (pc != halt) {")]),
    "a jump behind an append forgets the dummy cell": ("append and jump that raises AP, marks", [
        (LOOP, "                    marks[fp-1] = 1;\n                    ++omit;\n                }\n                continue;\n            }\n            if (op == OP_TEST)",
         "                    ++omit;\n                }\n                continue;\n            }\n            if (op == OP_TEST)")]),
}


def command(case, root=ROOT):
    return ["--64", "-DCVM_PORTABLE_CARRY", f"-I{root}/include", f"-I{root}/src", f"{root}/formal/source/grouped.c",
            *(f"{root}/{s}" for s in [*SOURCES, "src/touch.c" if case.endswith("plain") else "src/cpu.c"]), "--function", "grouped", "--object-bits", "10", "--unwind", "7", "--unwindset", ONCE, *CHECKS, *CASES[case],
            "--slice-formula", "--drop-unused-functions", "--verbosity", "6"]


def prove(case):
    way = case.split(", ")[-1]
    # The loop of a class calls cvm_class_hint. Only cpu.c has another loop, which calls cvm_hint_run.
    hints = {"cvm_class_hint": 1, **({"cvm_hint_run": 1} if way == "plain" else {})}
    verify(f"grouped {case}", {"grouped": COUNTS[way], **hints, "cvm_blake_step": 1, "felt_mul": 1, "felt_div": 1}, command(case))


def cover(program):
    goals, ways, _ = PROGRAMS[program]
    case = f"{program}, {ways[-1]}"
    reach(f"grouped {case}", goals, [x for x in command(case) if x not in CHECKS])


def reject(what):
    case, edits = FAULTS[what]
    plant(what, edits, ["grouped.c", "sums.c"], lambda root: command(case, root), "grouped.assertion.")


if __name__ == "__main__":
    everything("grouped", [(prove, case) for case in CASES] +
               [(cover, program) for program in PROGRAMS] + [(reject, what) for what in FAULTS])
