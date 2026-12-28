"""Plant mistakes, one at a time, and show that the tests refuse each of them.

Run it by `make mutations`. The sources stay as they are: each changed copy is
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
HASHES = [
    ("skip validation of unsigned signature words", "tx.c",
     "!bf_tx_valid(t)) break;", "0) break;"),
    ("forget odd-length padding", "tx.c",
     "job->words+i+1 : i+1 == job->len ? &one : &zero;", "job->words+i+1 : &zero;"),
    ("deduplicate by the first word alone", "tx.c",
     "memcmp(states+3*j,job->state,sizeof job->state)", "memcmp(states+3*j,job->state,sizeof(Felt))"),
    ("return digests in scheduled order", "tx.c", "10,out+order[i]);", "10,out+i);"),
]
PARALLEL = [
    ("the last validation read may change", "state.c",
     "validated && i >= validated", "validated && i+1 >= validated"),
    ("keep stale reads when replaying execute", "execute.c",
     "!bf_overlay_discard_suffix(e->state,validated)", "0"),
    ("retain accesses from the discarded execution", "execute.c",
     "e->naccess = kept_access;", "(void)kept_access;"),
    ("retain the discarded call's gas debit", "execute.c",
     "p->remaining = remaining;", "(void)remaining;"),
]
MISTAKES = [
    ("a caught failure is applied to the state", "call.c",
     "if (a->apply ? !bf_state_set(", "if (1 ? !bf_state_set("),
    ("an undone write forgets the initial read", "call.c",
     "!bf_state_get(e->state,space,&a->contract,key,&old)) return BF_LOCAL;", "0) return BF_LOCAL;"),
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
PRIVATE = [
    ("a private header", '#include "cvm.h"\n'),
    ("a function that is no promise", "int cvm_keccak(void);\n"),
    ("the memory of the machine", "typedef const CvmWitness *Peek;\n"),
]


def run(*command):
    subprocess.run([str(x) for x in command], check=True, cwd=HERE)


def main():
    cc = shlex.split(os.environ.get("CC", "cc"))
    flags = ["-O1", "-Ibuild/cvm/include/cairo-vm-c", "-I.", *shlex.split(os.environ["CRYPTO_CFLAGS"])]
    libs = shlex.split(os.environ["CRYPTO_LIBS"])
    objects = sorted(HERE / f"build/{Path(name).stem}.o" for name in os.environ["SRC"].split())
    shutil.rmtree(OUT, ignore_errors=True)
    OUT.mkdir()
    missed = []
    cases = [(case, ("tx",)) for case in HASHES]
    cases += [(case, ("parallel",)) for case in PARALLEL] + [(case, TESTS) for case in MISTAKES]
    for (title, name, old, new), tests in cases:
        text = (HERE / name).read_text()
        if text.count(old) != 1:
            sys.exit(f"mutations.py: the place of '{title}' has moved")
        (OUT / name).write_text(text.replace(old, new))
        changed = OUT / "changed.o"
        run(*cc, *flags, "-c", OUT / name, "-o", changed)
        linked = [changed if o.stem == Path(name).stem else o for o in objects]
        found = ""
        for test in tests:
            extra = ["read_class.c"] if test in ("calls", "parallel") else []
            run(*cc, *flags, f"test_{test}.c", *extra, *linked, "build/cvm/lib/libcvm.a", *libs, "-o", OUT / "test")
            result = subprocess.run([OUT / "test"], cwd=HERE, text=True, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT)
            if result.returncode:
                found = f"test_{test}: {result.stdout.strip().splitlines()[-1]}"
                break
        print(f"{'refused' if found else 'MISSED'}  {title}\n         {found}"[:160])
        if not found:
            missed.append(title)
    for title, text in PRIVATE:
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
