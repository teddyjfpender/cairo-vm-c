"""Plant one fault at a time in a copy of the library: some test must fail.

A test that cannot fail proves nothing. Each fault below is a mistake that
somebody could make in what the caller gives to the library: prices, rules,
block, transaction and the answers of callbacks, or in what the receipt says. Or
in what one call leaves to the next, in steps that run together, and in the run
for a prover.

A test that we wrote can state a wrong rule, and a fault planted against it then
calls the right rule a mistake. That happened. So a fault has to be noticed by
answers that were recorded from the reference, or stand in OWN with a reason.

    tests/faults.py [FILE...]       only the faults of these files"""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
CC = shlex.split(os.environ.get("CC", "cc"))
COPIES = int(os.environ.get("COPIES", 4))      # planted at the same time
FLAGS = ["-std=c89", "-O1", "-Iinclude", "-Isrc", "-Iexamples", "-DCVM_USE_SIMD", "-DCVM_BLAKE_WIDTH=8"]
FAULTS = {
    "src/rules.c": {
        "one price is not written":
            ("for (i = 0; i < CVM_PRICES; ++i) {\n        price", "for (i = 0; i+1 < CVM_PRICES; ++i) {\n        price"),
        "prices in a wrong order":
            ("cells[i].as.f.limb[0] = price;", "cells[i].as.f.limb[0] = price_at(r,i^1 ? i^1 : i);"),
        "a price that the caller did not give":
            ("cells[i].as.f.limb[0] = price;", "cells[i].as.f.limb[0] = i == 4 ? 230 : price;"),
        "a missing price is written as zero":
            ("if (price == CVM_NO_PRICE) continue;",
             "if (price == CVM_NO_PRICE) { cells[i].kind = CVM_FELT; continue; }"),
        "a free builtin counts as one without a price":
            ("if (price == CVM_NO_PRICE) continue;", "if (price >= CVM_FREE) continue;"),
        "a free builtin costs the number that stands for it": ("if (price != CVM_FREE) cells", "cells"),
        "a missing price fails the contract":
            ("for (i = 0; i < 3; ++i) if (cvm_price_lacks(f,at[i])) return 1;", ""),
        "a jump into the prices fails the contract": (" || cvm_price_lacks(f,v->r.pc)", ""),
        "a hint at a missing price fails the contract": (" || hint_doubtful(f,h)", ""),
        "Blake at a missing price fails the contract":
            ("return doubtful(f,at[0]) || doubtful(f,at[1]) || doubtful(f,ap);", "return 0;"),
        "a program makes up a price":
            ("if (cvm_price_lacks(f,a) && cvm_read(f->vm,a).kind) return 1;", "if (0) return 1;"),
        "zero is accepted in the rules": ("!x || x > fields[i].most", "x > fields[i].most"),
        "zero is accepted as a price": ("(price && price <= NARROW)", "price <= NARROW"),
        "a builtin price of any size is accepted": ("(price && price <= NARROW)", "price"),
        "refused rules are remembered as good": ("    if (!bad) {\n", "    if (r && r->syscalls) {\n"),
        "unknown flags of a class are accepted":
            ("return code->shown & ~(CVM_SHOW_VERSION_1 | CVM_SHOW_TWO_BOUNDS) ?", "return 0 ?"),
        "an address of zero is accepted": ("if (cvm_zero(&r->contract) || ", "if ("),
        "a Cairo 0 class is metered by gas":
            ("if (code->image->legacy && code->metering != CVM_BY_STEPS)", "if (0)"),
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
        "a default view may have a hash": ("cvm_zero(&t->hash) && ", ""),
        "an empty list is shown as zeros":
            ("x = tx->bounds ? put_list(x,&s,tx->f,tx->n)", "x = tx->n ? put_list(x,&s,tx->f,tx->n)"),
        "an old transaction gets pointers":
            ("x = tx->f ? put_bounds(x,&s,tx->f,tx->n) : put_nothing(x);", "x = put_bounds(x,&s,tx->f,tx->n);"),
        "any version is accepted": ("return v->limb[0] <= 3 && ", "return "),
        "version 3 without bounds is accepted": ("if (!tx->bounds)", "if (0)"),
        "a chain id of zero is accepted": ("if (cvm_zero(&tx->chain_id))", "if (0)"),
        "an element of a list that is no felt is accepted":
            ("for (; n; --n) if (!felt_valid(data+n-1)) return 0;", ""),
        "only the first element of a list is checked":
            ("for (; n; --n) if (!felt_valid(data+n-1)) return 0;", "return !n || felt_valid(data);"),
        "a bound that is no felt is accepted": ("!felt_valid(&b[i].max_price)", "0"),
        "a class with version 1 is shown version 3": ("if (shown & CVM_SHOW_VERSION_1)", "if (0)"),
        "a class with two bounds is shown three": ("if (shown & CVM_SHOW_TWO_BOUNDS)", "if (0)"),
        "a flag of a class changes an old transaction": ("if (t.version.limb[0] != 3) return t;", ""),
        "a fee in version 3 is accepted": ("return cvm_zero(&tx->max_fee) ? NULL :", "return 1 ? NULL :"),
    },
    "src/syscall.c": {
        "a missing block is shown as zeros":
            ("return cvm_blame(f->w,\"block\",CVM_WHY_NO_BLOCK);",
             "{ static CvmBlockInfo none; ((CvmRequest *)f->w->request)->block = &none; }"),
        "a missing transaction is shown as zeros":
            ("        return cvm_blame(f->w,\"tx\",CVM_WHY_NO_TX);", "{ static CvmTxInfo none; f->tx = &none; }"),
        "validation shows the exact time": ("b.timestamp -= b.timestamp%rules->validate_time_unit;", ""),
        "validation shows the sequencer": ("memset(&b.sequencer,0,sizeof b.sequencer);", ""),
        "a syscall that reads a missing price fails the contract":
            ("(void)cvm_stop(f->w,CVM_WHY_PRICE,CVM_MISSING);", ""),
        "the number of the first block is good enough for a hash":
            ("return cvm_blame(f->w,\"block.number\",CVM_WHY_NO_BLOCK);", "return CVM_OK;"),
        "a curve point with any y is believed": ("|| !below(&out.y,primes+q.curve))", ")"),
        "a curve point with any x is believed":
            ("if (!below(&out.x,primes+q.curve) || !below(&out.y", "if (!below(&out.y"),
        "an address that is no felt is believed": ("|| t.contract.limb[3] >> 59)", ")"),
        "the limit of event keys is fixed": ("rules->max_event_keys,", "50,"),
        "the limit of event data is fixed": ("rules->max_event_data,", "300,"),
        "the number of events is fixed": ("rules->max_events,", "3000,"),
        "the lag of block hashes is fixed": ("lag = f->w->request->rules->block_hash_lag;", "lag = 10;"),
        "the unit of block numbers is fixed": ("b.number%rules->validate_block_unit", "b.number%100"),
        "the unit of block times is fixed": ("b.timestamp%rules->validate_time_unit", "b.timestamp%3600"),
        "calls of __execute__ are always forbidden":
            ("f->w->request->rules->call_execute == CVM_FORBIDDEN", "1"),
        "calls of __execute__ are always allowed":
            ("f->w->request->rules->call_execute == CVM_FORBIDDEN", "0"),
        "validation may always deploy": ("w->request->rules->validate_deploy == CVM_FORBIDDEN", "0"),
        "validation may never deploy": ("w->request->rules->validate_deploy == CVM_FORBIDDEN", "1"),
        "a message to any felt is allowed": ("w->request->rules->any_l1_address == CVM_FORBIDDEN", "0"),
        "a message to any felt is forbidden": ("w->request->rules->any_l1_address == CVM_FORBIDDEN", "1"),
        "a simulated MetaTxV0 looks real": ("info.version.limb[2] = f->tx->version.limb[2];", ""),
        "a silent meta_tx is believed": ("cvm_unanswered(&info.hash);", ""),
        "a silent deploy_address is believed":
            ("cvm_unanswered(&t.contract);", "memset(&t.contract,0,32); t.contract.limb[0] = 9;"),
        "a silent secp is believed": ("memset(&out,0xff,sizeof out);", "memset(&out,0,sizeof out);"),
        "a wrong cell is counted from the first argument": ("at = (size_t)(x-r->x)+(f->image->legacy ? 1 : 2);", "at = (size_t)(x-r->x);"),
        "a wrong cell does not tell its value": ("failure->value = x->as.f;", ";"),
        "an event over a limit does not tell its size": ("w->failure.value.limb[0] = n;", ";"),
        "the refused call does not tell what wanted it": ("t.via = (CvmWord)f->sys;", ""),
        "a transaction that ends forgets the gas of a constructor":
            ("if (t->kind == CVM_CONSTRUCTOR && c->metering == CVM_BY_GAS) f->w->gas_left = a->gas;", ""),
        "a Cairo 1 class becomes one of Cairo 0": ("if (!f->image->legacy && code->image->legacy)", "if (0)"),
        "Keccak counts one round": ("usage->items += rounds;", "usage->items += 1;"),
    },
    "src/state.c": {
        "a silent storage callback is believed":
            ("cvm_unanswered(value);", "memset(value,0,sizeof *value);"),
        "an answer that is no felt is believed":
            ("if (!felt_valid(value)) return cvm_blame(w,name,CVM_WHY_HOST_FAIL);", ""),
        "a refused call has no address": ("r->contract = t->contract;", ""),
        "a refused call has no class": ("r->class_hash = t->class_hash;", ""),
        "a refused call has no selector": ("r->selector = t->selector;", ""),
        "an undeclared class is not named": ("w->failure.value = *hash;", ";"),
    },
    "src/call.c": {
        "a write behind the calldata stops at once": ("    if (s->cap == cap) return 0;", "    return 0;"),
        "a segment grows over the next one": ("    if (s->cap == cap) return 0;", "    if (s->cap >= cap) cap = s->cap+30000;"),
        "a segment grows by one cell too many": ("    if (s->cap == cap) return 0;", "    if (s->cap > cap++) return 0;"),
        "a locked array of Cairo 0 may grow": ("    if (f->image->legacy) f->refused = 1;", ""),
        "only the calldata of Cairo 0 is locked":
            ("    if (f->image->legacy) f->refused = 1;", "    if (f->image->legacy) f->refused |= seg == f->system.seg+1;"),
        "a write with a gap is not refused":
            ("    if (f->refused) return cvm_stop(w,CVM_WHY_VM,CVM_ADDRESS);",
             "    if (f->refused && (s[f->system.seg+1].used <= c->count || s[f->system.seg+1].data[c->count].kind))\n"
             "        return cvm_stop(w,CVM_WHY_VM,CVM_ADDRESS);"),
        "a refused call takes one step more":
            ("    c->own.steps = f->base;", "    if (f->refused) { ++f->done; (void)cvm_count_steps(f); }\n    c->own.steps = f->base;"),
        "a refused array hides the failure before it":
            ("    if (err) {\n        if (!f->image->legacy && cvm_price_missed(f,h))",
             "    if (err && f->refused) return cvm_stop(w,CVM_WHY_VM,CVM_ADDRESS);\n    if (err) {\n        if (!f->image->legacy && cvm_price_missed(f,h))"),
        "the program may grow": ("    if (s[0].used != program_cells(f->image)) return outgrown(f,e);", ""),
        "locked arrays come before the other rules":
            ("    if (!legacy && cvm_price_invented(f))",
             "    if (f->refused) return cvm_stop(w,CVM_WHY_VM,CVM_ADDRESS);\n    if (!legacy && cvm_price_invented(f))"),
        "the program comes after the shape of the return": ("    if (s[0].used != program_cells(f->image))", "    if (!legacy && s[0].used != program_cells(f->image))"),
        "an array that grew has no holes": ("    touch->whole[seg] = 0;", ""),
        "an array that grew was not touched before":
            ("        for (a.off = 0; a.off < s->used; ++a.off) cvm_touch_cell(f->vm,touch,a);", "        ;"),
        "the frame of the caller is memory": ("seg == caller_frame(f) ||\n", "\n"),
        "the execution info may grow":
            (" ||\n             (!f->image->legacy && seg == (long)f->info)) return 0;", ") return 0;"),
        "a value behind a part of the execution info ends the call": ("if (at[1].seg == (long)f->info) return 1;", ""),
        "a class without a pointer to its range checks is refused": ("if (!f->image->legacy && i < e->count) {", "if (0) {"),
        "a Cairo 0 class that grew needs a pointer to its range checks": ("if (!f->image->legacy && i < e->count) {", "if (1) {"),
        "calldata that nobody read is a hole": ("f->machine->touch.whole[n+3] = 1;", ""),
        "a stop without a verdict has the detail of a fault":
            ("w->status == CVM_ENDED && w->fault.kind", "w->fault.kind"),
        "a failed hint is taken for its instruction": (" && !f->vm->hint_failed)", ")"),
        "an instruction is taken for the hint before it": ("    f->vm->hint_failed = 0; ", "    "),
        "an empty result must point to memory": ("!(legacy && SAME(a,b)) &&", ""),
        "a constructor of any name runs":
            ("if (e && code->image->legacy && !cvm_same(&e->selector,&constructor))", "if (0)"),
        "an open function has no error message": ("k <= c->frame_count", "k < 1"),
        "an error message covers the word behind it": ("pc < m->end", "pc <= m->end"),
        "a Cairo 0 class may return in any shape":
            ("if (legacy && !f->refused &&", "if (0 && !f->refused &&"),
        "a call that ended says that its writes count":
            ("for (i = 0; i < w->access_count; ++i) w->accesses[i].undone = 1;", ""),
        "no gas means that the contract ran out of it":
            ("? !w->request->steps : !w->request->gas)", "? !w->request->steps : 0)"),
        "no steps means that they are used up": ("? !w->request->steps :", "? 0 :"),
        "no selector is a selector that the contract lacks":
            ("t->kind != CVM_CONSTRUCTOR && cvm_zero(&t->selector)", "0"),
        "the depth is fixed":
            ("t->kind != CVM_CONSTRUCTOR && depth > rules->max_depth", "t->kind != CVM_CONSTRUCTOR && depth > 50"),
        "the depth of constructors is fixed": ("if (e && depth > rules->max_depth)", "if (e && depth > 50)"),
        "the counter of calls that are metered by steps is fixed":
            ("? rules->steps_call_gas : t->gas", "? 10000000000UL : t->gas"),
        "a call below MetaTxV0 sees the transaction around it":
            ("parent ? parent->tx : w->request->tx", "w->request->tx"),
        "a program that made up a price is judged by how it stops":
            ("if (err && !image->legacy && w->status == CVM_ENDED && cvm_price_invented(f))", "if (0)"),
        "a constructor that is too deep has no selector": ("found.selector = constructor;", ""),
        "the list of open functions is one too short": ("n < CVM_FRAMES", "n+1 < CVM_FRAMES"),
        "a call of one word is not found":
            ("if (!is_call(cvm_read(vm,at)) && (!at.off-- ||", "if ((!at.off-- ||"),
        "a call of two words is not found":
            ("&& (!at.off-- || !is_call(cvm_read(vm,at)))) break;", ") break;"),
        "holes that nobody counted are zero": ("} else c->own.holes = CVM_NOT_COUNTED;", "}"),
        "a machine that was not bound is looked at":
            ("    TRY(bind(f,image,e));",
             "    if (bind(f,image,e)) { (void)show_witness(f,CVM_LIMIT); return CVM_LIMIT; }"),
        "hints behind a nested call are forgotten":
            ("    while (++i < end) TRY(cvm_hint_run(f->vm,h->hints+i,&f->host));", ""),
        "a second syscall at one place is run":
            ("        if (h->hints[k].kind == CVM_SYSCALL) return cvm_stop(f->w,CVM_WHY_HINT,CVM_HINT);",
             "        ;"),
        "calls that are metered by steps have all steps":
            ("return metering == CVM_BY_STEPS && own < all ? own : all;", "(void)own; (void)metering; return all;"),
        "the step around a nested call is not counted":
            ("    TRY(cvm_step(f->vm));\n    ++f->done;", "    TRY(cvm_step(f->vm));"),
        "a machine keeps the class of the last call": ("        f->vm->program = image->program;", ""),
        "a machine keeps the length of the last class": ("    s[0].cap = program_cells(image);", "    if (changed) s[0].cap = program_cells(image);"),
        "a machine keeps the sizes of the last call": ("        changed |= s[i].cap != w->caps[i];", ""),
        "the size of the last builtin is not compared":
            ("        changed |= s[i].cap != w->caps[i];",
             "        if (i != CVM_CONTRACT_BUILTINS+1) changed |= s[i].cap != w->caps[i];"),
        "the first of two calls is all of them": ("    if (w->call_count == 1) {", "    if (w->call_count <= 2) {"),
        "one call has no sum by steps":
            ("if (w->calls[0].metering == CVM_BY_STEPS) out->by_steps = out->total;", "if (0) ;"),
    },
}
FAULTS["src/syscall.c"].update({
    "an array from the code into what lies behind it ends the call":
        ("        if (f->image->legacy) (void)cvm_stop(f->w,CVM_WHY_RETURN,CVM_LIMIT);", ""),
    "an array behind the code begins one cell late":
        ("*data = s->data+(a.off-f->vm->program->count);", "*data = s->data+(a.off-f->vm->program->count)+1;"),
    "steps of nested calls are taken late": ("    f->cut = f->w->spent != spent;", "    (void)spent;"),
    "more gas than the call got is believed":
        ("    if (x[1].as.f.limb[0] > w->calls[f->call].gas_given)\n"
         "        return cvm_stop(w,CVM_WHY_RETURN,CVM_HINT);", ""),
})
FAULTS["src/state.c"].update({
    "the table of accesses has no seed":
        ("    memcpy(&h,w->request->seed,sizeof h);\n    memcpy(&s,w->request->seed+sizeof h,sizeof s);",
         "    h = s = 0;"),
    "half of the seed is ignored": ("    memcpy(&s,w->request->seed+sizeof h,sizeof s);", "    s = 0;"),
})
FAULTS["src/rules.c"]["an argument a little over the largest felt is accepted"] = (
    "if ((r->args[i].limb[3] >> 59) &&", "if ((r->args[i].limb[3] >> 60) &&")
FAULTS["src/store.c"] = {
    "what a class wrote is still there in the next call":
        ("            memset(s->data + (i ? initial : 0),0,(s->used-initial)*sizeof *s->data);",
         "            memset(s->data + (i ? initial : 0),0,(s->used-initial-(s->used > initial+1))*sizeof *s->data);"),
    "a segment is as wide in the next call":
        ("            if (i >= first_plain && s->cap != plain_cells) s->cap = plain_cells;", ""),
    "a full segment is not named": ("return FULL(v,a.seg);", "return CVM_LIMIT;"),
    "nothing has room behind an array": ("if (!v->grow || !v->grow(", "if (1 || !v->grow("),
    "a full segment is forgotten when it is asked for": ("v->grow(v->grow_context,*v->full)", "v->grow(v->grow_context,1)"),
    "a segment that grew is still the full one": ("    *v->full = CVM_FULL_NOTHING;        /* a later", "    /* a later"),
    "a value a little over the largest felt is written":
        ("((x->as.f.limb[3] >> 59) &&", "((x->as.f.limb[3] >> 60) &&"),
    "a segment is still a builtin in the next call": ("            s->builtin = CVM_NONE;", ""),
    "a segment is still an arena in the next call": ("            s->arena_info = 0;", ""),
    "dictionaries are still there in the next call":
        ("    cvm_dict_clear(v);\n    v->point_index", "    v->point_index"),
    "BLAKE2s steps count for the next call": ("    v->blakes = 0;", ""),
}
FAULTS["src/legacy.c"] = {
    "a hint of Cairo 0 has no room behind an array": ("TRY_ROOM(v,cvm_write(v,at,a));", "TRY(cvm_write(v,at,a));"),
    "a write behind an array is not done again":
        ("TRY_ROOM(v,cvm_write(v,at,a));",
         "{ CvmError e = cvm_write(v,at,a); if (e && (e != CVM_LIMIT || !cvm_room(v))) return e; }"),
    "an unknown hint is accepted":
        ('if ((unsigned)h->kind >= sizeof arity) return "unknown Cairo 0 hint";',
         'if ((unsigned)h->kind >= sizeof arity) { row->kind = CVM_NO_HINT; return NULL; }'),
    "an expression that nobody resolved is accepted":
        ("if ((r->kind != CVM_DEREF && r->kind != CVM_DOUBLE) ||", "if (0 ||"),
    "a later signature replaces the first": ("if (p->given) return CVM_OK;", ""),
    "a hint without its range check builtin runs":
        ("kind == CVM_LEGACY_DIVREM || kind == CVM_LEGACY_POSITIVE) && !has_range_check(f))",
         "0) && !has_range_check(f))"),
    "signed division truncates toward zero":
        ("if (negative && !cvm_zero(&r))", "if (0 && negative && !cvm_zero(&r))"),
    "signed division refuses minus bound":
        ("if (less(&bound,&q)) return CVM_ASSERT;", "if (negative ? !less(&q,&bound) : less(&bound,&q)) return CVM_ASSERT;"),
    "signed division refuses plus bound":
        ("if (less(&bound,&q)) return CVM_ASSERT;", "if (negative ? less(&bound,&q) : !less(&q,&bound)) return CVM_ASSERT;"),
    "signed division accepts any quotient": ("if (less(&bound,&q)) return CVM_ASSERT;", ""),
    "signed division writes the remainder of a refused quotient":
        ("    if (less(&bound,&q)) return CVM_ASSERT;",
         "    TRY(resolve(v,refs+3,&at));\n    TRY(put(v,at,&r));\n    if (less(&bound,&q)) return CVM_ASSERT;"),
    "a quotient of any size is accepted":
        ("if (y.limb[3] || y.limb[2] || y.limb[1] > (1UL<<59)+17 ||\n            (y.limb[1] == (1UL<<59)+17 && y.limb[0]) ||",
         "if ("),
    "the largest divisor is one too large": ("(y.limb[1] == (1UL<<59)+17 && y.limb[0])", "0"),
    "the largest divisor is refused": ("(y.limb[1] == (1UL<<59)+17 && y.limb[0])", "y.limb[1] == (1UL<<59)+17"),
    "the places of error messages are lost": ("c->message_count = message_count;", "c->message_count = 0;"),
}
FAULTS["src/specialize.h"] = {
    "an indirect step forgets a stack target":
        ("if (a.seg == 1) marks[a.off] = 1;", "if (a.seg == 1) (void)0;"),
    "an indirect step counts a repeated external target twice":
        ("touch->count[a.seg] += !*seen;", "++touch->count[a.seg];"),
    "the fast loop judges a signature at the end":
        ("if (v->sign_at_write && t->builtin == CVM_ECDSA) return 0;", ""),
    "a short sum forgets the first carry": ("    x[1] = a->as.f.limb[1] + c;", "    x[1] = a->as.f.limb[1];"),
    "a short sum forgets a carry of the carry": ("    c = x[1] < c;", "    c = 0;"),
    "a short sum forgets the second carry": ("    c += x[1] < b->as.f.limb[1];", ""),
    "a short sum forgets the last carry": ("    x[3] = c + (x[2] < b->as.f.limb[2]);", "    x[3] = 0;"),
    "a short sum is not compared to the end": (" | (x[3] ^ dst->as.f.limb[3])", ""),
    "a short sum is given to an input that is too long":
        (" ||\n        (a->as.f.limb[3] | b->as.f.limb[3]))", ")"),
    "a short sum is believed whatever stands there":
        ("if (dst->kind != CVM_FELT || (", "if (dst->kind == CVM_FELT && ("),
    "a short sum is written while a run is only checked":
        ("        if (v->assigned_only) return 0;\n        dst->kind = CVM_FELT;", "        dst->kind = CVM_FELT;"),
    "a new cell lies behind the used ones": ("        if (k >= s->used) s->used = k+1;\n    }\n    v->r.pc.off += width;", "    }\n    v->r.pc.off += width;"),
    "a deduced cell lies behind the used ones": ("    if (fresh && fresh >= s->data+s->used) s->used = (size_t)(fresh-s->data)+1;", ""),
}
FAULTS["src/hints.c"] = {
    "a witness shift ignores the low word of its multiplier":
        ("if (x->limb[0] | x->limb[3]) return 0;", "if (x->limb[3]) return 0;"),
    "a comparison on FP supplies a branch on AP":
        ("z->insn.dst_fp == first->out[0].fp && z->insn.dst == first->out[0].offset",
         "z->insn.dst == first->out[0].offset"),
    "a packed AP source omits prior advances":
        ("128-back+((kind & PUSH_FP) ? 0 : n)", "128-back"),
    "a prepared syscall forgets its pointer adjustment":
        ("a->off += arg->imm.limb[0];", ""),
    "a prepared calculation bypasses an intervening hint":
        ("if (n && h->ops[pc] >= OP_HINT) break;", ""),
    "a periodic append bypasses an intervening hint":
        ("h->bounds[pc] == h->bounds[pc+p->plan[pc].argument]",
         "h->bounds[pc] <= h->bounds[pc+p->plan[pc].argument]"),
    "a pair that one hint writes is judged at the end":
        ("if (v->sign_at_write) for (i = 0; i < n; ++i) TRY(cvm_signed(v,at[i],out+i));", ""),
    "a long table of hints begins an instruction early":
        ("        h->bounds[i] = (unsigned)j;", "        h->bounds[i] = (unsigned)j+(n > 65535 && j < n && rows[j].pc == i+1);"),
    "the hint behind 65,535 others is lost":
        ("        h->bounds[i] = (unsigned)j;", "        h->bounds[i] = (unsigned short)j;"),
    "a hint has no room behind an array": ("TRY_ROOM(v,cvm_check(v,at[i],out+i));", "TRY(cvm_check(v,at[i],out+i));"),
    "a circuit has no room behind an array": ("TRY_ROOM(v,cvm_eval_circuit(", "TRY(cvm_eval_circuit("),
}
FAULTS["examples/revert_text.c"] = {
    "a text lacks the words of the class": ("if (c->message) t.bad = 1;", ""),
    "a delegate call has the text of a call": ("c->via == CVM_SYS_DELEGATE_CALL ||", ""),
}
FAULTS["src/dict.c"] = {
    "a new dictionary has no room behind an array": ("TRY_ROOM(v, cvm_write(v, dst, base));", "TRY(cvm_write(v, dst, base));"),
    "a dictionary that finds no room is counted":
        ("    TRY_ROOM(v, cvm_write(v, dst, base));", "    ++host->next_segment;\n    TRY_ROOM(v, cvm_write(v, dst, base));\n    --host->next_segment;"),
    "the index of an access has no room behind an array":
        ("TRY_ROOM(v, cvm_write(v, dst, number(a->index)));", "TRY(cvm_write(v, dst, number(a->index)));"),
    "a dictionary without a segment names no limit":
        ("return FULL(v,CVM_FULL_SEGMENTS);", "return CVM_LIMIT;"),
    "a remembered key is that of another dictionary":
        ("if (d->recent[i].owner == t) {", "if (d->recent[i].owner) {"),
    "a remembered key is one with the same low word":
        ("        if (!compare(key,&n->key)) return n;\n", "        return n;\n"),
    "a reset leaves the remembered keys":
        ("    if (d->used) memset(d->recent,0,sizeof d->recent);\n", ""),
}
FAULTS["src/circuit.c"] = {
    "a circuit with too many gates names no limit":
        ("muls > v->circuit_cap-adds)\n        return FULL(v,CVM_FULL_GATES);",
         "muls > v->circuit_cap-adds)\n        return CVM_LIMIT;"),
    "a gate behind an array cannot be undone":
        ("    if (status) rollback(&c);", "    if (status && status != CVM_LIMIT) rollback(&c);"),
}
FAULTS["src/proof.c"] = {
    "the end step has no row": ("    trace[*n] = last;", ""),
    "the end step is not counted": ("q.steps = n+1;", "q.steps = n;"),
    "a run that is one row short is accepted": ("if (*n == limit || !SAME", "if (!SAME"),
    "a program without an end loop is accepted":
        ("!FITS_WORD(code[1].as.f) || code[1].as.f.limb[0]) return CVM_INSTRUCTION;",
         "0) return CVM_INSTRUCTION;"),
    "a failed run leaves the last result": ("    memset(out,0,sizeof *out);\n", ""),
    "a failed run has public cells": ("!count || !run->steps ||", "!count ||"),
    "missing outputs stay missing": ("trace,fast,1,&runner", "trace,fast,0,&runner"),
    "an instruction that Cairo lacks is accepted": ("    v->strict_v4 = 1;", ""),
    "the caller's choice of instructions is lost": ("    v->strict_v4 = strict;", ""),
    "a machine without modulo builtins is accepted": ("!cfg->modular || ", ""),
    "any layout is accepted":
        ("if (!cfg->modular || (strcmp(cfg->layout,\"all_cairo_stwo\") &&\n"
         "                          strcmp(cfg->layout,\"stwo_no_ecop\")))", "if (!cfg->modular)"),
    "a builtin that the layout lacks is dropped": ("cfg->allow_missing || v->assigned_only", "v->assigned_only"),
    "a run without the entry for proofs is accepted": ("!cfg->proof || ", ""),
    "eight instances are enough": ("for (n = 16;", "for (n = 8;"),
    "a full power of two is doubled": ("n < used/width;", "n <= used/width;"),
    "instances are not rounded": ("n < used/width; n *= 2)", "n < used/width; ++n)"),
    "a builtin without use gets cells": ("if (!used || ", "if ("),
    "the output is rounded": ("kind == CVM_NONE || kind == CVM_OUTPUT", "kind == CVM_NONE"),
    "the builtin pointers of main are not public": ("run->return_base,run->return_end", "run->return_end,run->return_end"),
    "the output is not public": ("    (void)cells_of(cells,2,0,run->output);", ""),
    "the start of the stack lacks a builtin": ("q.start = 2+cfg->count;", "q.start = 1+cfg->count;"),
    "public cells are written over the end": ("if (room < *count)", "if (room+1 < *count)"),
}
FAULTS["src/runner.c"] = {
    "missing outputs are only checked": ("settle ? cvm_complete", "0 ? cvm_complete"),
    "the stop pointer of a builtin is not compared":
        ("got.kind != CVM_PTR || !SAME(got.as.p,stops[seg-2])", "got.kind != CVM_PTR"),
}
FAULTS["src/builtin.c"] = {
    "a check of outputs writes them": ("return settle(v,seg,stop,0);", "return settle(v,seg,stop,1);"),
    "only holes before the last cell are filled":
        ("            if (s->used-base < l.width) s->used = base+l.width;\n", ""),
    "outputs are written past the end": ("            if (s->cap-base < l.width) return FULL(v,seg);\n", ""),
    "a missing output becomes the first one":
        ("            x.as.f = out[i-l.inputs];\n            if (!s->data[base+i].kind) s->data",
         "            x.as.f = out[s->data[base+i].kind ? i-l.inputs : 0];\n            if (!s->data[base+i].kind) s->data"),
    "a false output is accepted": ("if (!cvm_equal(s->data+base+i, &x)) return CVM_BUILTIN;", ""),
    "a pair needs no signature": ("if (a.off/2 >= v->signed_count) return CVM_BUILTIN;",
                                  "if (a.off/2 >= v->signed_count) return CVM_OK;"),
    "a bad signature is accepted": ("if (p->good) return CVM_OK;", "return CVM_OK;"),
    "a message that is no felt is accepted":
        ("if (message->kind != CVM_FELT) return CVM_BUILTIN;", "if (message->kind != CVM_FELT) return CVM_OK;"),
    "half a pair is accepted":
        ("if (base+1 >= s->used || !s->data[base].kind || !s->data[base+1].kind)\n                return CVM_MISSING;",
         "if (base+1 >= s->used || !s->data[base].kind || !s->data[base+1].kind) continue;"),
}
# These need lanes, see blake_batch.h.
FAULTS["src/opcode.c"] = {
    "joined steps ignore the end of the steps":
        ("    if (budget > CVM_BLAKE_WIDTH) budget = CVM_BLAKE_WIDTH;",
         "    budget = budget+1 > CVM_BLAKE_WIDTH ? CVM_BLAKE_WIDTH : budget+1;"),
    "joined steps run over the stop address":
        ("    if (stop && !stop->seg && stop->off >= pc && stop->off-pc < budget) budget = stop->off-pc;", ""),
    "joined steps run over a hint": ("        if (hints && n && hints->ops[pc+n] >= OP_HINT) break;", ""),
    "a chain is taken for independent steps": ("            chain = 1;", "            ;"),
    "joined steps write over what is there": ("if (out->builtin || off < out->used) break;", "if (out->builtin) break;"),
    "joined steps write past the end":
        ("        if (off >= out->cap || out->cap-off < 8) break;", "        if (off >= out->cap) break;"),
    "joined steps count as one": ("    v->blakes += n;", "    ++v->blakes;"),
    "a digest over another one is no conflict":
        ("                   x->as.f.limb[0] != h[i]) return CVM_CONFLICT;",
         "                   (x->as.f.limb[0] != h[i] && 0)) return CVM_CONFLICT;"),
}
FAULTS["src/copy_limit.h"] = {
    "copies that run together run over the stop address": ("    if (halt <= pc) return count;", "    return count;"),
    "constants that are copied together stop too late": ("        distance /= 2;", ""),
}
FAULTS["src/class_loop.h"] = {
    "prepared arithmetic and appends leave no trace rows after the first":
        ("                else if (rows && i > 1) run_rows(plan,rows+n,i-1,pc,ap,fp);\n", ""),
    "a row after an immediate in a prepared run has the PC of a shorter step":
        ("        pc += 1+(d->source & 1);", "        ++pc;"),
    "the rows of a prepared run all have the AP of the first one":
        ("        ap += d->ap > 1; ", "        "),
    "a witness with only a high word is treated as zero":
        ("if (!(lo | hi)) { *out = *a; return 1; }", "if (!lo) { *out = *a; return 1; }"),
    "the 123-bit witness shift drops the low carry":
        ("out->limb[2] = (lo >> 5) + (hi << 59);", "out->limb[2] = hi << 59;"),
    "the 128-bit witness shift admits a 124-bit factor":
        ("shift == 128 && !(hi >> 59)", "shift == 128 && !(hi >> 60)"),
    "the third range witness crosses the stop":
        ("halt-pc >= 3 && t->cap-at.off >= 3", "t->cap-at.off >= 3"),
    "the last range witness loses its stack mark":
        ("                        marks[w] = 1;", ""),
    "the third range witness skips the 128-bit bound":
        ("mem[w].as.f.limb[2] | mem[w].as.f.limb[3]", "0"),
    "a prepared calculation runs over the stop":
        ("step < n && pc != halt", "step < n"),
    "a prepared calculation ignores a failed equality":
        ("if (!cvm_felt_equal(&result,&dst->as.f)) break;", ""),
    "a prepared calculation forgets the destination":
        ("            marks[k] = 1;\n        }\n        pc += 1+", "        }\n        pc += 1+"),
    "a comparison on a sum excludes equality":
        ("quick_order(&h->args[0].imm,&sum,h->kind == CVM_LE)", "quick_order(&h->args[0].imm,&sum,0)"),
    "a short call steps past its target stop":
        ("n+1 < budget && z->argument != halt", "n+1 < budget"),
    "a short call steps past the budget":
        ("n+1 < budget && z->argument != halt", "z->argument != halt"),
    "a paired adjustment runs without its frame":
        ("            if (ap < s->used || ap >= s->cap || !cvm_frame_ready(s,fp)) goto equation;\ntested:",
         "            if (ap < s->used || ap >= s->cap) goto equation;\ntested:"),
    "a paired adjustment runs over the branch stop":
        ("if (n+1 < budget && pc != halt) {", "if (n+1 < budget) {"),
    "a paired adjustment runs over the budget":
        ("if (n+1 < budget && pc != halt) {", "if (pc != halt) {"),
    "a paired adjustment reports the previous PC for its second row":
        ("} else if (rows) rows[n] = v->r;", "} else if (rows) { rows[n] = v->r; rows[n].pc.off -= 2; }"),
    "a paired adjustment forgets its input":
        ("marks[ap] = marks[i] = 1;", "marks[ap] = 1;"),
    "a paired adjustment forgets a step that is no hole":
        ("                    marks[fp-1] = 1;\n                    ++omit;\n                } else if (rows) rows[n]",
         "                    marks[fp-1] = 1;\n                } else if (rows) rows[n]"),
    "a short call forgets its frame":
        ("    if (marks) marks[ap] = marks[ap+1] = 1;\n    if (!both)", "    if (marks) marks[ap] = 1;\n    if (!both)"),
    "a comparison branch forgets its predicate":
        ("marks[v->r.fp-1] = 1;\n        marks[i] = 1;", "marks[v->r.fp-1] = 1;"),
    "a successful arithmetic append forgets its input":
        ("marks[i] = 1;\n                        if (d->source != 1)", "if (d->source != 1)"),
    "a committed copy range is one slot short":
        ("                    memset(marks+ap,1,i);", "                    memset(marks+ap,1,i-1);"),
    "a repeated period loses its committed tail":
        ("memcpy(mem+ap+i,mem+ap,chunk*sizeof *mem);", "memset(mem+ap+i,0,chunk*sizeof *mem);"),
    "a packed run marks a dummy frame slot even for pure adjustments":
        ("if (marks && !only_adjustments) marks[fp-1] = 1;", "if (marks) marks[fp-1] = 1;"),
    "a packed append counts the last immediate as another instruction":
        ("pc+i+(push[i-1].code >> 3);", "pc+i;"),
    "a prepared append forgets its last destination mark":
        ("memset(marks+v->r.ap,1,i);", "memset(marks+v->r.ap,1,i-1);"),
    "copies that run together leave no registers behind":
        ("                    rows[n+j].ap = ap+j;", "                    rows[n+j].ap = ap;"),
    "copies that run together count as one":
        ("                    rows[n+j].fp = fp;\n                }\n                n += i-1;",
         "                    rows[n+j].fp = fp;\n                }"),
    "joined steps leave no registers behind":
        ("                    if (rows) group_rows(p,rows+(n-omit),rows[n-omit],i);\n#endif\n                    n +=",
         "#endif\n                    n +="),
    "generated code leaves no registers behind":
        ("                if (rows) group_rows(p,rows+(n-omit),rows[n-omit],i);\n#endif\n                n +=",
         "#endif\n                n +="),
    "appends that run together write one row again and again": ("                    ++row;\n", ""),
    "a row of an append has the AP of the first one":
        ("                    row->ap = ap;\n", "                    row->ap = v->r.ap;\n"),
    "a row of an append has the PC of the first one":
        ("                    row->pc.off = pc;\n", "                    row->pc.off = v->r.pc.off;\n"),
    "a row of an append has no FP": ("                    row->fp = fp;\n", "                    row->fp = 0;\n"),
    "a group has a wrong row inside": ("        if (z->insn.ap == 2) ++r.ap;", "        if (z->insn.ap == 2) r.ap += 2;"),
    "a group forgets the length of a constant": ("r.pc.off += 1+(z->insn.source == 1);", "++r.pc.off;"),
    "a group forgets the jump of AP": ("        else if (z->kind == CVM_ADVANCE) r.ap += z->argument;\n", ""),
    "a group has one row too few":
        ("        *rows++ = r;\n        if (!--n) return;", "        if (!--n) return;\n        *rows++ = r;"),
    "a group has a row after its last step":
        ("        if (!--n) return;", "        if (!--n) { *rows = r; return; }"),
    "a deferred instruction keeps the AP from before a preceding append":
        ("        if (marks) rows[n-omit] = v->r;\n#endif\n        err = cvm_execute(v,d);",
         "        if (marks) { rows[n-omit] = v->r; --rows[n-omit].ap; }\n#endif\n        err = cvm_execute(v,d);"),
    "a row has the registers from before a system call":
        ("                if (rows && !marks && h->hints[i].kind == CVM_SYSCALL)\n                    rows[n-omit] = v->r;\n", ""),
}
FAULTS["src/plan.c"] = {
    "a plan drops the high half of a constant": (" && p->image[i+1].as.f.limb[0] <= UINT_MAX", ""),
    "a plan drops the high half of a target": (" || to.limb[0] > UINT_MAX", ""),
}
FAULTS["src/cpu.c"] = {
    "a group has one row": ("                    if (n > 1) group_rows(v->program,trace+completed,old,n);\n", ""),
    "equal appends run over the stop address": ("stop && !stop->seg ? stop->off : (size_t)-1,", "(size_t)-1,"),
    "equal appends run over a hint": ("if (!h && plan->argument > 1)", "if (plan->argument > 1)"),
    "generated code runs past the budget":
        ("v->module->dispatch(v,budget-completed,stop,h)", "v->module->dispatch(v,budget-completed+1,stop,h)"),
}
FAULTS["src/cache.c"] = {
    "a permutation is found by two of its inputs":
        ("!memcmp(in,p->input,sizeof p->input)", "!memcmp(in,p->input,2*sizeof *p->input)"),
    "a permutation is found where nobody wrote one": ("cache->perm_tags[i] == cache->generation &&", ""),
}
# Their answers were recorded from another implementation. They come first: what they
# notice is a mistake because the reference says so, not because we do.
RECORDED = ("edges", "starknet", "play", "writes")
TESTS = {"edges": ["tests/edges.c"]}
for name in RECORDED[1:]:
    TESTS[name] = [f"tests/{name}.c", "examples/read_class.c", "examples/revert_text.c"]
for name in ("given", "calls"):
    TESTS[name] = [f"tests/{name}.c", "tests/contract.c", "tests/shown.c"]
TESTS["calls"].append("examples/revert_text.c")
TESTS["legacy"] = ["tests/legacy.c", "examples/revert_text.c"]
TESTS["syscalls"] = ["tests/syscalls.c", "bench/contracts/window_meter.c", "tests/contract.c", "tests/shown.c", "examples/revert_text.c"]
for name in ("store", "full", "steps", "proof", "cache", "paths"):
    TESTS[name] = [f"tests/{name}.c"]
# A rule that is wrong by one, or that was wrong here once. ../tests/edges/README.md
LIMITS = {
    "src/hints.c": {
        "an inverse of 256 bits without an answer fails the contract": ("if (!mask) return CVM_HINT;", "if (!mask) return CVM_MATH;"),
        "a split by zero fails the contract": ("return h->kind == CVM_SPLIT ? CVM_HINT : CVM_MATH;", "return CVM_MATH;"),
        "less than is less or equal": ("out[0].as.f.limb[0] = cmp(in,in+1) < 0;", "out[0].as.f.limb[0] = cmp(in,in+1) <= 0;"),
    },
    "src/circuit.c": {
        "a circuit modulo 1 fails the contract":
            ("is_one(&c->modulus)) return CVM_HINT;", "is_one(&c->modulus)) return CVM_MATH;"),
        "a gate without inputs fails the contract": ("if (i < adds) return CVM_HINT;", "if (i < adds) return CVM_MISSING;"),
    },
    "src/call.c": {
        "an instruction that only new versions refuse fails the contract":
            ("if (err == CVM_INSTRUCTION && !f->vm->hint_failed && cvm_open_instruction(f->vm))", "if (0)"),
    },
    "src/legacy.c": {
        "a value at an open limit fails the contract":
            ("return less(limit,x) ? CVM_ASSERT : CVM_HINT;", "return CVM_ASSERT;"),
        "a value over a limit is left open": ("return less(limit,x) ? CVM_ASSERT : CVM_HINT;", "return CVM_HINT;"),
        "ten is less than ten": ("x.limb[0] >= 10)", "x.limb[0] > 10)"),
        "equal is not less or equal": ("return bit(v,ap,less(&y,&x));", "return bit(v,ap,!less(&x,&y));"),
        "equal is less than": ("return less(&x,&y) ? CVM_OK : CVM_ASSERT;", "return !less(&y,&x) ? CVM_OK : CVM_ASSERT;"),
    },
    "src/builtin.c": {
        "a range check of 96 bits allows 97": ("x->as.f.limb[1] >> 32)", "x->as.f.limb[1] >> 33)"),
        "bitwise allows 252 bits": ("(in[0].limb[3] | in[1].limb[3]) >> 59)", "(in[0].limb[3] | in[1].limb[3]) >> 60)"),
        "an input of the largest size that nobody used is accepted":
            ("if ((in[0].limb[3] | in[1].limb[3]) >> 59) return CVM_BUILTIN;", ""),
        "a pointer that nobody used fails the contract": ("if (e == CVM_MISSING && !fill && unanswered(s,base)) {", "if (0) {"),
        "Keccak refuses 200 bits": ("(in[i].limb[3] >> 8)", "(in[i].limb[3] >> 7)"),
    },
    "src/syscall.c": {
        "an address has 252 bits": ("good = !(v->limb[3] >> 59);", "good = !(v->limb[3] >> 60);"),
        "a flag may be 2": ("good = FITS_WORD(*v) && v->limb[0] < 2;", "good = FITS_WORD(*v) && v->limb[0] <= 2;"),
        "half a number has 129 bits": ("good = !(v->limb[3] | v->limb[2]);", "good = !(v->limb[3] | v->limb[2] >> 1);"),
        "an L1 address has 161 bits": ("(x->limb[3] || x->limb[2] >> 32))", "(x->limb[3] || x->limb[2] >> 33))"),
        "one event more than the rules allow": ("if (n <= most) return CVM_OK;", "if (n <= most+1) return CVM_OK;"),
        "one event less than the rules allow": ("if (n <= most) return CVM_OK;", "if (n < most) return CVM_OK;"),
        "a block hash one block too new": ("number > now-lag)", "number > now-lag+1)"),
        "a block hash one block too old": ("number > now-lag)", "number >= now-lag)"),
        "calls one deeper than the rules allow":
            ("depth == f->w->request->rules->max_depth;", "depth == f->w->request->rules->max_depth+1;"),
    },
}
# Noticed only by tests that we wrote. Not for a rule of the VM: record a case of it.
OWN = {
    "What a caller of this library gives, forgets or answers. Starknet's own code has no such interface": """
a missing price is written as zero
a hint at a missing price fails the contract
Blake at a missing price fails the contract
zero is accepted in the rules
a builtin price of any size is accepted
unknown flags of a class are accepted
an address of zero is accepted
a Cairo 0 class is metered by gas
no mode means execute
an argument a little over the largest felt is accepted
a default view may have a hash
an empty list is shown as zeros
an old transaction gets pointers
any version is accepted
version 3 without bounds is accepted
a chain id of zero is accepted
an element of a list that is no felt is accepted
only the first element of a list is checked
a bound that is no felt is accepted
a fee in version 3 is accepted
a syscall that reads a missing price fails the contract
the number of the first block is good enough for a hash
a curve point with any y is believed
a curve point with any x is believed
an address that is no felt is believed
the limit of event keys is fixed
the limit of event data is fixed
the number of events is fixed
the lag of block hashes is fixed
the unit of block numbers is fixed
the unit of block times is fixed
validation may never deploy
a message to any felt is forbidden
a silent meta_tx is believed
a silent deploy_address is believed
a silent secp is believed
a silent storage callback is believed
an answer that is no felt is believed
no gas means that the contract ran out of it
no steps means that they are used up
no selector is a selector that the contract lacks
the depth is fixed
the depth of constructors is fixed
the counter of calls that are metered by steps is fixed
a value a little over the largest felt is written
""",
    "What the receipt adds for the caller. Starknet tells less": """
a wrong cell is counted from the first argument
a stop without a verdict has the detail of a fault
a failed hint is taken for its instruction
a call that ended says that its writes count
a constructor that is too deep has no selector
a call of one word is not found
""",
    "No compiler makes such a class, so there is no verdict, whatever the reference would say": """
a jump into the prices fails the contract
a program makes up a price
more gas than the call got is believed
a class without a pointer to its range checks is refused
a program that made up a price is judged by how it stops
a second syscall at one place is run
an unknown hint is accepted
an expression that nobody resolved is accepted
""",
    "Memory, tables and what a worker keeps for the next call. The reference has none of it": """
refused rules are remembered as good
the table of accesses has no seed
half of the seed is ignored
a segment grows by one cell too many
a machine that was not bound is looked at
a machine keeps the sizes of the last call
the size of the last builtin is not compared
a segment is as wide in the next call
a segment that grew is still the full one
a segment is still an arena in the next call
the hint behind 65,535 others is lost
a circuit has no room behind an array
a new dictionary has no room behind an array
a dictionary that finds no room is counted
the index of an access has no room behind an array
a dictionary without a segment names no limit
a remembered key is one with the same low word
a circuit with too many gates names no limit
a gate behind an array cannot be undone
a permutation is found by two of its inputs
a permutation is found where nobody wrote one
""",
    "Steps that run together are compared with the same steps one by one, and those with the reference": """
a short sum forgets a carry of the carry
a short sum forgets the second carry
a short sum forgets the last carry
a short sum is not compared to the end
a short sum is believed whatever stands there
a short sum is written while a run is only checked
a long table of hints begins an instruction early
joined steps ignore the end of the steps
joined steps run over the stop address
joined steps run over a hint
a chain is taken for independent steps
joined steps write over what is there
joined steps write past the end
joined steps count as one
copies that run together run over the stop address
a short call steps past its target stop
constants that are copied together stop too late
a short call steps past the budget
a paired adjustment runs without its frame
a paired adjustment runs over the branch stop
a paired adjustment runs over the budget
a paired adjustment reports the previous PC for its second row
a paired adjustment forgets its input
a successful arithmetic append forgets its input
a committed copy range is one slot short
copies that run together leave no registers behind
joined steps leave no registers behind
generated code leaves no registers behind
a group has a wrong row inside
a group forgets the length of a constant
a group has one row too few
a group forgets the jump of AP
a group has a row after its last step
a deferred instruction keeps the AP from before a preceding append
a group has one row
a row has the registers from before a system call
equal appends run over the stop address
an indirect step forgets a stack target
a witness shift ignores the low word of its multiplier
a comparison on FP supplies a branch on AP
a prepared calculation bypasses an intervening hint
a periodic append bypasses an intervening hint
a witness with only a high word is treated as zero
the 123-bit witness shift drops the low carry
the 128-bit witness shift admits a 124-bit factor
the third range witness crosses the stop
the last range witness loses its stack mark
the third range witness skips the 128-bit bound
a prepared calculation runs over the stop
a prepared calculation ignores a failed equality
a comparison on a sum excludes equality
a repeated period loses its committed tail
a packed run marks a dummy frame slot even for pure adjustments
equal appends run over a hint
generated code runs past the budget
""",
    "make check-proof-rust compares whole runs with cairo-vm 4.0.0, and plants differences": """
the end step has no row
the end step is not counted
a run that is one row short is accepted
a program without an end loop is accepted
a failed run leaves the last result
a failed run has public cells
missing outputs stay missing
an instruction that Cairo lacks is accepted
the caller's choice of instructions is lost
a machine without modulo builtins is accepted
any layout is accepted
a builtin that the layout lacks is dropped
a run without the entry for proofs is accepted
eight instances are enough
a full power of two is doubled
instances are not rounded
a builtin without use gets cells
the output is rounded
the builtin pointers of main are not public
the output is not public
the start of the stack lacks a builtin
public cells are written over the end
missing outputs are only checked
the stop pointer of a builtin is not compared
only holes before the last cell are filled
outputs are written past the end
a missing output becomes the first one
""",
    "Which of two failures comes first, or what is in memory after one. The verdict is the same": """
signed division writes the remainder of a refused quotient
a pair that one hint writes is judged at the end
""",
    "Compilers put a call alone at its instruction, here another hint stands behind it": """
hints behind a nested call are forgotten
""",
}
for file, limits in LIMITS.items():
    FAULTS.setdefault(file, {}).update(limits)

# make writes the generated code. It is compiled with the planted headers.
GENERATED = ["cvm_pair.c", "cvm_block.c", "cvm_mixed.c"]
TESTS["aot"] = ["tests/aot.c", *(f"tests/{name}" for name in GENERATED)]
TESTS["engine"] = ["tests/engine.c", "tests/contract.c", "tests/shown.c", "examples/revert_text.c"]


def compile_c(out, args, root):
    subprocess.run([*CC, *FLAGS, *args, "-o", str(out)], cwd=root, check=True)


def users(root, header):
    """The C files that include a header, also through another one."""
    found = {header}
    while True:
        more = {f.name for f in (root/"src").iterdir()
                if any(f'"{name}"' in f.read_text() for name in found if name.endswith(".h"))}
        if more <= found:
            return found
        found |= more


def build(root, changed):
    """The objects of the library, after a change of one file."""
    objects = []
    changed = users(root, Path(changed).name) if changed.endswith(".h") else {Path(changed).name}
    for source in sorted((root/"src").glob("*.c")):
        out = root/"o"/f"{source.stem}.o"
        if not out.exists() or source.name in changed:
            compile_c(out, ["-c", str(source)], root)
        objects.append(str(out))
    return objects


def fails(root, changed):
    """The first test that notices what is now in root, or None."""
    objects = build(root, changed)
    for name, sources in TESTS.items():
        compile_c(root/name, [*sources, *objects], root)
        command = {"edges": [sys.executable, "-B", str(ROOT/"tests/edges.py")],
                   "starknet": [sys.executable, "-B", str(ROOT/"tests/starknet.py"), str(root/name)],
                   "play": [sys.executable, "-B", str(ROOT/"tests/play.py")],
                   "writes": [sys.executable, "-B", str(ROOT/"tests/writes.py")]}.get(name, [root/name])
        built = {"EDGES": str(root/"edges"), "PLAY": str(root/"play"), "WRITES": str(root/"writes")}
        sink = subprocess.DEVNULL if changed else None      # say why the tests fail without a fault
        if subprocess.run(command, env={**os.environ, **built}, stdout=sink, stderr=sink).returncode:
            return name
    return None


def plant(jobs, tell):
    """Take one fault after the other, in a copy of its own."""
    with TemporaryDirectory() as tmp:
        root = Path(tmp)
        for part in ("include", "src", "examples", "tests", "bench/contracts"):
            shutil.copytree(ROOT/part, root/part, ignore=shutil.ignore_patterns("starknet", "vectors", "*.json", "answers.txt"))
        (root/"o").mkdir()
        for name in GENERATED:
            shutil.copy(ROOT/"build"/name, root/"tests")
        with (root/"tests/legacy_cases.h").open("w") as out:
            subprocess.run([sys.executable, "-B", str(ROOT/"tests/legacy/compile.py")], stdout=out, check=True)
        found = fails(root, "")
        if found:
            raise SystemExit(f"{found} fails without a planted fault")
        changed = ""
        while True:
            try:
                file, fault, old, new = jobs.pop(0)
            except IndexError:
                return
            if changed and changed != file:
                shutil.copy(ROOT/changed, root/changed)
                build(root, changed)
            (root/file).write_text((ROOT/file).read_text().replace(old, new))
            changed = file
            tell(file, fault, fails(root, file))


def judge(noticed):
    """What is wrong with the tests, or with the lists here."""
    own = {fault: why for why, names in OWN.items() for fault in names.strip().splitlines()}
    for (file, fault), test in noticed.items():
        why = own.pop(fault, None)
        if not test:
            yield f"no test noticed: {fault}"
        elif test not in RECORDED and not why:
            yield f"only {test} noticed, a test of our own: {fault}. Ask the reference, or give a reason in OWN"
        elif test in RECORDED and why:
            yield f"{test} noticed, so OWN need not name it: {fault}"
        if why and fault in LIMITS.get(file, {}):
            yield f"a limit cannot rest on our own word: {fault}"
    yield from (f"OWN names a fault that is not planted: {fault}" for fault in own)


def main(files):
    jobs, noticed = [], {}
    for file in files or FAULTS:
        for fault, (old, new) in FAULTS[file].items():
            if (ROOT/file).read_text().count(old) != 1:
                raise SystemExit(f"{file} has changed, plant again: {fault}")
            jobs.append((file, fault, old, new))

    def tell(file, fault, test):
        noticed[file, fault] = test
        print(f"{test or 'nobody':9} noticed: {fault}", flush=True)
    count = len(jobs)
    with ThreadPoolExecutor(COPIES) as pool:
        for done in [pool.submit(plant, jobs, tell) for _ in range(COPIES)]:
            done.result()
    wrong = [x for x in judge(noticed) if not (files and x.startswith("OWN names"))]
    if wrong or len(noticed) != count:
        raise SystemExit("\n".join(wrong) or "some faults were not planted")
    recorded = sum(test in RECORDED for test in noticed.values())
    print(f"faults: {count} planted, {count} found, {recorded} of them by answers of the reference")


if __name__ == "__main__":
    main(sys.argv[1:])
