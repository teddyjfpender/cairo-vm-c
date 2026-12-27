"""Full C entry-point execution from raw calldata. No witness preloading."""
import argparse
import ctypes as c
import json
from pathlib import Path
import statistics
import time

from frames import Frame, workloads, cell, checked, check, vm, attach, DEBIT, GAS, BUILTINS
import casm

Word, Ptr, Felt, Addr, Value = vm.Word, vm.Ptr, vm.Felt, vm.Addr, vm.Value


class Slot(c.Structure):
    _fields_ = [('key', Felt), ('value', Felt)]


class Span(c.Structure):
    _fields_ = [('begin', Addr), ('end', Addr)]


class Event(c.Structure):
    _fields_ = [('keys', Span), ('data', Span)]


class Seed(c.Structure):
    _fields_ = [('at', Addr), ('value', Value)]


class Spec(c.Structure):
    _fields_ = [('state', c.POINTER(Slot)), ('state_count', Word),
                ('writes', c.POINTER(Slot)), ('write_capacity', Word), ('write_count', Word),
                ('events', c.POINTER(Event)), ('event_capacity', Word), ('event_count', Word),
                ('caller', Felt), ('contract', Felt), ('selector', Felt),
                ('info_cost', Word), ('read_cost', Word), ('write_cost', Word), ('emit_cost', Word),
                ('system', Addr), ('stop', Addr), ('next_segment', Word), ('builtin_count', Word),
                ('initial', vm.Regs), ('seeds', c.POINTER(Seed)), ('seed_count', Word),
                ('gas_left', Word), ('result', Span), ('calls', Word)]


def frame_types(f):
    f.argtypes = [Ptr, c.POINTER(Spec), Ptr, Word, c.POINTER(vm.Regs), c.POINTER(Word), c.c_int]
    f.restype = c.c_int
    return f


def run_frame(*args):
    """cvm_frame of frame.c, which is not in the library: make build/frame.so."""
    global run_frame
    run_frame = frame_types(c.CDLL(str(vm.ROOT/'build/frame.so')).cvm_frame)
    return run_frame(*args)


new_table = vm.bind('pedersen_table_new', Ptr)
free_table = vm.bind('pedersen_table_free', None, Ptr)
cache_new = vm.bind('cache_new', Ptr, Word)
cache_free = vm.bind('cache_free', None, Ptr)
cache_clear = vm.bind('cache_clear', None, Ptr)
cache_stats = vm.bind('cache_stats', None, Ptr, c.POINTER(Word), c.POINTER(Word))
use_cache = vm.bind('use_cache', None, Ptr, Ptr)
use_table = vm.bind('use_table', None, Ptr, Ptr)
curve_new = vm.bind('curve_table_new', Ptr)
curve_free = vm.bind('curve_table_free', None, Ptr)
bases_new = vm.bind('bases_new', Ptr, Word)
bases_free = vm.bind('bases_free', None, Ptr)
bases_stats = vm.bind('bases_stats', None, Ptr, c.POINTER(Word), c.POINTER(Word))


class Native:
    def __init__(self, contract, call, storage, frame, table):
        self.p = self.v = self.h = self.cache = None
        # Allocate from the class ABI alone. No trace, writes or expected results
        # are used to generate these inputs.
        initial = frame.initial
        slots = (Slot * len(storage))(*(Slot(Felt.parse(str(k)), Felt.parse(str(val)))
                                       for k, val in sorted(storage.items())))
        seeds = [Seed(Addr(0, len(frame.words)), Value.parse(cell(frame.cost)))]
        for seg, cells in enumerate(initial, 1):
            for off, value in enumerate(cells):
                if value:
                    seeds.append(Seed(Addr(seg, off), Value.parse(value)))
        ap = len(initial[0])
        info = [Felt.parse(str(int(call[k], 16))) for k in ('caller_address', 'contract_address', 'entry_point_selector')]
        self.spec = Spec(slots, len(slots), (Slot * 256)(), 256, 0, (Event * 64)(), 64, 0,
                         *info, DEBIT['GetExecutionInfo'], DEBIT['StorageRead'], DEBIT['StorageWrite'],
                         DEBIT['EmitEvent'], Addr(3 + len(frame.builtins), 0), Addr(*frame.stop),
                         len(initial)+1, len(frame.builtins), vm.Regs(Addr(0, frame.pc), ap, ap),
                         (Seed * len(seeds))(*seeds), len(seeds))
        code = (Felt * len(frame.words))(*(Felt.parse(str(x)) for x in frame.words))
        caps = [len(code)+1, 65536] + [2048] * 64
        try:
            self.p = vm.program(code, len(code))
            check(self.p, 'program')
            self.h = casm.compile_hints(self.p, contract['hints'], defer_unknown=True)
            self.v = vm.new(self.p, (Word * len(caps))(*caps), len(caps), 0)
            check(self.v, 'allocation')
            vm.require_v4(self.v, True)
            use_table(self.v, table)
            for i, kind in enumerate(frame.builtins):
                checked(attach(self.v, 2+i, BUILTINS[kind][0]))
        except BaseException:
            self.close()
            raise
        self.done = Word()

    def enable_cache(self, size=1024):
        cache = cache_new(size)
        check(cache, 'invalid cache capacity or allocation failure')
        use_cache(self.v, cache)
        cache_free(self.cache)
        self.cache = cache

    def clear_cache(self):
        check(self.cache, 'cache disabled')
        cache_clear(self.cache)

    def cache_stats(self):
        check(self.cache, 'cache disabled')
        hits, misses = Word(), Word()
        cache_stats(self.cache, hits, misses)
        return hits.value, misses.value

    def close(self):
        vm.free(self.v)
        cache_free(self.cache)
        casm.release(self.h)
        vm.release(self.p)
        self.v = self.h = self.p = None

    def run(self, fast=True, trace=False, budget=32768):
        self.trace = (vm.Regs * budget)() if trace else None
        rc = run_frame(self.v, self.spec, self.h, budget, self.trace, self.done, fast)
        if rc:
            raise ValueError((vm.error(rc), self.done.value, vm.regs(self.v).row()))
        return self.done.value

    def verify(self, frame):
        def span(s):
            return [int(vm.read(self.v, Addr(s.begin.seg, i)).v.f)
                    for i in range(s.begin.off, s.end.off)]

        f = self.spec
        check(self.done.value == frame.steps, 'step count')
        check(vm.regs(self.v).row() == frame.rows[-1], 'stop state')
        if self.trace is not None:
            check([self.trace[i].row() for i in range(frame.steps)] == frame.rows[:-1], 'registers')
        for seg, cells in enumerate(frame.data, 1):
            check(len(cells) == vm.size(self.v, seg), ('segment size', seg))
            for i, x in enumerate(cells):
                check(x == vm.read(self.v, Addr(seg, i)).export(), ('memory', seg, i))
        check(all(not vm.size(self.v, s) for s in range(1 + len(frame.data), 66)), 'extra data')
        check(f.gas_left == GAS - frame.gas_spent and f.calls == len(frame.journal), 'gas or calls')
        check(span(f.result) == list(map(lambda x: int(x, 16), frame.call['result'])), 'result')
        events = [(span(f.events[i].keys), span(f.events[i].data)) for i in range(f.event_count)]
        check(events == frame.events, 'events')
        writes = [(int(f.writes[i].key), int(f.writes[i].value)) for i in range(f.write_count)]
        check(writes == [(j['request'][3], j['request'][4]) for j in frame.journal
                         if j['name'] == 'StorageWrite'], 'ordered storage writes')
        check(dict(writes) == frame.writes, 'storage diff')

    def test(self, frame):
        for fast in (False, True):
            self.run(fast, True)
            self.verify(frame)
            rc = run_frame(self.v, self.spec, self.h, frame.steps-1, None, self.done, fast)
            check(vm.error(rc) == b'resource_limit' and self.done.value == frame.steps-1,
                  'one step short must reject')
            check(not (self.spec.write_count or self.spec.event_count), 'failed frame leaked effects')
            self.run(fast)
            self.verify(frame)


def measure(native, samples, repeats, fast=True, cold=False):
    wall, cpu = [], []
    for _ in range(samples):
        start = time.perf_counter_ns()
        began = time.process_time_ns()
        for _ in range(repeats):
            if cold:
                native.clear_cache()
            native.run(fast)
        cpu.append((time.process_time_ns()-began)/repeats)
        wall.append((time.perf_counter_ns()-start)/repeats)
    return {'wall_ns': wall, 'process_ns': cpu}


def main():
    p = argparse.ArgumentParser()
    p.add_argument('fixtures', type=Path)
    p.add_argument('--samples', type=int, default=0)
    p.add_argument('--repeats', type=int, default=20)
    p.add_argument('--json', type=Path)
    args = p.parse_args()
    results = {}
    table = new_table()
    check(table, 'pedersen table')
    try:
        for name, contract, call, storage, _ in workloads(args.fixtures):
            frame = Frame(contract, call, storage)
            native = Native(contract, call, storage, frame, table)
            try:
                native.run()
                frame.run()
                native.test(frame)
                print(name, frame.steps, 'steps', len(frame.journal), 'calls, checks passed', flush=True)
                if args.samples:
                    results[name] = measure(native, args.samples, args.repeats)
                    print('median microseconds', {k: round(statistics.median(v)/1000, 2)
                                                  for k, v in results[name].items()}, flush=True)
                native.enable_cache()
                native.test(frame)
                hits, misses = native.cache_stats()
                check(hits and misses, 'missing Pedersen hits or misses')
                native.clear_cache()
                check(native.cache_stats() == (0, 0), 'cache did not reset')
            finally:
                native.close()
    finally:
        free_table(table)
    if args.json:
        args.json.write_text(json.dumps(results, indent=2) + '\n')


if __name__ == '__main__':
    main()
