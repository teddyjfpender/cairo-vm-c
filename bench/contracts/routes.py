"""Run local two-hop contract calls using the Cairo C VM and a narrow Python host."""
from collections import Counter, defaultdict
import ctypes as c
from functools import lru_cache
import hashlib
import json
from typing import NamedTuple

from frames import Frame, GAS, PRICES, DEBIT, OUT_OF_GAS, add, attach, BUILTINS, check, checked, hexes, validate, vm
import casm
from native import free_table, new_table, use_table

BUILTINS = dict(BUILTINS, ec_op=(7, 5, 7))
UNIT = 10**18
OWNER, CORE, POSITIONS, ROUTER, NFT = range(0x500000, 0x500005)
NFT_HASH = 0x42F7D0D17BD5F4EFDF91F54584979D01FCA5A12F64493A64DD648B44E81B50C
DIGEST = {
    "Account": "fe2d2fa9f483e982c950b9ebbd5e1cf9b1dab184ae41f6157b05745ab9112181",
    "Core": "16be0a70277caeaf75d48aacc3ca0feb9dd5ad723e4879c0380391a767744412",
    "Positions": "996409a9daffbbd1b4c1513709b04a872bf86740746a507d285f64ec37ca0171",
    "OwnedNFT": "ab3eb169b9e1feae1eb8642770709334ca41da75f9f1bc80882512439a3e6b64",
    "Router": "08318dee748d834dc3038bd79bd502aedd3d0281d80dad813b7f782ecb2b5ee8",
    "ERC20": "f6911aea58ae64a6c4764e88a3b4cb753eb13b294fbb6a0aa2f8128c33c827b8",
}
NAMES = {CORE: "Core", ROUTER: "Router", POSITIONS: "Positions", NFT: "OwnedNFT"}
CALLBACK = c.CFUNCTYPE(c.c_int, vm.Ptr, vm.Ptr, vm.Addr)
permute = vm.bind("keccak", c.c_int, c.POINTER(vm.Felt), c.POINTER(vm.Felt))
hash_pair = vm.bind("pedersen", c.c_int, c.POINTER(vm.Felt), c.POINTER(vm.Felt))


@lru_cache(None)
def selector(name):
    raw = name.encode()
    check(len(raw) < 136, "short selector expected")
    block = bytearray(raw.ljust(200, b"\0"))
    block[len(raw)] ^= 1
    block[135] ^= 128
    words = (vm.Felt * 8)(*(vm.Felt.parse(str(int.from_bytes(block[i:i+25], "little")))
                            for i in range(0, 200, 25)))
    check(permute(words, words), "keccak")
    digest = b"".join(int(x).to_bytes(25, "little") for x in words)[:32]
    return int.from_bytes(digest, "big") % (1 << 250)


@lru_cache(None)
def balance_slot(address):
    inputs = (vm.Felt * 2)(*(vm.Felt.parse(str(x)) for x in (selector("ERC20_balances"), address)))
    out = vm.Felt()
    check(hash_pair(c.byref(out), inputs), "balance slot")
    return int(out) % ((1 << 251) - 256)


def token(i):
    return 0x70000 + i


def pool(i):
    return [token(i), token(i+1), ((1 << 128) - 1) // 10000, 200, 0]


class Image:
    def __init__(self, path, name):
        value = json.loads(path.read_bytes())
        wire = json.dumps(value, sort_keys=True, separators=(",", ":")).encode()
        check(hashlib.sha256(wire).hexdigest() == DIGEST[name], f"wrong CASM image for {name}")
        self.load(value)

    @classmethod
    def from_archive(cls, value):
        # The enclosing compressed archive was already checked by read_archive.
        obj = cls.__new__(cls)
        obj.load(value)
        return obj

    def load(self, value):
        self.casm = value
        self.entries = {int(e["selector"], 16): e
                        for kind in ("EXTERNAL", "CONSTRUCTOR")
                        for e in value["entry_points_by_type"][kind]}
        words = hexes(value["bytecode"]) + [0x208B7FFF7FFF7FFE]
        code = (vm.Felt * len(words))(*(vm.Felt.parse(str(x)) for x in words))
        self.length = len(words)
        self.program = vm.program(code, len(words))
        check(self.program, "program allocation")
        self.hints = casm.compile_hints(self.program, value["hints"], defer_unknown=True)

    def close(self):
        casm.release(self.hints)
        vm.release(self.program)


class Revert(Exception):
    pass


class TxInfo(NamedTuple):
    sender: int
    version: int = 3
    sender_version: int = 3
    tx_hash: int = 0
    chain_id: int = 0
    nonce: int = 0
    signature: tuple = ()


class Invocation(Frame):
    def __init__(self, chain, caller, addr, function, args, gas):
        self.chain = chain
        self.addr = addr
        self.call = dict(caller_address=hex(caller), contract_address=hex(addr),
                         entry_point_selector=hex(function))
        self.storage = chain.state[addr]
        self.initial = [[]]
        self.image = chain.images[addr]
        entry = self.image.entries[function]
        self.pc = entry["offset"]
        self.builtins = entry["builtins"]
        for _ in self.builtins:
            self.segment([])
        self.cost = self.segment(PRICES)
        self.system = self.segment([])
        calldata = self.segment(args)
        self.return_frame = self.segment([])
        self.stop = self.segment([])
        self.host = casm.Host(len(self.initial) + 1, None, None)
        self.stack = [(2 + i, 0) for i in range(len(self.builtins))]
        self.entry_gas = gas
        self.stack.extend([gas, self.system, calldata, add(calldata, len(args)),
                           self.return_frame, self.stop])
        self.journal = []
        self.writes = {}
        self.events = []
        self.error = None

    def allocate(self, values=()):
        at = self.host.next_segment, 0
        self.host.next_segment += 1
        for i, value in enumerate(values):
            self.write(add(at, i), value)
        return at

    def write(self, at, value):
        if isinstance(value, tuple):
            x = vm.Value(2, vm.Payload(p=vm.Addr(*value)))
        else:
            x = vm.Value(1, vm.Payload(f=vm.Felt.parse(str(value))))
        checked(vm.write(self.v, vm.Addr(*at), x))

    def dispatch(self, _, handle, ptr):
        try:
            check(self.v == handle, "wrong VM")
            self.syscall((ptr.seg, ptr.off))
            return 0
        except BaseException as error:
            self.error = error
            return 11

    def syscall(self, at):
        check(at == self.system, "system cursor")
        name = self.read(at).to_bytes(32, "big").lstrip(b"\0").decode()
        self.chain.syscalls[name] += 1
        if name == "GetExecutionInfo" and self.chain.context is not None:
            gas = self.read(at, 1)
            if gas < DEBIT[name]:
                error = self.allocate([OUT_OF_GAS])
                response = [gas, 1, error, add(error, 1)]
            else:
                meta = self.chain.context
                version = meta.sender_version if self.addr == meta.sender else meta.version
                block, tx, info = self.allocate(), self.allocate(), self.allocate()
                start = self.allocate(meta.signature)
                for i, x in enumerate([version, meta.sender, 0, start, add(start, len(meta.signature)),
                                       meta.tx_hash, meta.chain_id, meta.nonce]):
                    self.write(add(tx, i), x)
                fields = hexes(self.call[k] for k in
                               ("caller_address", "contract_address", "entry_point_selector"))
                for i, x in enumerate([block, tx, *fields]):
                    self.write(add(info, i), x)
                response = [gas - DEBIT[name], 0, info]
            for i, x in enumerate(response, 2):
                self.write(add(at, i), x)
            self.system = add(at, 2 + len(response))
            return
        if name not in ("CallContract", "Deploy"):
            super().syscall(at)
            if self.read(at, 1) < DEBIT[name]:
                return
            if name == "StorageWrite":
                self.chain.writes.append((self.addr, self.read(at, 3), self.read(at, 4)))
            if name == "EmitEvent":
                self.chain.events.append((self.addr, *self.events[-1]))
            return
        deploy = name == "Deploy"
        if deploy:
            check(self.addr == POSITIONS and self.read(at, 2) == NFT_HASH, "NFT deployment")
            child = NFT
            method = selector("constructor")
        else:
            child, method = self.read(at, 2), self.read(at, 3)
        start, end = self.read(at, 4), self.read(at, 5)
        args = self.span(start, end)
        gas = self.read(at, 1)
        # Synthetic generous budget. Account and protocol fee accounting are
        # intentionally external to this local application-level workload.
        out, left = self.chain.invoke(self.addr, child, method, args, gas)
        data = self.allocate(out)
        result = [left, 0] + ([child] if deploy else []) + [data, add(data, len(out))]
        offset = 7 if deploy else 6
        for i, value in enumerate(result, offset):
            self.write(add(at, i), value)
        self.system = add(at, offset + len(result))

    def execute(self):
        caps = [self.image.length + 1, 65536] + [2048] * 96
        for i in range(len(self.builtins)):
            caps[2+i] = 32768
        self.v = vm.new(self.image.program, (vm.Word * len(caps))(*caps), len(caps), 0)
        check(self.v, "allocation failure")
        try:
            use_table(self.v, self.chain.table)
            vm.require_v4(self.v, True)
            if self.chain.witnesses is not None:
                xy = self.chain.witnesses
                checked(casm.points(self.v, xy, len(xy)//2))
            for i, name in enumerate(self.builtins):
                checked(attach(self.v, i+2, BUILTINS[name][0]))
            self.write((0, self.image.length), self.cost)
            vm.load(self.initial, self.v)
            for i, value in enumerate(self.stack):
                self.write((1, i), value)
            vm.start(self.v, vm.Regs(vm.Addr(0, self.pc), len(self.stack), len(self.stack)))
            callback = CALLBACK(self.dispatch)
            self.host.syscall = c.cast(callback, vm.Ptr)
            stop = vm.Addr(*self.stop)
            done = vm.Word()
            self.trace = (vm.Regs * 65536)() if self.chain.trace else None
            rc = casm.run(self.v, self.image.hints, c.byref(self.host), 65536, c.byref(stop),
                          self.trace, c.byref(done), True)
            if self.error:
                raise self.error
            if rc:
                raise ValueError((vm.error(rc), self.call, vm.regs(self.v).row(), done.value))
            self.chain.steps += done.value
            self.chain.calls += 1
            regs = vm.regs(self.v)
            check(tuple(regs.row()[:2]) == self.stop, "step limit")
            ap = 1, regs.ap
            check(self.read(ap, -4) == self.system, "system stop")
            output = self.span(self.read(ap, -2), self.read(ap, -1))
            for i in range(len(self.builtins)):
                end = vm.Addr()
                checked(validate(self.v, i+2, c.byref(end)))
                check(self.read(ap, i-len(self.builtins)-5) == (end.seg, end.off), "builtin stop")
            flag, gas = self.read(ap, -3), self.read(ap, -5)
            check(flag in (0, 1) and isinstance(gas, int) and 0 <= gas < 2**64, "bad return")
            check(gas <= self.entry_gas + 10000, "excessive gas refund")
            if flag:
                raise Revert(self.call, [x.to_bytes(32, "big").lstrip(b"\0") for x in output], gas)
            self.chain.results.append((int(self.call["caller_address"], 16), self.addr,
                                       int(self.call["entry_point_selector"], 16), gas,
                                       done.value, output))
            if self.chain.observe is not None:
                self.chain.observe(self)
            return output, gas
        finally:
            vm.free(self.v)


class Chain:
    # Optional observer for independent CPU checks over the assigned memory.
    # It must copy any needed cells before the VM is released.
    observe = None
    trace = False

    def __init__(self, args):
        self.steps = self.calls = 0
        self.syscalls = Counter()
        self.writes = []
        self.results = []
        self.events = []
        self.table = new_table()
        check(self.table, "Pedersen table")
        self.images = {addr: Image(args.artifacts / f"ekubo_{name}.compiled_contract_class.json", name)
                       for addr, name in NAMES.items()}
        erc20 = Image(args.openzeppelin, "ERC20")
        for i in range(24):
            self.images[token(i)] = erc20
        self.traders = list(range(0x1000, 0x1000 + max(32, args.traders)))
        self.account = args.account
        self.context = None
        self.witnesses = None
        if self.account:
            account = Image(args.account, "Account")
            for trader in self.traders:
                self.images[trader] = account
        self.state = {a: defaultdict(int) for a in self.images}

    def close(self):
        for image in set(self.images.values()):
            image.close()
        free_table(self.table)

    def invoke(self, sender, addr, method, args, gas=GAS):
        if isinstance(method, str):
            method = selector(method)
        return Invocation(self, sender, addr, method, args, gas).execute()

    def transfer(self, sender, address, recipient, amount):
        out, _ = self.invoke(sender, address, "transfer", [recipient, amount, 0])
        check(out == [1], "token transfer")

    def balance(self, token_address, user):
        k = balance_slot(user)
        data = self.state[token_address]
        return data.get(k, 0) + (data.get(k+1, 0) << 128)

    def setup(self):
        if self.account:
            # Public x coordinate of the test point in CairoVM/Builtins/EcOp.lean.
            key = 0x68CAA9509B7C2E90B4D92661CBF7C465471C1E8598C5F989691EEF6653E0F38
            for trader in self.traders:
                self.invoke(0, trader, "constructor", [key])
        self.invoke(OWNER, CORE, "constructor", [OWNER])
        self.invoke(OWNER, POSITIONS, "constructor",
                    [OWNER, CORE, NFT_HASH, int.from_bytes(b"testnet://ekubo/", "big")])
        self.invoke(OWNER, ROUTER, "constructor", [CORE])
        for i in range(24):
            self.state[token(i)][balance_slot(OWNER)] = 10000 * UNIT
            for trader in self.traders:
                self.state[token(i)][balance_slot(trader)] = 100 * UNIT
        for i in range(24):
            if i % 3 == 2:
                continue
            self.invoke(OWNER, CORE, "initialize_pool", pool(i) + [0, 0])
            for address in (token(i), token(i+1)):
                self.transfer(OWNER, address, POSITIONS, 1000 * UNIT)
            bound = 88722800
            self.invoke(OWNER, POSITIONS, "mint_and_deposit_and_clear_both",
                        pool(i) + [bound, 1, bound, 0, 0])

    def transaction(self, index, routes, reverse=False, invalid=False):
        user = self.traders[index]
        i = 3 * (index % routes)
        asset, output = token(i), token(i+2)
        hops = [i, i+2 if invalid else i+1]
        if reverse:
            hops.reverse()
            asset, output = output, asset
        data = [2]
        for j in hops:
            data.extend(pool(j) + [0, 0, 0])
        data.extend([asset, UNIT, 0])
        return [
            (user, asset, selector("transfer"), [ROUTER, UNIT, 0]),
            (user, ROUTER, selector("multihop_swap"), data),
            (user, ROUTER, selector("clear"), [output]),
            (user, ROUTER, selector("clear"), [asset]),
        ]

    def snapshot(self):
        return {a: v.copy() for a, v in self.state.items()}

    def envelope(self, calls):
        if not self.account:
            return calls
        sender = calls[0][0]
        data = [len(calls)]
        for caller, target, method, args in calls:
            check(caller == sender, "mixed account senders")
            data.extend([target, method, len(args), *args])
        return [(0, sender, selector("__execute__"), data)]

    def execute(self, calls, invalid=False):
        previous = self.snapshot()
        self.events = []
        self.writes = []
        self.results = []
        self.steps = self.calls = 0
        self.syscalls.clear()
        user = calls[0][0]
        asset, output = calls[0][1], calls[2][3][0]
        before, start = self.balance(asset, user), self.balance(output, user)
        if self.account:
            self.context = TxInfo(user)
        try:
            for call in self.envelope(calls):
                self.invoke(*call)
        except Revert as e:
            self.state = previous
            check(invalid and e.args[1] == [b"NOT_INITIALIZED"], e)
            check(any(a == CORE for a, _, _ in self.writes), "no pool writes to roll back")
            self.rolled_back = {(a, k) for a, k, _ in self.writes}
            self.results.clear()
            self.events.clear()
            self.writes.clear()
            return None
        check(not invalid, "second hop succeeded unexpectedly")
        check(self.balance(asset, user) == before - UNIT, "token debit")
        received = self.balance(output, user) - start
        check(received > 0, "missing swap output")
        swapped = [data for a, keys, data in self.events
                   if a == CORE and keys and keys[0] == selector("Swapped") and len(data) == 21]
        check(len(swapped) == 2, "expected two pool swaps")
        return dict(steps=self.steps, calls=self.calls, syscalls=sum(self.syscalls.values()),
                    writes=self.writes, events=self.events, results=self.results, payment=received)
