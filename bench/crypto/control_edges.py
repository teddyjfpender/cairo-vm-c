"""Differential checks at the end of an append prefix and a call or JNZ."""
import itertools
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import casm
import vm

RESET = vm.bind('reset', None, vm.Ptr)
IMM = 0x480680017fff8000
COPY = 0x48127fff7fff8000
CALL = 0x1104800180018000
RET = 0x208b7fff7fff7ffe
TRAP = {'GetNextDictKey': {'next_key': {'register': 'AP', 'offset': 0}}}


def compare(words, stack, capacity, hints, strict):
    code = (vm.Felt * len(words))(*(vm.Felt.parse(str(w)) for w in words))
    program = vm.program(code, len(code))
    machine = vm.new(program, (vm.Word * 3)(len(code), capacity, 1), 3, 0)
    if not program or not machine:
        raise MemoryError()
    table = casm.compile_hints(program, hints)

    def run(fast, budget, stop):
        RESET(machine)
        vm.require_v4(machine, strict)
        vm.load([stack], machine)
        vm.start(machine, vm.Regs(vm.Addr(), len(stack), 2))
        host = casm.Host(2)
        done = vm.Word()
        rc = casm.run(machine, table, host, budget, stop, None, done, fast)
        cells = [vm.read(machine, vm.Addr(1, i)).export() for i in range(vm.size(machine, 1))]
        return rc, done.value, vm.regs(machine).row(), cells, host.next_segment

    try:
        end = len(code)+2
        cases = ([(budget, None) for budget in range(end)] +
                 [(end, vm.Addr(0, i)) for i in range(end)] + [(end, vm.Addr(1, 2))])
        for budget, stop in cases:
            plain = run(False, budget, stop)
            fast = run(True, budget, stop)
            if fast != plain:
                raise AssertionError((words, stack, capacity, hints, strict, budget, stop, fast, plain))
        return len(cases)
    finally:
        casm.release(table)
        vm.free(machine)
        vm.release(program)


def programs():
    # Direct calls into a return, a self-call, a stop outside the image,
    # and a call into the next word. Budget bounds all loops.
    for delta in (0, 1, 2, 4, 12):
        yield [CALL, delta, IMM, 7, RET]
    for fp, inc, offset in itertools.product((0, 1), (0, 1), (-1, -2, -9, 0, 1)):
        flags = 0x206 | fp | (inc << 11)
        yield [flags << 48 | 0x80017fff << 16 | (offset + 32768), 4, IMM, 7, COPY]


def main():
    count = 0
    for prefix, suffix, condition in itertools.product(
            ([COPY], [IMM, 0], [COPY, IMM, 1]), programs(),
            ({'felt': '0'}, {'felt': str(1 << 192)}, {'ptr': [1, 0]})):
        words = prefix + suffix
        pc = len(prefix)
        for index, cap in enumerate((3, 4, 5, 6, 7, 32)):
            for traps in ([], [(pc, [TRAP])], [(pc+1, [TRAP])]):
                count += compare(words, [condition, condition, condition], cap, traps, index % 2)
    print(f"{count} control boundaries matched single steps")


if __name__ == "__main__":
    main()
