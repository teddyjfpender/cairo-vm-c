/* What the caller has to give. It is complete, or refused before the first step
 * with the name of the field at fault. A builtin price that the protocol version
 * does not have stays an empty cell, and a program that wanted it is found out
 * here after it failed. */
#include <stddef.h>
#include <string.h>
#include "info.h"

/* A new minor version adds fields, and callers that do not know them leave them
 * zero. Then that must mean what the library did before, also for a price table
 * without the new syscalls. Check it here before changing this number. */
ENSURE(callers_need_not_know_what_is_new,CVM_ABI_VERSION == 0x30000UL);

#define NARROW 0xffffffffUL     /* keeps the gas sums of gas.h in range */
#define ANY (~0UL)
#define PRICE 0                 /* no number, see price_valid */
#define RULE(x,most) {offsetof(CvmRules,x), most, "rules." #x}
#define BUILTIN(x) {offsetof(CvmRules,builtins)+offsetof(CvmBuiltinPrices,x), PRICE, \
                    "rules.builtins." #x}

/* Every number in CvmRules is at least 1 and at most this. */
static const struct { size_t at; CvmWord most; const char *name; } fields[] = {
    RULE(syscall_prepaid,NARROW), RULE(entry,NARROW), RULE(steps_call_gas,ANY),
    BUILTIN(pedersen), BUILTIN(bitwise), BUILTIN(ec_op), BUILTIN(poseidon),
    BUILTIN(add_mod), BUILTIN(mul_mod), BUILTIN(blake),
    RULE(max_depth,CVM_DEPTHS), RULE(max_event_keys,ANY), RULE(max_event_data,ANY),
    RULE(max_events,ANY), RULE(block_hash_lag,ANY), RULE(validate_block_unit,ANY),
    RULE(validate_time_unit,ANY), RULE(call_execute,CVM_FORBIDDEN),
    RULE(validate_deploy,CVM_FORBIDDEN), RULE(any_l1_address,CVM_FORBIDDEN)
};
ENSURE(every_rule_is_checked,
       sizeof(CvmRules) == offsetof(CvmRules,syscall_prepaid)+
                           sizeof fields/sizeof *fields*sizeof(CvmWord));

static CvmWord rule(const CvmRules *r, size_t i)
{
    return *(const CvmWord *)(const void *)((const char *)r+fields[i].at);
}

/* Zero is no price: nobody can tell it from a forgotten one. */
static int price_valid(CvmWord price)
{
    return price == CVM_FREE || (price && price <= NARROW);
}

/* CvmBuiltinPrices has the order in which compiled code finds the prices. */
static CvmWord price_at(const CvmRules *r, size_t i)
{
    return *(const CvmWord *)(const void *)((const char *)&r->builtins+i*sizeof(CvmWord));
}

CVM_COLD
const char *cvm_rules_fault(const CvmRules *r, size_t *sys)
{
    const CvmPrice *p;
    CvmWord x;
    size_t i;
    *sys = CVM_SYS_COUNT;
    if (!r) return "rules";
    if (!r->syscalls) return "rules.syscalls";
    if (r->syscall_count != CVM_SYS_COUNT) return "rules.syscall_count";
    for (i = 0; i < sizeof fields/sizeof *fields; ++i) {
        x = rule(r,i);
        if (fields[i].most == PRICE ? !price_valid(x) && x != CVM_NO_PRICE :
            !x || x > fields[i].most) return fields[i].name;
    }
    for (i = 0; i < CVM_SYS_COUNT; ++i) {
        p = r->syscalls+i;
        *sys = i;
        if (p->base != CVM_NO_PRICE && (p->base > NARROW || p->base < r->syscall_prepaid))
            return "rules.syscalls[].base";
        if (cvm_syscall_items(i) ? !price_valid(p->item) : p->item != 0)
            return "rules.syscalls[].item";
    }
    *sys = CVM_SYS_COUNT;
    return NULL;
}

/* A block normally reuses one schedule for thousands of calls. Tables
 * are caller-owned and may change in place, so pointer identity proves
 * nothing. Compare every scalar before reading the exact-length price
 * array. An invalid scalar still gets the usual first fault, even when
 * no price array may be read. The layout assertion above covers the
 * scalar tail and a miss always goes through the complete validator. */
CVM_COLD
const char *cvm_worker_rules_fault(CvmWorker *w, const CvmRules *r, size_t *sys)
{
    const size_t at = offsetof(CvmRules,syscall_prepaid);
    const char *bad;
    if (w->checked.syscalls && r && r->syscalls && r->syscall_count == CVM_SYS_COUNT &&
        !memcmp((const char *)r+at,(const char *)&w->checked+at,sizeof *r-at) &&
        !memcmp(r->syscalls,w->prices,sizeof w->prices)) {
        *sys = CVM_SYS_COUNT;
        return NULL;
    }
    bad = cvm_rules_fault(r,sys);
    if (!bad) {
        w->checked = *r;
        memcpy(w->prices,r->syscalls,sizeof w->prices);
        w->checked.syscalls = w->prices;
    }
    return bad;
}

const char *cvm_code_fault(const CvmCode *code, const CvmEngine *e)
{
    if (!code->image || code->image->engine != e) return "code.image";
    if (code->image->legacy && code->metering != CVM_BY_STEPS) return "code.metering";
    if (code->metering != CVM_BY_GAS && code->metering != CVM_BY_STEPS) return "code.metering";
    return code->shown & ~(CVM_SHOW_VERSION_1 | CVM_SHOW_TWO_BOUNDS) ? "code.shown" : NULL;
}

CVM_COLD
const char *cvm_request_fault(const CvmRequest *r, const CvmEngine *e)
{
    const char *why;
    size_t i;
    why = cvm_code_fault(&r->code,e);
    if (why) return why;
    if (!felt_valid(&r->class_hash)) return "class_hash";
    if (r->mode != CVM_EXECUTE && r->mode != CVM_VALIDATE) return "mode";
    if (r->kind < CVM_EXTERNAL || r->kind > CVM_L1_HANDLER) return "kind";
    if (!felt_valid(&r->selector)) return "selector";
    if (!felt_valid(&r->caller)) return "caller";
    /* Nothing can be deployed at zero or from 2^251 on. */
    if (cvm_zero(&r->contract) || r->contract.limb[3] >> 59) return "contract";
    if (r->count && !r->args) return "args";
    /* Anything below 2^251 is canonical. Keep the full field check
     * at and above that boundary, including the highest legal felt. */
    for (i = 0; i < r->count; ++i)
        if ((r->args[i].limb[3] >> 59) && !felt_valid(r->args+i)) return "args";
    if (r->block && !felt_valid(&r->block->sequencer)) return "block.sequencer";
    if (r->flags & ~(CVM_COUNT_HOLES | CVM_ABORT_INNER_FAILURE)) return "flags";
    return r->tx ? cvm_tx_fault(r->tx) : NULL;
}

/* ---- Builtin prices ----------------------------------------------------- */

void cvm_prices_write(CvmValue *cells, const CvmRules *r)
{
    CvmWord price;
    size_t i;
    for (i = 0; i < CVM_PRICES; ++i) {
        price = price_at(r,i);
        if (price == CVM_NO_PRICE) continue;
        memset(&cells[i].as,0,sizeof cells[i].as);
        cells[i].kind = CVM_FELT;
        if (price != CVM_FREE) cells[i].as.f.limb[0] = price;
    }
}

int cvm_price_lacks(const Frame *f, CvmAddr a)
{
    return a.seg == PRICES(f) && (a.off >= CVM_PRICES ||
        price_at(f->w->request->rules,a.off) == CVM_NO_PRICE);
}

CVM_COLD
int cvm_price_invented(const Frame *f)
{
    CvmAddr a;
    a.seg = PRICES(f);
    for (a.off = 0; a.off < CVM_PRICES; ++a.off)
        if (cvm_price_lacks(f,a) && cvm_read(f->vm,a).kind) return 1;
    return 0;
}

/* Blake and hints read or write from a pointer on. Compiled code gives them no
 * pointer to a price, so any such pointer is reason enough to doubt. */
static int doubtful(const Frame *f, CvmAddr at)
{
    CvmValue x;
    x = cvm_read(f->vm,at);
    return x.kind == CVM_PTR && x.as.p.seg == PRICES(f);
}

static int hint_doubtful(const Frame *f, const CvmHints *h)
{
    const CvmExpr *e;
    CvmAddr at;
    size_t i, pc;
    int k;
    pc = f->vm->r.pc.off;
    if (f->vm->r.pc.seg || pc >= h->program->count) return 0;
    at.seg = 1;
    for (i = h->bounds[pc]; i < h->bounds[pc+1]; ++i)
        for (k = 0; k < 6; ++k) {
            e = h->hints[i].args+k;
            if (e->kind == CVM_IMM) continue;
            at.off = (e->a.fp ? f->vm->r.fp : f->vm->r.ap)+(CvmWord)(long)e->a.offset;
            if (doubtful(f,at)) return 1;
        }
    return 0;
}

CVM_COLD
int cvm_price_missed(const Frame *f, const CvmHints *h)
{
    const Cvm *v;
    CvmAddr at[3], ap;
    CvmValue x;
    CvmInsn d;
    int i;
    v = f->vm;
    if (cvm_price_invented(f) || hint_doubtful(f,h) || cvm_price_lacks(f,v->r.pc)) return 1;
    x = cvm_read(v,v->r.pc);
    if (x.kind != CVM_FELT || !cvm_decode(&d,x.as.f.limb[0],x.as.f.limb[1]) ||
        cvm_operands_at(v,&v->r,&d,at)) return 0;
    for (i = 0; i < 3; ++i) if (cvm_price_lacks(f,at[i])) return 1;
    if (d.ext != 1 && d.ext != 2) return 0;
    ap.seg = 1;
    ap.off = v->r.ap;
    return doubtful(f,at[0]) || doubtful(f,at[1]) || doubtful(f,ap);
}
