"""Compare C temporary transfer against a sparse, uncompressed graph walk."""
import random

# Reuse the tools/vm.py bindings and error reporter, not the two-segment model.
from memory import check, finish, reserve, reset, vm

OK, ADDRESS, CONFLICT = 0, 3, 5
PERMANENT = [1, 2, 3]
TEMPORARY = list(range(-1, -9, -1))
SEGMENTS = PERMANENT + TEMPORARY
SEED = 2224
TRIALS = 3000


def transfer(rows, rules):
    """Resolve each path from scratch, including rules with no occupied cells."""
    def resolve(addr):
        segment, offset = addr
        seen = set()
        while segment < 0:
            if segment in seen:
                return None
            seen.add(segment)
            segment, delta = rules[segment]
            offset += delta
        return segment, offset

    if any(resolve((s, 0)) is None for s in rules):
        return ADDRESS, rows
    result = {}
    for addr, value in rows.items():
        key = resolve(addr)
        translated = resolve(value) if isinstance(value, tuple) else value
        if key in result and result[key] != translated:
            return CONFLICT, rows
        result[key] = translated
    return OK, result


def cell(x):
    if isinstance(x, tuple):
        return vm.Value(2, vm.Payload(p=vm.Addr(*x)))
    return vm.Value.parse({'felt': str(x)})


def verify(v, rows, trial):
    for s in SEGMENTS:
        extent = max((i + 1 for seg, i in rows if seg == s), default=0)
        check(vm.size(v, s) == extent, (trial, s, 'extent', extent))
        for i in range(4 if s < 0 else 32):
            got = vm.read(v, vm.Addr(s, i))
            want = cell(rows[s, i]) if (s, i) in rows else vm.Value()
            check(got.kind == want.kind and got.export() == want.export(),
                  (trial, s, i, got.export(), want.export()))


def sweep(v):
    rng = random.Random(SEED)

    def pointer():
        return rng.choice(SEGMENTS), rng.randrange(4)

    counts = {OK: 0, ADDRESS: 0, CONFLICT: 0}
    for trial in range(TRIALS):
        reset(v)
        rows = {}
        for _ in range(rng.randrange(30)):
            addr = pointer()
            if addr not in rows:
                x = rng.choice([0, 1, pointer()])
                check(vm.write(v, vm.Addr(*addr), cell(x)) == OK, (trial, addr, x))
                rows[addr] = x
        # Acyclic paths have at most eight hops of at most two cells each.
        # Even the last initial slot fits the permanent capacity of 32.
        rules = {s: (rng.choice(SEGMENTS), rng.randrange(3)) for s in TEMPORARY}
        expected, final = transfer(rows, rules)
        dst = (vm.Addr * len(rules))(*(vm.Addr(*rules[s]) for s in TEMPORARY))
        rc = finish(v, dst, len(rules))
        check(rc == expected, (trial, rc, expected, rules, rows))
        verify(v, final, trial)
        counts[rc] += 1
    check(all(counts.values()), ('missing outcome', counts))
    print(f'Temporary chains, seed {SEED}: {TRIALS} maps, {counts[OK]} successful, '
          f'{counts[ADDRESS]} cycles, {counts[CONFLICT]} conflicts')


if __name__ == '__main__':
    p = vm.program(vm.Felt(), 1)
    v = vm.new(p, (vm.Word * 4)(1, 32, 32, 32), 4, 0)
    try:
        caps = (vm.Word * len(TEMPORARY))(*([4] * len(TEMPORARY)))
        check(v and reserve(v, caps, len(caps)) == OK, 'allocation failure')
        sweep(v)
    finally:
        vm.free(v)
        vm.release(p)
