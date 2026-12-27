"""The calls of the public benchmark, written out for both drivers.

contract.json is contract/src/lib.cairo compiled by contract/build.sh. The
libcvm.so in build/ is only used to hash names and storage keys. Both VMs
compute the same hashes themselves, so a wrong key fails the call.
"""
import ctypes as c
from hashlib import blake2s
import json
from pathlib import Path
from random import Random
import sys
from typing import NamedTuple

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.append(str(ROOT / "tools"))
import casm  # noqa: E402
import vm  # noqa: E402

P = vm.P
BETA = 0x6F21413EFBE40DE150E596D72F7A8C5609AD26C15C915C1F4CDFCB99CEE9E89
ORDER = 0x800000000000010FFFFFFFFFFFFFFFFB781126DCAE7B2321E66A241ADC64D2F
G = (0x1EF15C18599971B7BECED415A40F0C7DEACFD9B0D1819E03D723D8BC943CFCA,
     0x5668060AA49730B7BE4801DF46EC62DE53ECD11ABE43A32873000C36E8DC1F)
BUILTINS = {"range_check": 2, "range_check96": 3, "bitwise": 4, "pedersen": 5, "poseidon": 6,
            "ec_op": 7, "segment_arena": 9, "add_mod": 11, "mul_mod": 12}
GAS = 10**12
SEED = 2026      # of the random curve points, as CvmRequest.seed holds it
SENDER, RECIPIENT, TOKEN = 0x5E4DE2, 0x4EC1, 0x70CE4


class Case(NamedTuple):
    name: str        # the entry point in lib.cairo
    label: str       # what the report calls it
    calls: int       # calls in one timed sample
    args: list
    expect: object   # the result by a separate computation, or None
    slots: dict = {}
    points: int = 0  # random curve points that it asks for, at most
    seed: int = SEED
    caller: int = SENDER
    contract: int = TOKEN


keccak = vm.bind("keccak", c.c_int, c.POINTER(vm.Felt), c.POINTER(vm.Felt))
pedersen = vm.bind("pedersen", c.c_int, c.POINTER(vm.Felt), c.POINTER(vm.Felt))


def felt(x):
    return vm.Felt.parse(str(x))


def selector(name):
    """Starknet's keccak of a short name, cut to 250 bits."""
    block = bytearray(name.encode().ljust(200, b"\0"))
    block[len(name)] ^= 1
    block[135] ^= 128
    words = (vm.Felt * 8)(*(felt(int.from_bytes(block[i:i+25], "little")) for i in range(0, 200, 25)))
    if len(name) > 135 or not keccak(words, words):
        raise ValueError(name)
    digest = b"".join(int(x).to_bytes(25, "little") for x in words)[:32]
    return int.from_bytes(digest, "big") % (1 << 250)


def slot(variable, key):
    """The storage key of an entry of a map."""
    out = vm.Felt()
    if not pedersen(c.byref(out), (vm.Felt * 2)(felt(selector(variable)), felt(key))):
        raise ValueError("storage key")
    return int(out) % ((1 << 251) - 256)


def balances(sender, funds, recipient):
    """The slots that a transfer reads."""
    a, b = slot("balances", sender), slot("balances", recipient)
    return {a: funds, a + 1: 0, b: 0, b + 1: 0}


def add(a, b):
    if a is None or b is None:
        return a or b
    if a == b:
        slope = (3*a[0]*a[0] + 1) * pow(2*a[1], -1, P)
    else:
        slope = (a[1] - b[1]) * pow(a[0] - b[0], -1, P)
    x = (slope*slope - a[0] - b[0]) % P
    return x, (slope*(a[0] - x) - a[1]) % P


def multiply(n):
    out, q = None, G
    while n:
        if n & 1:
            out = add(out, q)
        n, q = n >> 1, add(q, q)
    return out


def drawn(seed, n):
    """The points that the library makes from a seed. docs/host.md has the rule.
    The Rust side has no such rule, so it gets them ready-made."""
    out = []
    while len(out) < n:
        for attempt in range(1000):
            words = b""
            for x in (seed % 2**128, seed >> 128, len(out), attempt):
                wide = x >= 2**63
                x = (x + wide * 2**255).to_bytes(32 if wide else 8, "big")
                words += b"".join(x[i:i+4][::-1] for i in range(0, len(x), 4))
            x = int.from_bytes(blake2s(words).digest(), "little") % P
            y = vm.Felt()
            if vm.lib.felt_sqrt(c.byref(y), c.byref(felt((x*x*x + x + BETA) % P))):
                out.append((x, int(y)))
                break
    return out


def signed(rng):
    """A message, its public key and an ECDSA signature. The key is made up here."""
    key, message = rng.randrange(1, ORDER), rng.randrange(2**251)
    while True:
        k = rng.randrange(1, ORDER)
        r = multiply(k)[0]
        s = pow(k, -1, ORDER) * (message + r*key) % ORDER
        if 0 < r < 2**251 and s and pow(s, -1, ORDER) < 2**251:
            return [message, multiply(key)[0], r, s]


def arithmetic(rounds):
    total, small, wide = 0, 1, 1
    for i in range(rounds):
        small = (small * 6364136 + i) % 1000003
        wide = (wide * small + 7) % 0xffffffffffffffffffffffffffffff61
        total += small * 3 + wide % 2**128
    return total % P


def dictionary(rounds):
    values, total = {}, 0
    for i in range(rounds):
        key = i * 7 % 32
        values[key] = values.get(key, 0) + i
        total += values[key]
    return total % P


def cases():
    rng = Random(2026)
    amount, funds = 10**18, 10**24
    slots = balances(SENDER, funds, RECIPIENT)
    return [
        Case("arithmetic", "Integer arithmetic", 150, [100], [arithmetic(100)]),
        Case("dictionary", "Dictionary", 150, [200], [dictionary(200)]),
        Case("transfer", "Token transfer", 2000, [RECIPIENT, amount, 0], [1], slots),
        Case("hashes", "Pedersen and Poseidon", 10, [100], None),
        Case("signature", "Signature check", 150, signed(rng), [1], points=8),
    ]


def hint_text(h):
    """A hint of the library as drive.c reads it."""
    out = [h.pc, h.kind]
    for x in h.args:
        out += [x.kind, x.a.fp, x.a.offset, x.b.fp, x.b.offset, hex(int(x.imm))]
    for r in h.out:
        out += [r.fp, r.offset]
    return out


def class_text(contract, shift=0, names=None, more=()):
    """The class for drive.c: words, typed hints and entry points. All jumps are
    relative, so the code may begin after `shift` words that never run. `names` gives
    entry points another selector, also where the code calls itself. `more` are selectors
    that nobody calls. Each gets an entry point of its own."""
    names = names or {}
    out = ["words", len(contract["bytecode"]) + shift, *["0x208b7fff7fff7ffe"] * shift,
           *(hex(names.get(int(x, 16), int(x, 16))) for x in contract["bytecode"])]
    hints = [casm.translate(pc + shift, item) for pc, items in contract["hints"] for item in items]
    out += ["hints", len(hints)]
    for h in hints:
        out += hint_text(h)
    entries = contract["entry_points_by_type"]["EXTERNAL"]
    entries = [(names.get(int(e["selector"], 16), int(e["selector"], 16)), e) for e in entries]
    entries += [(selector, entries[i % len(entries)][1]) for i, selector in enumerate(more)]
    out += ["entries", len(entries)]
    for selector, e in sorted(entries, key=lambda x: x[0]):
        out += [hex(selector), e["offset"] + shift, "builtins", len(e["builtins"]),
                *(BUILTINS[b] for b in e["builtins"])]
    return "\n".join(map(str, out)) + "\n"


def case_text(rows, names=None):
    """The calls, for both drivers."""
    names = names or {}
    out = ["cases", len(rows)]
    for x in rows:
        out += [x.name, hex(names.get(selector(x.name), selector(x.name))), GAS, hex(x.caller), hex(x.contract), "args", len(x.args),
                *map(hex, x.args), "slots", len(x.slots)]
        for key, value in sorted(x.slots.items()):
            out += [hex(key), hex(value)]
        out += ["seed", hex(x.seed), "points", x.points]
        for point in drawn(x.seed, x.points):
            out += map(hex, point)
    return "\n".join(map(str, out)) + "\n"


def write(folder):
    folder.mkdir(parents=True, exist_ok=True)
    rows = cases()
    contract = json.loads((HERE / "contract.json").read_text())
    (folder / "class.txt").write_text(class_text(contract))
    (folder / "cases.txt").write_text(case_text(rows))
    return rows


if __name__ == "__main__":
    write(ROOT / "build/bench")
