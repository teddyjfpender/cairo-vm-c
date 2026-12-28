"""The questions of tests/edges.py: small programs at the limits of each rule.

One question is code with hints, a stack, some memory and a number of steps. Nothing here
says what the right answer is. Only the reference does, see README.md.

A new hint of Cairo 1 gets its questions from its row in include/hint.def. One of Cairo 0
needs a row in OLD, and a builtin one in BUILTINS, else `make check` fails."""
from hints_new import *  # noqa: F403
from hints_old import *  # noqa: F403
from builtin import *  # noqa: F403
from machine import *  # noqa: F403


def all_cases():
    yield from temporary_cases()
    yield from cpu_cases()
    for kind in OLD:
        yield from old_cases(kind)
    yield from scopes()
    for kind in NEW:
        if kind not in STATEFUL and not kind.startswith("DICT"):
            yield from new_cases(kind)
    yield from dict_cases()
    for kind in BUILTINS:
        yield from builtin_cases(kind)
    yield from modulo_cases("ADD_MOD")
    yield from modulo_cases("MUL_MOD")
    yield from circuit_cases()
    yield from rest()
    yield from pointer_cases()


def felts_read():
    """The cells of the stack with the felts that a rule reads. All need their limits."""
    # The permutation of Keccak treats its eight inputs alike.
    alike = {"KECCAK": (0, 7)}
    old = {f"old {k}": [FP + i for i in places(row[0])[0]] for k, row in OLD.items()}
    new = {f"new {k}": [FP + i for i, role in enumerate(NEW[k][1]) if role in ("FELT", "CELL")]
           for k in NEW if k not in STATEFUL and not k.startswith("DICT")}
    builtins = {f"builtin {k}": [FP + 1 + i for i in alike.get(k, range(row[0]))] for k, row in BUILTINS.items()}
    return {**old, **new, **builtins}


def cases():
    """Each question once, under a name that no other one of its rule has."""
    asked, names = set(), {}
    for c in all_cases():
        text = "\n".join(c.lines())
        if text not in asked:
            asked.add(text)
            n = names[c.rule, c.name] = names.get((c.rule, c.name), 0) + 1
            c.name += f" ({n})" if n > 1 else ""
            c.text = text
            yield c
