#include <string.h>
#include "internal.h"
#include "runner.h"

static const CvmBuiltin order[CVM_DECLARATIONS] = {
    CVM_OUTPUT,CVM_PEDERSEN,CVM_RANGE128,CVM_ECDSA,CVM_BITWISE,CVM_EC_OP,
    CVM_KECCAK,CVM_POSEIDON,CVM_RANGE96,CVM_ADD_MOD,CVM_MUL_MOD
};

enum {
    BASE = 7, SIGN = 8, BIT = 16, EC = 32, KECCAK = 64, POSEIDON = 128,
    RC96 = 256, MOD = 512+1024, SMALL = BASE+SIGN, REC = BASE+BIT,
    SOL = SMALL+BIT+EC, SN = SOL+POSEIDON, STWO = REC+POSEIDON+RC96
};

static int names(const char *layout, int modular)
{
    static const struct { const char *name; int mask; } table[] = {
        {"plain",0}, {"small",SMALL}, {"dex",SMALL}, {"perpetual",SMALL},
        {"dex_with_bitwise",SMALL+BIT}, {"recursive",REC},
        {"recursive_with_poseidon",REC+POSEIDON},
        {"recursive_large_output",REC+POSEIDON},
        {"starknet",SN}, {"starknet_with_keccak",SN+KECCAK},
        {"all_solidity",SOL}, {"all_cairo",SN+KECCAK+RC96+MOD},
        {"all_cairo_stwo",STWO+EC+MOD}, {"stwo_no_ecop",STWO+MOD}
    };
    size_t i;
    for (i = 0; i < sizeof table/sizeof table[0]; ++i)
        if (!strcmp(layout,table[i].name)) return table[i].mask & (modular ? ~0 : ~MOD);
    return -1;
}

CVM_COLD
CvmError cvm_prepare_runner(CvmRunner *out, const CvmConfig *cfg)
{
    CvmRunner q;
    size_t i, j;
    int mask, included;
    if (!out || !cfg || !cfg->layout || cfg->count > CVM_DECLARATIONS ||
        (cfg->count && !cfg->declared)) return CVM_BUILTIN;
    mask = names(cfg->layout,cfg->modular);
    if (mask < 0) return CVM_BUILTIN;
    memset(&q,0,sizeof q);
    q.proof = cfg->proof != 0;
    q.count = cfg->count;
    for (i = j = 0; i < CVM_DECLARATIONS; ++i) {
        included = j < q.count && cfg->declared[j] == order[i];
        if (mask & (1 << i)) {
            if (included) q.bindings[j] = 2+q.active;
            if (q.proof || included) q.kinds[q.active++] = order[i];
        } else if (included && !cfg->allow_missing) return CVM_BUILTIN;
        if (included) ++j;
    }
    if (j != q.count) return CVM_BUILTIN;
    q.initial.pc.off = cfg->entry;
    q.initial.fp = q.initial.ap = q.proof ? 2 : q.count+2;
    q.segments = 2+q.active;
    if (q.proof) q.target.off = cfg->finish;
    else {
        q.target.seg = (long)q.segments+1;
        q.segments += 2;
    }
    for (i = 0; i < q.active; ++i)
        if (q.kinds[i] == CVM_ADD_MOD || q.kinds[i] == CVM_MUL_MOD) {
            q.zero = q.segments++;
            break;
        }
    *out = q;
    return CVM_OK;
}

static int fits(const Cvm *v, const CvmRunner *q)
{
    return q->count <= CVM_DECLARATIONS && q->active <= CVM_DECLARATIONS &&
        q->segments <= v->count && q->active <= v->count-2 &&
        q->zero < v->count && (!q->zero || q->zero >= 2+q->active);
}

static CvmValue stack_word(const CvmRunner *q, size_t i)
{
    CvmValue x = { CVM_FELT, {{{0,0,0,0}}} };
    size_t seg;
    if (q->proof) {
        if (i == 1) return x;
        if (!i) {
            x.kind = CVM_PTR;
            x.as.p.seg = 1;
            x.as.p.off = 2;
            return x;
        }
        i -= 2;
    }
    seg = i < q->count ? q->bindings[i] : 2+q->active+(i-q->count);
    if (seg) {
        x.kind = CVM_PTR;
        x.as.p.seg = (long)seg;
        x.as.p.off = 0;
    }
    return x;
}

CVM_COLD
CvmError cvm_initialize(Cvm *v, const CvmRunner *q)
{
    CvmAddr a;
    CvmValue zero = { CVM_FELT, {{{0,0,0,0}}} };
    size_t i;
    if (!fits(v,q) || v->segments[1].cap < q->count+2 ||
        (q->zero && v->segments[q->zero].cap < 4)) return CVM_LIMIT;
    if (v->assigned_only) return CVM_OPERAND;
    for (i = 2; i < v->count; ++i) {
        CvmBuiltin b;
        b = v->segments[i].builtin;
        if (v->segments[i].arena_info ||
            (b && (i >= 2+q->active || b != q->kinds[i-2]))) return CVM_BUILTIN;
    }
    cvm_reset(v);
    for (i = 0; i < q->active; ++i)
        if (!v->segments[i+2].builtin) TRY(cvm_bind(v,(long)i+2,q->kinds[i]));
    a.seg = 1;
    for (a.off = 0; a.off < q->count+2; ++a.off)
        TRY(cvm_write(v,a,stack_word(q,a.off)));
    if (q->zero) {
        a.seg = (long)q->zero;
        for (a.off = 0; a.off < 4; ++a.off) TRY(cvm_write(v,a,zero));
    }
    cvm_start(v,q->initial);
    return CVM_OK;
}

/* settle is where missing outputs are written, or NULL to leave them. */
CVM_COLD
static CvmError end(const Cvm *v, Cvm *settle, const CvmRunner *q, size_t *return_base)
{
    CvmAddr a, stops[CVM_DECLARATIONS];
    CvmValue want, got;
    size_t i, seg, cursor;
    if (v && v->temp_count) return CVM_ADDRESS;
    if (!fits(v,q) || !SAME(v->r.pc,q->target) || v->r.fp != (q->proof ? 2UL : 0UL) ||
        v->segments[0].used != v->program->count) return CVM_ASSERT;
    a.seg = 1;
    for (a.off = 0; a.off < q->count+2; ++a.off) {
        want = stack_word(q,a.off);
        got = cvm_read(v,a);
        if (!cvm_equal(&got,&want)) return CVM_ASSERT;
    }
    if (q->zero) {
        a.seg = (long)q->zero;
        for (a.off = 0; a.off < 4; ++a.off) {
            got = cvm_read(v,a);
            if (got.kind != CVM_FELT || !FITS_WORD(got.as.f) || got.as.f.limb[0])
                return CVM_ASSERT;
        }
    }
    for (i = 0; i < q->active; ++i) {
        if (v->segments[2+i].builtin != q->kinds[i]) return CVM_BUILTIN;
        TRY(settle ? cvm_complete(settle,(long)i+2,stops+i)
                   : cvm_validate(v,(long)i+2,stops+i));
    }
    cursor = v->r.ap;
    a.seg = 1;
    for (i = q->count; i-- > 0;) {
        seg = q->bindings[i];
        if (seg && (!cursor || seg < 2 || seg >= 2+q->active)) return CVM_BUILTIN;
        if (cursor) --cursor;
        a.off = cursor;
        got = cvm_read(v,a);
        if (seg) {
            if (got.kind != CVM_PTR || !SAME(got.as.p,stops[seg-2])) return CVM_BUILTIN;
        } else if (got.kind != CVM_FELT || !FITS_WORD(got.as.f) || got.as.f.limb[0])
            return CVM_BUILTIN;
    }
    *return_base = cursor;
    return CVM_OK;
}

CvmError cvm_finish(const Cvm *v, const CvmRunner *q, size_t *return_base)
{
    return end(v,NULL,q,return_base);
}

CvmError cvm_finish_complete(Cvm *v, const CvmRunner *q, size_t *return_base)
{
    return end(v,v,q,return_base);
}
