"""Deterministic, prefix-stable block inputs for the bounded Starknet hosts."""
from copy import copy
from hashlib import sha256
import json

from frames import check
from routes import Chain, TxInfo, UNIT, selector, token

KINDS = ("payments", "mixed", "swaps", "hot", "account", "double")
ACCOUNT = {"account", "double"}
CAPACITY = 128


def digest(x):
    return sha256(json.dumps(x, separators=(",", ":"), sort_keys=True).encode()).hexdigest()


def wallet(seed, i):
    # Full-width public Starknet addresses, with no secret keys.
    raw = sha256(f"cvm218/blocks/{seed}/{i}".encode()).digest()
    return 1 + int.from_bytes(raw, "big") % (2**251-257)


def prepare(args):
    # Identical deployment set and ledger size even for the smallest prefix.
    args = copy(args)
    args.traders = CAPACITY
    chain = Chain(args)
    try:
        ids = [wallet(args.seed, i) for i in range(CAPACITY)]
        check(len(set(ids)) == len(ids) and not set(ids).intersection(chain.images), "address collision")
        for old, new in zip(chain.traders, ids, strict=True):
            chain.images[new] = chain.images.pop(old)
            chain.state[new] = chain.state.pop(old)
        chain.traders = ids
        chain.setup()
        return chain
    except BaseException:
        chain.close()
        raise


def block(chain, kind, count):
    check(kind in KINDS and 1 <= count <= CAPACITY, "block shape")
    chain.account = kind in ACCOUNT
    chain.context = None
    calls = []
    swaps = 0
    for i in range(count):
        sender = chain.traders[i]
        if kind == "payments" or (kind == "mixed" and i % 4 != 3):
            # A transfer changes the next trader's balance. In mixed blocks
            # all three payments in a group precede the trade of that token.
            recipient = chain.traders[(i+1) % CAPACITY]
            asset = token(3 * (swaps % 8)) if kind == "mixed" else token(0)
            tx = [(sender, asset, selector("transfer"), [recipient, UNIT+i, 0])]
        else:
            tx = []
            paths = 1 if kind == "hot" else 8
            for _ in range(2 if kind == "double" else 1):
                swap = chain.transaction(swaps % paths, paths)
                tx.extend((sender, a, k, args) for _, a, k, args in swap)
                swaps += 1
        calls.append(tx)
    return calls, swaps


def execute(chain, calls):
    """Independent, untimed transaction construction for the trace checker."""
    chain.events = []
    chain.writes = []
    chain.results = []
    chain.steps = chain.calls = 0
    chain.syscalls.clear()
    user = calls[0][0]
    if chain.account:
        chain.context = TxInfo(user)
    inputs = []
    outputs = []
    if len(calls) == 1:
        _, asset, _, (to, n, _) = calls[0]
        inputs.append((asset, chain.balance(asset, user)-n))
        before = chain.balance(asset, to)
    else:
        for j in range(0, len(calls), 4):
            asset, out = calls[j][1], calls[j+2][3][0]
            inputs.append((asset, chain.balance(asset, user)-UNIT))
            outputs.append((out, chain.balance(out, user)))
    for call in chain.envelope(calls):
        chain.invoke(*call)
    for asset, expected in inputs:
        check(chain.balance(asset, user) == expected, "sender debit")
    if len(calls) == 1:
        check(chain.balance(asset, to) == before+n, "recipient credit")
    for asset, expected in outputs:
        check(chain.balance(asset, user) > expected, "swap output")
    check(sum(keys[0] == selector("Swapped") for _, keys, _ in chain.events if keys)
          == 2*len(outputs), "swap events")
    return dict(steps=chain.steps, calls=chain.calls, syscalls=sum(chain.syscalls.values()),
                writes=chain.writes, events=chain.events, results=chain.results)
