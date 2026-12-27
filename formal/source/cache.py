"""Prove that no remembered result is taken for that of another input, see cache.c. Then
plant faults that the proofs must reject."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shutil
from tempfile import TemporaryDirectory
from verify_c import reach, run, verify

ROOT = Path(__file__).resolve().parents[2]
CHECKS = ["--bounds-check", "--pointer-check", "--signed-overflow-check", "--pointer-overflow-check",
          "--unwinding-assertions"]
# Three calls with two places and no halves take the solver over ten minutes, two take seconds.
PAIRS = {f"{places} places, {calls} calls{', with halves' * halves}": [
             f"-DPLACES={places}", f"-DHALVES={halves}", f"-DCALLS={calls}", "-DFIRST=CVM_PEDERSEN", "-DSECOND=CVM_PEDERSEN",
             "--sat-solver", "cadical"]
         for places, halves, calls in ((1, 0, 3), (1, 1, 3), (2, 0, 2), (2, 1, 3))}
ROWS = {f"{a} and {b}": [f"-DFIRST=CVM_{a}", f"-DSECOND=CVM_{b}", "-DPLACES=1", "-DHALVES=0", "-DCALLS=2"]
        for a, b in (("PEDERSEN", "PEDERSEN"), ("EC_OP", "EC_OP"), ("POSEIDON", "POSEIDON"), ("EC_OP", "POSEIDON"),
                     ("POSEIDON", "EC_OP"))}
STATES = {f"{places} places, {calls} calls": [f"-DPLACES={places}", "-DHALVES=0", f"-DCALLS={calls}", "-DREFUSE",
                                              "-DFIRST=CVM_POSEIDON", "-DSECOND=CVM_POSEIDON", "--sat-solver", "cadical"]
          for places, calls in ((1, 3), (2, 2))}
CASES = {"pairs": PAIRS, "rows": ROWS, "states": STATES}
COUNTS = {"pairs": {"pairs": 3}, "rows": {"rows": 2, "differ": 1, "copied": 1}, "states": {"states": 3}}
FAULTS = {
    "a hit by the slot's number alone": ("pairs", "2 places, 2 calls", [
        ("src/cache.c", "!memcmp(e->pair,in,sizeof e->pair)", "e->pair[0].limb[0] == k"),
        ("src/cache.c", "    memcpy(e->pair,in,sizeof e->pair);\n", "    e->pair[0].limb[0] = k;\n")]),
    "a hit by the left half": ("pairs", "1 places, 3 calls", [("src/cache.c", "sizeof e->pair)) {", "sizeof *e->pair)) {")]),
    "halves without their side": ("pairs", "1 places, 3 calls, with halves", [("src/cache.c", "cache->parts + side*(mask+1)", "cache->parts")]),
    "a half by one word": ("pairs", "1 places, 3 calls, with halves", [
        ("src/cache.c", "!memcmp(&p->key,x,sizeof *x)", "p->key.limb[0] == x->limb[0]")]),
    "a row by the left half": ("rows", "PEDERSEN and PEDERSEN", [
        ("src/builtin.c", "!memcmp(pair->input,in,sizeof pair->input)", "!memcmp(pair->input,in,sizeof *pair->input)")]),
    "a row without its last input": ("rows", "EC_OP and EC_OP", [
        ("src/builtin.c", "l.inputs*sizeof(Felt))) {", "(l.inputs-1)*sizeof(Felt))) {")]),
    "a row of another builtin": ("rows", "EC_OP and POSEIDON", [
        ("src/builtin.c", "v->results->kind[slot] == s->builtin &&", "v->results->kind[slot] &&")]),
    "a permutation by two of its inputs": ("states", "1 places, 3 calls", [
        ("src/cache.c", "!memcmp(in,p->input,sizeof p->input)", "!memcmp(in,p->input,2*sizeof *p->input)")]),
    "a permutation that nobody wrote": ("states", "1 places, 3 calls", [
        ("src/cache.c", "cache->perm_tags[i] == cache->generation &&", "")]),
}


def command(name, flags, root=ROOT):
    return ["--64", "-DCVM_PORTABLE_CARRY", f"-I{root}/include", f"-I{root}/src", f"{root}/formal/source/cache.c",
            "--function", name, "--unwind", "22", *CHECKS, *flags, "--slice-formula", "--drop-unused-functions",
            "--verbosity", "6"]


def prove(name, case):
    verify(f"cache {name}, {case}", COUNTS[name], command(name, CASES[name][case]))


def cover():
    reach("cache pairs", 2, [x for x in command("pairs", PAIRS["2 places, 3 calls, with halves"]) if x not in CHECKS])
    reach("cache states", 2, [x for x in command("states", STATES["2 places, 2 calls"]) if x not in CHECKS])


def plant(what):
    name, case, edits = FAULTS[what]
    with TemporaryDirectory() as directory:
        here = Path(directory)
        for part in ("include", "src"):
            shutil.copytree(ROOT/part, here/part)
        (here/"formal/source").mkdir(parents=True)
        shutil.copy(ROOT/"formal/source/cache.c", here/"formal/source")
        for file, old, new in edits:
            text = (here/file).read_text()
            if text.count(old) != 1:
                raise SystemExit(f"{file} has changed, plant again: {what}")
            (here/file).write_text(text.replace(old, new))
        code, rows = run(what, command(name, CASES[name][case], here))
    failed = [p["property"] for row in rows for p in row.get("result", []) if p["status"] == "FAILURE"]
    if code != 10 or not any(x.startswith(name + ".assertion.") for x in failed):
        raise SystemExit(f"cache {name}: not rejected, CBMC exit {code}: {what}")
    print(f"rejected: {what}", flush=True)


def main():
    problems = []
    with ThreadPoolExecutor(int(os.environ.get("SOURCE_JOBS", "1"))) as pool:
        tasks = [pool.submit(prove, name, case) for name, cases in CASES.items() for case in cases]
        tasks += [pool.submit(cover), *(pool.submit(plant, what) for what in FAULTS)]
        for task in tasks:
            try:
                task.result()
            except SystemExit as problem:
                print(problem, flush=True)
                problems.append(problem)
    if problems:
        raise SystemExit(f"cache: {len(problems)} problems")


if __name__ == "__main__":
    main()
