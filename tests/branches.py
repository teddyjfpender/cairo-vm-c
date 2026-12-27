"""Independent live CASM expectations at copy, JNZ, hint and stop boundaries."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import casm
import vm


def felt(n):
    return {'felt': str(n)}


def branch(fp, dst, inc):
    # JNZ, [fp-1] dummy, immediate +1, no result flag.
    flags = 0x206 | int(fp) | (int(inc) << 11)
    return flags << 48 | 0x80017fff << 16 | (dst + 32768)


AP_COPY = 0x48127fff7fff8000
FP_COPY = 0x480a7ffe7fff8000
IMM = 0x480680017fff8000
hole = None
# Fails when it is reached: there is no dictionary.
trap = {'GetNextDictKey': {'next_key': {'register': 'AP', 'offset': 0}}}
alloc = {'AllocSegment': {'dst': {'register': 'AP', 'offset': -5}}}
count = 0


def check(words, stack, hints, steps, stop, expected):
    global count
    code = (vm.Felt * len(words))(*(vm.Felt.parse(str(w)) for w in words))
    program = vm.program(code, len(words))
    machine = vm.new(program, (vm.Word * 4)(len(words), 48, 1, 1), 4, 0)
    if not program or not machine:
        raise MemoryError()
    table = casm.compile_hints(program, hints)
    try:
        vm.require_v4(machine, True)
        vm.load([stack], machine)
        vm.start(machine, vm.Regs(vm.Addr(), 3, 2))
        host = casm.Host(2)
        done = vm.Word()
        rc = casm.run(machine, table, host, steps, stop, None, done, True)
        cells = [vm.read(machine, vm.Addr(1, i)).export() for i in range(vm.size(machine, 1))]
        result = vm.error(rc).decode(), done.value, vm.regs(machine).row(), cells, host.next_segment
        if result != expected:
            raise AssertionError((words, stack, hints, steps, result, expected))
        count += 1
    finally:
        casm.release(table)
        vm.free(machine)
        vm.release(program)


# The first three words materialize two values. Neither an immediate PC
# nor a stop in another segment is a barrier. A faulting hint on an
# actual successor must take effect before that instruction, exactly once.
tag, literal = felt(99), felt(42)
for fp in (False, True):
    for inc in (False, True):
        op = branch(fp, -2 if fp else -5, inc)
        words = [AP_COPY, IMM, 42, op, 4, FP_COPY, AP_COPY, IMM, 7]
        poison = [(2, [trap]), (4, [trap])]
        for cond in [felt(0), *(felt(1 << i) for i in (0, 64, 128, 192, 250)),
                     {'ptr': [0, 0]}, {'ptr': [1, 0]}, hole]:
            stack = [cond, felt(11), tag]
            copied = [*stack, tag, literal]
            side = 5 if cond == felt(0) else 7
            before = ('ok', 2, [0, 3, 5, 2], copied, 2)
            check(words, stack, poison, 2, vm.Addr(0, 2), before)
            check(words, stack, [(3, [trap])], 8, vm.Addr(0, 3), before)
            if cond is hole:
                check(words, stack, poison, 3, None, ('missing_cell', *before[1:]))
                # Fill the absent condition through a side-effecting hint.
                # Re-running that hint would allocate a different segment.
                copied[0] = {'ptr': [2, 0]}
                submitted = [(3, [alloc])]
                host_end = 3
            else:
                submitted = poison
                host_end = 2
            after = ('ok', 3, [0, side, 5 + inc, 2], copied, host_end)
            check(words, stack, submitted, 3, vm.Addr(1, 3), after)
            check(words, stack, submitted, 9, vm.Addr(0, side), after)
            check(words, stack, [*submitted, (side, [trap])], 9, None,
                  ('invalid_hint', *after[1:]))
            tail = ([hole] if inc else []) + ([cond, cond] if side == 5 else []) + [felt(7)]
            check(words, stack, submitted, 9, vm.Addr(0, 9),
                  ('ok', 6 if side == 5 else 4, [0, 9, 5 + len(tail), 2],
                   [*copied, *tail], host_end))

# A backward jump re-enters the same copy plan with a new AP. Repeated
# PCs cannot be treated as a signal to stop, even on an exact fuel cut.
stack = [felt(1), felt(11), tag]
words = [AP_COPY, IMM, 42, branch(True, -2, False), vm.P - 3]
for budget in range(25):
    rounds, partial = divmod(budget, 3)
    added = [x for _ in range(rounds) for x in (literal, literal)]
    if added:
        added[0] = tag
    added.extend([literal if rounds else tag, literal][:partial])
    check(words, stack, [(4, [trap])], budget, None,
          ('ok', budget, [0, (0, 1, 3)[partial], 3 + len(added), 2], stack + added, 2))

# Checked index failure must expose the original diagnostic without
# discarding already published cells from the preceding copy plan.
for fp in (False, True):
    for delta, error in ((-32768, 'invalid_address'), (32767, 'missing_cell')):
        words = [AP_COPY, IMM, 42, branch(fp, delta, False), 4]
        check(words, stack, [], 3, None,
              (error, 2, [0, 3, 5, 2], stack + [tag, literal], 2))

print(f'checked {count} copy and JNZ prefixes against independent expectations')
