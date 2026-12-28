"""Prove that no remembered result is taken for that of another input, see cache.c. Then
plant faults that the proofs must reject."""
from verify_c import ROOT, everything, plant, reach, verify

CHECKS = ["--bounds-check", "--pointer-check", "--signed-overflow-check", "--pointer-overflow-check",
          "--unwinding-assertions"]
PAIRS = {f"{places} places, 3 calls{', with halves' * halves}": [
             f"-DPLACES={places}", f"-DHALVES={halves}", "-DCALLS=3", "-DFIRST=CVM_PEDERSEN", "-DSECOND=CVM_PEDERSEN",
             "--sat-solver", "cadical"]
         for places in (1, 2) for halves in (0, 1)}
ROWS = {f"{a} and {b}": [f"-DFIRST=CVM_{a}", f"-DSECOND=CVM_{b}", "-DPLACES=1", "-DHALVES=0", "-DCALLS=2"]
        for a, b in (("PEDERSEN", "PEDERSEN"), ("EC_OP", "EC_OP"), ("POSEIDON", "POSEIDON"), ("EC_OP", "POSEIDON"),
                     ("POSEIDON", "EC_OP"))}
STATES = {f"{places} places, 3 calls": [f"-DPLACES={places}", "-DHALVES=0", "-DCALLS=3", "-DREFUSE",
                                          "-DFIRST=CVM_POSEIDON", "-DSECOND=CVM_POSEIDON", "--sat-solver", "cadical"]
          for places in (1, 2)}
ANY = ("-DREFUSE", "-DFIRST=CVM_POSEIDON", "-DSECOND=CVM_POSEIDON")


# One call from any cache that keeps the rule, so for any number of calls. 8 places are
# one whole set of permutations and all the places that a pair is looked for in.
def kept(places, *flags):
    return [f"-DPLACES={places}", "-DHALVES=0", "-DCALLS=1", *flags, "--sat-solver", "cadical"]


CASES = {
    "pairs": PAIRS, "rows": ROWS, "states": STATES,
    "kept_states": {f"{n} places, the cursor at {c}": kept(n, *ANY, f"-DSLOT={n-min(n, 8)}", f"-DTAKEN={c}")
                    for n in (1, 8) for c in range(n)},
    "kept_pairs": {f"{n} places, {k} of them taken from {slot} on":
                       kept(n, *ANY, f"-DPROBES={n}", f"-DSLOT={slot}", f"-DTAKEN={k}")
                   for n in (1, 8) for slot in range(n) for k in range(n + 1)},
    "kept_halves": {f"{n} places, side {side}, {k} of them taken from {slot} on":
                        kept(1, *ANY, f"-DPARTS={n}", f"-DPROBES={n}", f"-DSIDE={side}", f"-DSLOT={slot}", f"-DTAKEN={k}")
                    for n in (1, 4) for side in (0, 1) for slot in range(n) for k in range(n + 1)},
    "kept_joined": {f"1 place, {k} taken": kept(1, *ANY, "-DSLOT=0", f"-DTAKEN={k}") for k in (0, 1)},
    "kept_roots": {f"place {slot} of 64": kept(1, *ANY, f"-DSLOT={slot}", "-DTAKEN=0") for slot in range(64)},
    "emptied": {"8 places, any generation": kept(8, *ANY)},
    "kept_rows": {f"{kind}, row {row} after any others":
                      kept(1, f"-DFIRST=CVM_{kind}", f"-DSECOND=CVM_{kind}", f"-DROW={row}")
                  for kind in ("PEDERSEN", "POSEIDON", "EC_OP") for row in (0, 1)},
}
COUNTS = {"pairs": {"pairs": 3}, "rows": {"rows": 2, "differ": 1, "copied": 1}, "states": {"states": 3},
          "kept_states": {"kept_states": 3}, "kept_pairs": {"kept_pair": 4}, "kept_halves": {"kept_halves": 2},
          "kept_joined": {"kept_pair": 4}, "kept_roots": {"kept_roots": 3},
          "emptied": {"emptied": 6}, "kept_rows": {"kept_rows": 3, "differ": 1, "copied": 1}}
COVERS = {"pairs": 2, "states": 2, "kept_states": 3, "kept_pairs": 3, "kept_halves": 2, "kept_joined": 3,
          "kept_roots": 3, "emptied": 2, "kept_rows": 2}
FAULTS = {
    "a hit by the slot's number alone": ("pairs", "2 places, 3 calls", [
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
    "a permutation by two of its inputs, in a full set": ("kept_states", "8 places, the cursor at 3", [
        ("src/cache.c", "!memcmp(in,p->input,sizeof p->input)", "!memcmp(in,p->input,2*sizeof *p->input)")]),
    "a permutation under an old tag": ("kept_states", "8 places, the cursor at 3", [
        ("src/cache.c", "cache->perm_tags[i] == cache->generation &&", "cache->perm_tags[i] &&")]),
    "a pair under an old tag": ("kept_pairs", "8 places, 4 of them taken from 5 on", [
        ("src/cache.c", "if (e->generation != cache->generation) {", "if (!e->generation) {")]),
    "a half that is kept under the other side": ("kept_halves", "4 places, side 1, 2 of them taken from 3 on", [
        ("src/cache.c", "tags = cache->part_tags + side*(mask+1)", "tags = cache->part_tags + !side*(mask+1)")]),
    "a root by one word": ("kept_roots", "place 5 of 64", [
        ("src/cache.c", "!memcmp(&entry->input,in,sizeof *in)", "entry->input.limb[0] == in->limb[0]")]),
    "a refused root is kept": ("kept_roots", "place 5 of 64", [
        ("src/cache.c", "if (!cvm_field_sqrt_fast(&y,in,table)) return 0;", "(void)cvm_field_sqrt_fast(&y,in,table);")]),
    "permutations that outlive a wrapped generation": ("emptied", "8 places, any generation", [
        ("src/cache.c", "        memset(cache->perm_tags,0,(cache->perm_mask+1)*sizeof(CvmWord));\n", "")]),
    "a clear that changes nothing": ("emptied", "8 places, any generation", [
        ("src/cache.c", "if (!++cache->generation) {", "if (!cache->generation) {")]),
    "a row of any builtin before": ("kept_rows", "EC_OP, row 1 after any others", [
        ("src/builtin.c", "v->results->kind[slot] == s->builtin &&", "v->results->kind[slot] &&")]),
    "a pair that nobody computed": ("kept_rows", "PEDERSEN, row 1 after any others", [
        ("src/builtin.c", "(v->pairs->valid & bit) &&", "")]),
}


def command(name, case, root=ROOT):
    return ["--64", "-DCVM_PORTABLE_CARRY", f"-I{root}/include", f"-I{root}/src", f"{root}/formal/source/cache.c",
            "--function", name, "--object-bits", "10", "--unwind", "66" if name in ("emptied", "kept_roots") else "22", *CHECKS,
            *CASES[name][case], "--slice-formula", "--drop-unused-functions", "--verbosity", "6"]


def prove(name, case):
    verify(f"cache {name}, {case}", COUNTS[name], command(name, case))


def cover(name):
    case = "8 places, the cursor at 3" if name == "kept_states" else list(CASES[name])[-1]
    reach(f"cache {name}, {case}", COVERS[name], [x for x in command(name, case) if x not in CHECKS])


def reject(what):
    name, case, edits = FAULTS[what]
    plant(what, edits, ["cache.c"], lambda root: command(name, case, root), next(iter(COUNTS[name])) + ".assertion.")


if __name__ == "__main__":
    everything("cache", [(prove, name, case) for name, cases in CASES.items() for case in cases] +
               [(cover, name) for name in COVERS] + [(reject, what) for what in FAULTS])
