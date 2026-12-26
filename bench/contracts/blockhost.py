"""Single-call serial C execution and out-of-clock receipt verification."""
import ctypes as c
from pathlib import Path
import time

import trades as t
from frames import ROOT, check, checked, vm
from routes import TxInfo

FIELDS = ("steps", "calls", "syscalls", "writes", "events")


class Tx(c.Structure):
    _fields_ = [("calls", c.POINTER(t.Call)), ("count", vm.Word), ("context", c.POINTER(t.Context))]


class Counts(c.Structure):
    _fields_ = [(k, vm.Word) for k in FIELDS]


Sink = c.CFUNCTYPE(None, vm.Ptr, vm.Word, c.POINTER(t.Receipt))


def load(name="block.so"):
    f = c.CDLL(str(Path(ROOT)/"build"/name)).route_block
    f.restype = c.c_int
    f.argtypes = [vm.Ptr, c.POINTER(Tx), vm.Word, c.POINTER(Counts), c.POINTER(t.Receipt),
                  c.POINTER(vm.Word), Sink, vm.Ptr]
    return f


def counts(receipt):
    return tuple(len(receipt[k]) if isinstance(receipt[k], list) else receipt[k] for k in FIELDS)


class Block:
    def __init__(self, host, transactions, account):
        self.host = host
        self.count = len(transactions)
        self.items = (Tx * self.count)()
        for i, calls in enumerate(transactions):
            data = t.transaction(calls)
            ctx = c.pointer(t.Context.parse(TxInfo(calls[0][1]))) if account else None
            self.items[i] = Tx(data, len(data), ctx)
        self.stats = (Counts * self.count)()
        self.done = vm.Word()
        self.empty = Sink()
        self.run = load("heap-block.so" if t.count_heap else "block.so")
        self.receipts = []
        self.expected = []
        self.state = {}
        self.cache = None

    def counters(self):
        if not self.host.cache:
            return None
        return (*self.host.stats(), *self.host.components())

    def perform(self, capture=False, *, probe=None, expected_error=None):
        host = self.host
        records = []
        errors = []

        def receive(_, i, ptr):
            try:
                # The callback is synchronous. Copy before the next commit.
                check(i == len(records) and c.addressof(ptr.contents) == c.addressof(host.output),
                      "wrong receipt")
                records.append(host.receipt())
            except BaseException as exc:
                errors.append(exc)

        f = probe or self.run
        callback = Sink(receive) if capture else self.empty
        args = (host.r, self.items, self.count, self.stats, c.byref(host.output),
                c.byref(self.done), callback, None)
        t.rewind(host.r)
        begin = time.perf_counter_ns()
        cpu = time.process_time_ns()
        if host.cache:
            t.cache_clear(host.cache)
        rc = f(*args)
        cpu = time.process_time_ns() - cpu
        wall = time.perf_counter_ns() - begin
        if errors:
            raise errors[0]
        if expected_error is not None:
            check((vm.error(rc), self.done.value) == expected_error, "wrong failed prefix")
            return records
        checked(rc)
        check(self.done.value == self.count, "partial execution")
        if capture:
            check(len(records) == self.count, "missing receipts")
            self.receipts = records
            self.expected = [counts(r) for r in records]
            self.state = {(a, k): v for r in records for a, k, v in r["writes"]}
            self.cache = self.counters()
        check([tuple(getattr(s, key) for key in FIELDS) for s in self.stats] == self.expected,
              "transaction work changed")
        check(self.counters() == self.cache, "unstable batch cache")
        check(host.receipt() == self.receipts[-1], "last receipt differs")
        for (a, k), v in self.state.items():
            check(host.read(a, k) == v, ("wrong final storage", a, k))
        return [wall, cpu]


def host(chain, cached, pairs=1024, parts=512):
    machine = t.Native(chain, cached, cache_entries=pairs)
    try:
        if cached and parts:
            checked(t.cache_components(machine.cache, parts))
        return machine
    except BaseException:
        machine.close()
        raise
