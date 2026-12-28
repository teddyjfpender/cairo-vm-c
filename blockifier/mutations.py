"""Plant mistakes, one at a time, and show that the tests refuse each of them.

Run it by `make mutations`, or by `make race` for --race. The sources stay as they are: each changed copy is
compiled below build/. The last rows are uses of cairo-vm-c that it does not
promise, for check_public.py."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
OUT = HERE / "build/mutations"
TESTS = ("execute", "invalid", "calls")
PARALLEL = [
    ("the last validation read may change", "state.c",
     "validated && i >= validated", "validated && i+1 >= validated"),
    ("keep stale reads when replaying execute", "execute.c",
     "!bf_overlay_discard_suffix(e->state,validated)", "0"),
    ("retain the discarded call's gas debit", "execute.c",
     "p->remaining = remaining;", "(void)remaining;"),
]
# Mistakes that only blocks with every kind of dependency show: see test_mixed.c.
MIXED = [
    ("the faulty class runs below a transaction of version 0", "call.c",
     "    if (!e->input->tx.version && BF_EQ(hash,&blocked)) return stop(e,BF_UNSUPPORTED);\n", ""),
    ("a stale attempt is published", "parallel.c",
     "w->stale = result == BF_RESTART;", "w->stale = 0;"),
    ("an early answer is not repeated after a conflict", "parallel.c",
     "if (!w->ordered) ordered(w,0);", "if (!w->ordered) { ordered(w,0); w->stale = 0; }"),
    ("the status of the second attempt is ignored", "parallel.c",
     "            w->exec->before_transfer = NULL;\n            s = bf_execute(",
     "            w->exec->before_transfer = NULL;\n            bf_execute("),
    ("the serial rest loses the totals of the block", "parallel.c",
     "    e->weight = p->totals;\n", ""),
    ("the serial rest skips a transaction", "parallel.c",
     "for (; p->next < p->count; ++p->next)", "for (++p->next; p->next < p->count; ++p->next)"),
    ("a larger worker begins without the totals of the block", "execute.c",
     "    (*large)->weight = e->weight;\n", ""),
    ("the totals of a larger worker are lost", "execute.c",
     "    e->weight = (*large)->weight;\n", ""),
    ("a larger worker has no more arrays", "execute.c", "        l.vm.segments = arrays;\n", ""),
    ("a revert on a larger worker loses its text", "parallel.c",
     "report(p,large ? large : w->exec,&r);", "report(p,w->exec,&r);"),
]
# The new tests against a model, and the choice of the rules. Each row names its test.
MODELS = [
    ("publish", "values are compared without their highest limb", "state.c",
     "a->limb[2] == b->limb[2] && a->limb[3] == b->limb[3];", "a->limb[2] == b->limb[2];"),
    ("publish", "a growth keeps the place found before it", "state.c",
     "        i = probe(s, space, address, key);\n    }\n    if (seed)", "    }\n    if (seed)"),
    ("publish", "publication takes the written value for the one before the block", "state.c",
     "&c->initial, slot);", "&c->value, slot);"),
    ("publish", "a seeded leaf is not marked as read", "state.c", "dst->touched = 1;", ""),
    ("publish", "the nonce is not asked for the OS", "state.c",
     "(space != BF_NONCE && !lookup(s, BF_NONCE, &a, NULL, NULL))", "0"),
    ("publish", "a failed read leaves a cell", "state.c",
     "if (ok != 1 || !valid_value(space, &value)) return NULL;", "if (ok != 1) value = zero;"),
    ("publish", "a rollback restores three limbs", "state.c",
     "        c->value = u->old;", "        memcpy(&c->value,&u->old,24);"),
    ("admission", "a refused transaction leaves its marks", "bouncer.c",
     "        bf_state_rollback(b->marks);\n        b->length = previous;",
     "        bf_state_commit(b->marks);\n        b->length = previous;"),
    ("admission", "a refused transaction leaves its migrations", "bouncer.c",
     "        bf_state_rollback(b->marks);\n        b->length = previous;",
     "        bf_state_rollback(b->marks);"),
    ("admission", "parts that the block has paid for are charged again", "bouncer.c",
     "if (t->shared && !weights(", "if (0 && !weights("),
    ("admission", "a full block hides a transaction that fits no block", "bouncer.c",
     "if (!fits(&total, &w, &b->limit)) return BF_REJECTED;",
     "if (!fits(&total, &w, &b->limit)) return BF_FULL;"),
    ("admission", "the outer rollback keeps the weights", "bouncer.c",
     "    b->used = b->snapshot;\n", ""),
    ("admission", "a fee policy is found by its beginning", "tx.c",
     "cache->cost_len == n && !memcmp", "!memcmp"),
    ("admission", "the last resource of a policy is not compared", "tx.c",
     "!memcmp(cache->costs,costs,n*sizeof *costs)", "!memcmp(cache->costs,costs,(n-1)*sizeof *costs)"),
    ("admission", "an empty list is answered before it was hashed", "tx.c",
     "if (cache && !len && cache->have_empty) return cache->empty;", "if (cache && !len) return cache->empty;"),
    ("parallel", "a warm session keeps the rules of its first block", "execute.c",
     "    e->schedule = v;", "    { static const BfSchedule *first; if (!first) first = v; e->schedule = first; }"),
    ("execute", "a version without rules gets those of 0.14.4", "fee.c",
     "    return v && (replay || v->candidate) ? v : NULL;",
     "    return v && (replay || v->candidate) ? v : bf_schedule(\"0.14.4\");"),
    ("fee", "0.14.5 has a number of a later commit", "schedules.h", "{4788,", "{4781,"),
    ("fee", "0.14.5 gets the rules of 0.14.4", "fee.c",
     "return schedules+i;", "return schedules+(i == 14 ? 13 : i);"),
    ("calls", "a class that is known by its address is not read", "call.c",
     "} else if (!bf_state_get(e->state,BF_COMPILED_HASH,hash,NULL,&declared)) return stop(e,BF_LOCAL);", "}"),
]
MISTAKES = [
    ("a caught failure is applied to the state", "call.c",
     "if (a->apply ? !bf_state_set(", "if (1 ? !bf_state_set("),
    ("an undone write forgets the initial read", "call.c",
     "!bf_state_get(e->state,space,&a->contract,key,&old)) return BF_LOCAL;", "0) return BF_LOCAL;"),
    ("a failed check of the fee charges the bill after it", "execute.c",
     "r->bill.fee = post ? recommended : adjusted;", "r->bill.fee = adjusted;"),
    ("a transaction without a fee is rejected", "execute.c",
     "t->account_deployment_data_len || no_fee(t);", "t->account_deployment_data_len;"),
    ("an old envelope is a rejection", "execute.c",
     "if (current ? unusual(t) :", "if (current && unusual(t)) return BF_REJECTED;\n    if (current ? 0 :"),
    ("a revert does not pay for its gas", "execute.c",
     "saved.usage.reverted_sierra = r->usage.sierra-saved.usage.sierra;", "saved.usage.reverted_sierra = 0;"),
    ("a revert does not pay for its steps", "execute.c",
     "saved.usage.reverted_steps = e->steps_taken;", "saved.usage.reverted_steps = 0;"),
    ("a fault of the host is a rejection", "call.c",
     "case CVM_HOST_FAILED: return BF_LOCAL;", "case CVM_HOST_FAILED: return BF_REJECTED;"),
    ("a limit of the library is a rejection", "call.c",
     "return f->field ? BF_LIMIT : BF_LOCAL;", "return BF_REJECTED;"),
    ("Keccak counted by request and not by round", "call.c",
     "            count = items;\n            items = 0;", "            items = 0;"),
    ("a round of Keccak without its price", "call.c",
     "if (priced[i] == BF_SYS_KECCAK) p->item = v->sys[BF_SYS_KECCAK_ROUND].debit;", ""),
    ("a Keccak frame by steps skips its base", "call.c",
     "if (frame->metering == CVM_BY_STEPS) bf_fee_syscall_at(e->schedule,vm,BF_SYS_KECCAK,0,NULL);", ""),
    ("zero rounds omit the Keccak base", "call.c",
     "if (!frame->own.syscalls[CVM_SYS_KECCAK].count) continue;",
     "if (!frame->own.syscalls[CVM_SYS_KECCAK].items) continue;"),
    ("an ended call loses its initial reads", "call.c",
     "        s = copy_accesses(e,out);", "        s = BF_INCLUDED;"),
    ("fee transfer hides the paid revert reason", "call.c",
     "if (out.status != CVM_RETURNED) remember_failure(", "remember_failure("),
    ("execution gets the steps of validation again", "execute.c",
     "return most > spent ? most-spent : 0;", "return most;"),
]
# Only ThreadSanitizer sees this one: `make race`.
RACES = [
    ("a class is looked up without the lock", "parallel.c",
     """    pthread_mutex_lock(&p->lock);
    ok = !p->stopped && (p->classes ? bf_pinned_class(p->classes,hash,out) :
                          p->host->resolve(p->host->context,hash,out) == 1);
    pthread_mutex_unlock(&p->lock);
""", """    ok = !p->stopped && (p->classes ? bf_pinned_class(p->classes,hash,out) :
                          p->host->resolve(p->host->context,hash,out) == 1);
"""),
]
PRIVATE = [
    ("a private header", '#include "cvm.h"\n'),
    ("a function that is no promise", "int cvm_keccak(void);\n"),
    ("the memory of the machine", "typedef const CvmWitness *Peek;\n"),
]


def run(*command):
    subprocess.run([str(x) for x in command], check=True, cwd=HERE)


def main():
    cc = shlex.split(os.environ.get("CC", "cc"))
    race = sys.argv[1:] == ["--race"]
    flags = [*(shlex.split(os.environ["CFLAGS"]) if race else ["-O1"]), "-Ibuild/cvm/include/cairo-vm-c", "-I.", *shlex.split(os.environ["CRYPTO_CFLAGS"])]
    libs = shlex.split(os.environ["CRYPTO_LIBS"])
    objects = sorted(HERE / f"build/{Path(name).stem}.o" for name in os.environ["SRC"].split())
    shutil.rmtree(OUT, ignore_errors=True)
    OUT.mkdir()
    missed = []
    cases = [(case, ("parallel",)) for case in PARALLEL] + [(case, ("mixed",)) for case in MIXED]
    cases += [(case[1:], case[:1]) for case in MODELS]
    cases += [(case, TESTS) for case in MISTAKES]
    if race:
        cases = [(case, ("mixed",)) for case in RACES]
    for (title, name, old, new), tests in cases:
        text = (HERE / name).read_text()
        if text.count(old) != 1:
            sys.exit(f"mutations.py: the place of '{title}' has moved")
        (OUT / name).write_text(text.replace(old, new))
        source = name
        if name == "schedules.h":           # the table is a part of fee.c
            source = "fee.c"
            shutil.copyfile(HERE / source, OUT / source)
        changed = OUT / "changed.o"
        run(*cc, *flags, "-c", OUT / source, "-o", changed)
        linked = [changed if o.stem == Path(source).stem else o for o in objects]
        (OUT / name).unlink()
        found = ""
        for test in tests:
            extra = ["read_class.c"] if test in ("calls", "parallel", "mixed") else []
            run(*cc, *flags, f"test_{test}.c", *extra, *linked, "build/cvm/lib/libcvm.a", *libs, "-o", OUT / "test")
            # A race has to be reported by the sanitizer, and its first report is enough.
            result = subprocess.run([OUT / "test", *(["100"] if race else [])], cwd=HERE, text=True,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    env={**os.environ, "TSAN_OPTIONS": "halt_on_error=1"}, timeout=600)
            if result.returncode and (not race or "ThreadSanitizer: data race" in result.stdout):
                found = f"test_{test}: {result.stdout.strip().splitlines()[-1]}"
                break
        print(f"{'refused' if found else 'MISSED'}  {title}\n         {found}"[:160])
        if not found:
            missed.append(title)
    for title, text in [] if race else PRIVATE:
        plant = OUT / "plant.c"
        plant.write_text(text)
        result = subprocess.run([sys.executable, "-B", "check_public.py", plant], cwd=HERE, text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        found = "plant.c" in result.stdout and result.returncode
        print(f"{'refused' if found else 'MISSED'}  {title}")
        if not found:
            missed.append(title)
    if missed:
        sys.exit(f"{len(missed)} mistakes were not noticed")


if __name__ == "__main__":
    main()
