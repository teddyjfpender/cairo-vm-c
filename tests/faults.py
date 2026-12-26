"""Plant one fault at a time in a copy of the library: some test must fail.

A test that cannot fail proves nothing. Each fault below is a mistake that
somebody could make in what the caller gives to the library: prices, rules,
block, transaction and the answers of callbacks."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
CC = shlex.split(os.environ.get("CC", "cc"))
FLAGS = ["-std=c89", "-O1", "-Iinclude", "-Isrc", "-Iexamples"]
FAULTS = {
    "src/rules.c": {
        "one price is not written":
            ("for (i = 0; i < CVM_PRICES; ++i) {\n        if", "for (i = 0; i+1 < CVM_PRICES; ++i) {\n        if"),
        "prices in a wrong order":
            ("cells[i].as.f.limb[0] = price_at(r,i)", "cells[i].as.f.limb[0] = price_at(r,i^1 ? i^1 : i)"),
        "a price that the caller did not give":
            ("cells[i].as.f.limb[0] = price_at(r,i)", "cells[i].as.f.limb[0] = i == 4 ? 230 : price_at(r,i)"),
        "a missing price is written as zero":
            ("if (price_at(r,i) == CVM_NO_PRICE) continue;",
             "if (price_at(r,i) == CVM_NO_PRICE) { cells[i].kind = CVM_FELT; continue; }"),
        "a missing price fails the contract":
            ("for (i = 0; i < 3; ++i) if (cvm_price_lacks(f,at[i])) return 1;", ""),
        "a jump into the prices fails the contract": (" || cvm_price_lacks(f,v->r.pc)", ""),
        "a hint at a missing price fails the contract": (" || hint_doubtful(f,h)", ""),
        "Blake at a missing price fails the contract":
            ("return doubtful(f,at[0]) || doubtful(f,at[1]) || doubtful(f,ap);", "return 0;"),
        "a program makes up a price":
            ("if (cvm_price_lacks(f,a) && cvm_read(f->vm,a).kind) return 1;", "if (0) return 1;"),
        "zero is accepted in the rules": ("if (!rule(r,i) || ", "if ("),
        "zero is accepted as the price of an item": ("? !p->item || (", "? ("),
        "an address of zero is accepted": ("if (cvm_zero(&r->contract) || ", "if ("),
        "no mode means execute": ("if (r->mode != CVM_EXECUTE && ", "if (r->mode && r->mode != CVM_EXECUTE && "),
    },
    "src/info.h": {
        "two fields change places": ("FELT(hash) FELT(chain_id)", "FELT(chain_id) FELT(hash)"),
        "caller and contract change places":
            ("FELT(caller) FELT(contract) FELT(selector)", "FELT(contract) FELT(caller) FELT(selector)"),
        "number and time change places": ("WORD(number) WORD(timestamp)", "WORD(timestamp) WORD(number)"),
    },
    "src/info.c": {
        "a span is one cell short":
            ("(void)put_felt(s->cells+s->end++,data+i);\n    return put_pointer(x,s,s->end);",
             "(void)put_felt(s->cells+s->end++,data+i);\n    return put_pointer(x,s,s->end-(n != 0));"),
        "an empty list is shown as zeros":
            ("x = tx->bounds ? put_list(x,&s,tx->f,tx->n)", "x = tx->n ? put_list(x,&s,tx->f,tx->n)"),
        "an old transaction gets pointers":
            ("x = tx->f ? put_bounds(x,&s,tx->f,tx->n) : put_nothing(x);", "x = put_bounds(x,&s,tx->f,tx->n);"),
        "any version is accepted": ("return v->limb[0] <= 3 && ", "return "),
        "version 3 without bounds is accepted": ("if (exact && (", "if (0 && ("),
        "a chain id of zero is accepted": ("if (cvm_zero(&tx->chain_id))", "if (0)"),
        "a fee in version 3 is accepted": ("return cvm_zero(&tx->max_fee) ? NULL :", "return 1 ? NULL :"),
    },
    "src/syscall.c": {
        "a missing block is shown as zeros":
            ("return cvm_blame(f->w,\"block\",CVM_WHY_NO_BLOCK);",
             "{ static CvmBlockInfo none; ((CvmRequest *)f->w->request)->block = &none; }"),
        "a missing transaction is shown as zeros":
            ("return cvm_blame(f->w,\"tx\",CVM_WHY_NO_TX);", "{ static CvmTxInfo none; f->tx = &none; }"),
        "validation shows the exact time": ("b.timestamp -= b.timestamp%rules->validate_time_unit;", ""),
        "validation shows the sequencer": ("memset(&b.sequencer,0,sizeof b.sequencer);", ""),
        "a syscall that reads a missing price fails the contract":
            ("(void)cvm_stop(f->w,CVM_WHY_PRICE,CVM_MISSING);", ""),
        "a simulated MetaTxV0 looks real": ("info.version.limb[2] = f->tx->version.limb[2];", ""),
        "a silent meta_tx is believed": ("cvm_unanswered(&info.hash);", ""),
        "a silent deploy_address is believed":
            ("cvm_unanswered(&t.contract);", "memset(&t.contract,0,32); t.contract.limb[0] = 9;"),
        "a silent secp is believed": ("memset(&out,0xff,sizeof out);", "memset(&out,0,sizeof out);"),
    },
    "src/state.c": {
        "a silent storage callback is believed":
            ("cvm_unanswered(value);", "memset(value,0,sizeof *value);"),
    },
    "src/call.c": {
        "no gas means that the contract ran out of it":
            ("? !w->request->steps : !w->request->gas)", "? !w->request->steps : 0)"),
        "no steps means that they are used up": ("? !w->request->steps :", "? 0 :"),
        "holes that nobody counted are zero": ("} else c->own.holes = CVM_NOT_COUNTED;", "}"),
    },
}
TESTS = {name: [f"tests/{name}.c", "tests/contract.c", "tests/shown.c"] for name in ("given", "calls")}
TESTS["syscalls"] = ["tests/syscalls.c", "bench/contracts/window_meter.c", "tests/contract.c", "tests/shown.c"]
TESTS["starknet"] = ["tests/starknet.c"]


def compile_c(out, args, root):
    subprocess.run([*CC, *FLAGS, *args, "-o", str(out)], cwd=root, check=True)


def fails(root, changed):
    """The first test that notices what is now in root, or None."""
    objects = []
    for source in sorted((root/"src").glob("*.c")):
        out = root/"o"/f"{source.stem}.o"
        text = changed.endswith(".h") and f'"{Path(changed).name}"' in source.read_text()
        if not out.exists() or text or str(source.relative_to(root)) == changed:
            compile_c(out, ["-c", str(source)], root)
        objects.append(str(out))
    for name, sources in TESTS.items():
        compile_c(root/name, [*sources, *objects], root)
        command = [root/name] if name != "starknet" else \
            [sys.executable, "-B", str(ROOT/"tests/starknet.py"), str(root/name)]
        if subprocess.run(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode:
            return name
    return None


def main():
    with TemporaryDirectory() as tmp:
        root = Path(tmp)
        for part in ("include", "src", "examples", "tests", "bench/contracts"):
            shutil.copytree(ROOT/part, root/part, ignore=shutil.ignore_patterns("starknet", "vectors", "*.json"))
        (root/"o").mkdir()
        if fails(root, "") is not None:
            raise SystemExit("the tests fail without a planted fault")
        count = 0
        for file, faults in FAULTS.items():
            path = root/file
            original = path.read_text()
            for fault, (old, new) in faults.items():
                if original.count(old) != 1:
                    raise SystemExit(f"{file} has changed, plant again: {fault}")
                path.write_text(original.replace(old, new))
                found = fails(root, file)
                if not found:
                    raise SystemExit(f"no test noticed: {fault}")
                print(f"{found:9} noticed: {fault}", flush=True)
                count += 1
            path.write_text(original)
            fails(root, file)
    print(f"faults: {count} planted, {count} found")


if __name__ == "__main__":
    main()
