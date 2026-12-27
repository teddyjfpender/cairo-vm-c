/* Cairo 0 class ingestion and typed hint handlers. The contract's instructions
 * still use the normal CPU, including checked execution, step and hole counts.
 * The extra hint kind is private to this compiler. No source evaluation. */
#include <stdlib.h>
#include <string.h>
#include "worker.h"
#include "extra.h"

int cvm_class_legacy(const CvmClass *image)
{
    return image && image->legacy;
}

static int rank(CvmBuiltin b)
{
    switch (b) {
    case CVM_PEDERSEN: return 1;
    case CVM_RANGE128: return 2;
    case CVM_ECDSA: return 3;
    case CVM_BITWISE: return 4;
    case CVM_EC_OP: return 5;
    case CVM_POSEIDON: return 6;
    default: return 0;
    }
}

/* Most common hints compile to the same instructions as in Cairo 1. */
static const char *lower(const CvmLegacyHint *h, CvmHint *row)
{
    static const unsigned char arity[] = {
        0,1,1,2,1,1,1,2,2,3,4,2,3,0,0,0,4,3,0,0,1,1,4
    };
    size_t i;
    const CvmExpr *r;
    if ((unsigned)h->kind >= sizeof arity) return "unknown Cairo 0 hint";
    row->pc = h->pc;
    for (i = 0; i < arity[h->kind]; ++i) {
        r = h->refs+i;
        if ((r->kind != CVM_DEREF && r->kind != CVM_DOUBLE) ||
            (unsigned)r->a.fp > 1 || (unsigned)r->a.offset + 32768U > 65535U ||
            (r->kind == CVM_DOUBLE && (unsigned)r->b.offset + 32768U > 65535U))
            return "bad Cairo 0 reference";
        row->args[i] = *r;
    }
    switch (h->kind) {
    case CVM_LEGACY_ALLOC: row->kind = CVM_ALLOC; break;
    case CVM_LEGACY_SYSCALL: row->kind = CVM_SYSCALL; break;
    case CVM_LEGACY_ARCS: row->kind = CVM_ARCS; break;
    case CVM_LEGACY_ARC_FIRST: row->kind = CVM_ARC_FIRST; break;
    case CVM_LEGACY_ARC_SECOND: row->kind = CVM_ARC_SECOND; break;
    default:
        row->kind = CVM_NO_HINT;
        return NULL;
    }
    return cvm_hint_refused(row);
}

static CvmError check(const Felt *code, size_t words, const CvmLegacyHint *hints,
                      size_t n, const CvmEntry *entries, size_t count,
                      CvmHint *rows, CvmClassError *wrong)
{
    const CvmEntry *e;
    size_t i, j;
    wrong->what = "code";
    wrong->reason = "not a felt";
    for (i = 0; i < words; ++i) if (!felt_valid(code+i)) {
        wrong->pc = wrong->index = i;
        return CVM_OPERAND;
    }
    wrong->what = "entry";
    for (i = 0; i < count; ++i) {
        e = entries+i;
        wrong->index = i;
        wrong->pc = e->pc;
        wrong->reason = "invalid entry point";
        if (e->pc >= words || !felt_valid(&e->selector) ||
            e->kind < CVM_EXTERNAL || e->kind > CVM_L1_HANDLER) return CVM_OPERAND;
        wrong->reason = "duplicate entry point";
        for (j = 0; j < i; ++j)
            if (e->kind == entries[j].kind && cvm_same(&e->selector,&entries[j].selector))
                return CVM_IDENTITY;
        wrong->reason = "expected a single ordered Cairo 0 builtin list";
        if (e->count > 6 || e->count != entries->count) return CVM_BUILTIN;
        for (j = 0; j < e->count; ++j)
            if (e->builtins[j] != entries->builtins[j] || !rank(e->builtins[j]) ||
                (j && rank(e->builtins[j-1]) >= rank(e->builtins[j]))) return CVM_BUILTIN;
    }
    wrong->what = "hint";
    for (i = 0; i < n; ++i) {
        wrong->index = i;
        wrong->pc = hints[i].pc;
        wrong->reason = "bad hint pc";
        if (hints[i].pc >= words || (i && hints[i].pc < hints[i-1].pc)) return CVM_HINT;
        wrong->reason = lower(hints+i,rows+i);
        if (wrong->reason) return CVM_HINT;
    }
    return CVM_OK;
}

CvmError cvm_legacy_compile(const CvmEngine *engine, const Felt *code, size_t words,
                            const CvmLegacyHint *hints, size_t n,
                            const CvmEntry *entries, size_t count,
                            CvmClass **out, CvmClassError *wrong)
{
    CvmClassError unused;
    CvmError err;
    CvmClass *c;
    CvmHint *rows;
    size_t i;
    if (!wrong) wrong = &unused;
    memset(wrong,0,sizeof *wrong);
    wrong->reason = "missing required argument";
    if (!out) return CVM_OPERAND;
    *out = NULL;
    if (!engine || (words && !code) || (n && !hints) || (count && !entries))
        return CVM_OPERAND;
    wrong->reason = "class too large or out of memory";
    if (words > 0x7ffffffeUL || count > (size_t)-1/sizeof *entries ||
        n > (size_t)-1/sizeof *rows) return CVM_LIMIT;
    rows = n ? calloc(n,sizeof *rows) : NULL;
    if (n && !rows) return CVM_LIMIT;
    err = check(code,words,hints,n,entries,count,rows,wrong);
    if (err) { free(rows); return err; }
    memset(wrong,0,sizeof *wrong);
    wrong->reason = "out of memory";
    c = calloc(1,sizeof *c);
    if (!c) { free(rows); return CVM_LIMIT; }
    c->engine = engine;
    c->count = count;
    c->entries = count ? malloc(count*sizeof *entries) : NULL;
    c->legacy = malloc((n ? n : 1)*sizeof *c->legacy);
    /* The empty class can be deployed but has no executable entry. */
    c->program = words ? cvm_program(code,words) : NULL;
    if (c->program) c->hints = cvm_plan_hints(c->program,rows,n);
    free(rows);
    if ((count && !c->entries) || !c->legacy || (words && !c->hints)) {
        cvm_class_destroy(c);
        return CVM_LIMIT;
    }
    for (i = 0; i < n; ++i) c->legacy[i] = hints[i].kind;
    if (count) memcpy(c->entries,entries,count*sizeof *entries);
    wrong->reason = NULL;
    *out = c;
    return CVM_OK;
}

/* Dereference the pointer, if any, only after checking its cell. Negative
 * offsets wrap to an out-of-range stack index, rejected by the memory API. */
static CvmError resolve(const Cvm *v, const CvmExpr *r, CvmAddr *at)
{
    CvmValue p;
    size_t old;
    at->seg = 1;
    old = r->a.fp ? v->r.fp : v->r.ap;
    at->off = old+(size_t)r->a.offset;
    if (r->a.offset < 0 ? at->off > old : at->off < old) return CVM_ADDRESS;
    if (r->kind == CVM_DOUBLE) {
        p = cvm_read(v,*at);
        if (p.kind != CVM_PTR) return CVM_OPERAND;
        *at = p.as.p;
        at->off += (size_t)r->b.offset;
        if (r->b.offset < 0 ? at->off > p.as.p.off : at->off < p.as.p.off) return CVM_ADDRESS;
    }
    return CVM_OK;
}

static CvmError integer(const Cvm *v, CvmAddr at, Felt *x)
{
    CvmValue a;
    a = cvm_read(v,at);
    if (a.kind != CVM_FELT) return CVM_OPERAND;
    *x = a.as.f;
    return CVM_OK;
}

static CvmError put(Cvm *v, CvmAddr at, const Felt *x)
{
    CvmValue a;
    a.kind = CVM_FELT;
    a.as.f = *x;
    return cvm_write(v,at,a);
}

static CvmError bit(Cvm *v, CvmAddr at, int yes)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = yes != 0;
    return put(v,at,&x);
}

/* Extra space belongs to the depth machine, grows only on demand, and is
 * charged to limits.bytes. No heap allocation in a warmed call. */
static void *grow(Frame *f, void *data, size_t *cap, size_t width, size_t need)
{
    CvmWorker *w;
    size_t n, extra;
    void *p;
    w = f->w;
    n = *cap ? *cap : 4;
    while (n < need) n *= 2;
    extra = (n-*cap)*width;
    if (extra > w->limits.bytes-w->bytes) {
        (void)cvm_over(w,"limits.bytes");
        return NULL;
    }
    p = realloc(data,n*width);
    if (!p) { (void)cvm_over(w,NULL); return NULL; }
    w->bytes += extra;
    *cap = n;
    return p;
}

static CvmError enter(Frame *f, CvmWord n)
{
    Machine *m;
    CvmWord *p;
    m = f->machine;
    if (f->scope_count >= f->w->limits.stack) return cvm_over(f->w,"limits.stack");
    if (f->scope_count == m->scope_cap) {
        p = grow(f,m->scopes,&m->scope_cap,sizeof *p,f->scope_count+1);
        if (!p) return CVM_LIMIT;
        m->scopes = p;
    }
    m->scopes[f->scope_count++] = n;
    return CVM_OK;
}

static CvmError signature(Frame *f, CvmAddr at, CvmAddr r, CvmAddr s)
{
    CvmValue x;
    Machine *m;
    Segment *seg;
    CvmSignature *p;
    size_t n;
    x = cvm_read(f->vm,at);
    if (x.kind != CVM_PTR || (size_t)x.as.p.seg >= f->vm->count ||
        (x.as.p.off & 1)) return CVM_OPERAND;
    seg = f->vm->segments+x.as.p.seg;
    if (seg->builtin != CVM_ECDSA) return CVM_OPERAND;
    if (x.as.p.off >= seg->cap) return cvm_over(f->w,"limits.builtin_cells");
    n = x.as.p.off/2;
    m = f->machine;
    if (n >= m->signature_cap) {
        p = grow(f,m->signatures,&m->signature_cap,sizeof *p,n+1);
        if (!p) return CVM_LIMIT;
        m->signatures = p;
    }
    seg->signatures = m->signatures;
    if (n >= seg->signature_count) {
        memset(m->signatures+seg->signature_count,0,(n+1-seg->signature_count)*sizeof *m->signatures);
        seg->signature_count = n+1;
    }
    p = m->signatures+n;
    TRY(integer(f->vm,r,&p->r));
    return integer(f->vm,s,&p->s);
}

static int u128(const Felt *a) { return !(a->limb[2] | a->limb[3]); }

static CvmError carry(Cvm *v, CvmAddr a, CvmAddr b, CvmAddr low, CvmAddr high)
{
    Felt x, y, t;
    int i, c;
    c = 0;
    for (i = 0; i < 2; ++i) {
        TRY(integer(v,a,&x));
        TRY(integer(v,b,&y));
        if (!u128(&x) || !u128(&y)) return CVM_ASSERT;
        memset(&t,0,sizeof t);
        t.limb[0] = (CvmWord)c;
        felt_add(&t,&x,&t);
        felt_add(&t,&t,&y);
        c = !u128(&t);
        TRY(bit(v,i ? high : low,c));
        ++a.off;
        ++b.off;
    }
    return CVM_OK;
}

/* Cairo 0 RandomEcPoint is deterministic in the five input words. The
 * standard hint hashes their 32-byte big-endian encodings, then hashes
 * seed[1..] followed by a ten-byte little-endian trial number. */
static CvmError random_point(Frame *f, CvmAddr p, CvmAddr m, CvmAddr q, CvmAddr s)
{
    static const CvmWord initial[] = {
        0x6a09e667UL, 0xbb67ae85UL, 0x3c6ef372UL, 0xa54ff53aUL,
        0x510e527fUL, 0x9b05688cUL, 0x1f83d9abUL, 0x5be0cd19UL
    };
    CvmWord seed[8], block[16], digest[8], high;
    Cvm *v;
    CvmAddr at;
    Felt x, y, shift;
    size_t i, j;
    v = f->vm;
    memcpy(seed,initial,sizeof seed);
    for (i = 0; i < 5; ++i) {
        at = i < 2 ? p : i == 2 ? m : q;
        if (i == 1 || i == 4) ++at.off;
        TRY(integer(v,at,&x));
        for (j = 0; j < 4; ++j) {
            block[(i%2)*8+2*j] = x.limb[3-j] >> 32;
            block[(i%2)*8+2*j+1] = x.limb[3-j] & 0xffffffffUL;
        }
        if (i%2) cvm_sha256_block(seed,block);
    }
    memset(block+8,0,8*sizeof *block);
    block[8] = 0x80000000UL;
    block[15] = 160*8;
    cvm_sha256_block(seed,block);
    for (i = 0; i < 7; ++i)
        block[i] = ((seed[i] << 8) & 0xffffffffUL) | (seed[i+1] >> 24);
    block[8] = 0;
    block[10] = 0x00800000UL;
    block[15] = 41*8;
    for (i = 0; i < 100; ++i) {
        block[7] = ((seed[7] << 8) & 0xffffffffUL) | i;
        memcpy(digest,initial,sizeof digest);
        cvm_sha256_block(digest,block);
        for (j = 0; j < 4; ++j)
            x.limb[3-j] = (digest[2*j] << 32) | digest[2*j+1];
        /* The top five bits multiply 2^251 = -17 * 2^192 - 1. */
        high = x.limb[3] >> 59;
        x.limb[3] &= (1UL << 59)-1;
        memset(&shift,0,sizeof shift);
        shift.limb[0] = high;
        shift.limb[3] = high*17;
        felt_sub(&x,&x,&shift);
        cvm_curve_square(&shift,&x);
        if (!cvm_sqrt_fast(&y,&shift,f->w->engine->curve)) continue;
        if (seed[0] & (1UL << 24)) felt_neg(&y,&y);
        TRY(put(v,s,&x));
        ++s.off;
        return put(v,s,&y);
    }
    return CVM_ASSERT;
}

CvmError cvm_legacy_hint(Cvm *v, const CvmHint *h, CvmHost *host)
{
    static const Felt one = {{1,0,0,0}};
    Frame *f;
    CvmAddr a, b, c, d, ap;
    CvmValue l, r;
    CvmWord *n;
    CvmLegacyKind kind;
    Felt x, y, q, rem;
    f = host->context;
    kind = f->image->legacy[h-f->image->hints->hints];
    switch (kind) {
    case CVM_LEGACY_ENTER: return enter(f,ULONG_MAX);
    case CVM_LEGACY_EXIT:
        if (!f->scope_count) return CVM_ASSERT;
        --f->scope_count;
        return CVM_OK;
    case CVM_LEGACY_ARC_LAST: return v->excluded_arc == 3 ? CVM_OK : CVM_ASSERT;
    default: break;
    }
    TRY(resolve(v,h->args,&a));
    if (kind == CVM_LEGACY_CONTINUE) {
        if (!f->scope_count) return CVM_ASSERT;
        n = f->machine->scopes+f->scope_count-1;
        if (*n == ULONG_MAX) return CVM_ASSERT;
        if (*n) --*n;
        return bit(v,a,*n != 0);
    }
    if (kind == CVM_LEGACY_NOT_EQUAL) {
        TRY(resolve(v,h->args+1,&b));
        l = cvm_read(v,a);
        r = cvm_read(v,b);
        if (!l.kind || l.kind != r.kind ||
            (l.kind == CVM_PTR && l.as.p.seg != r.as.p.seg)) return CVM_OPERAND;
        return cvm_equal(&l,&r) ? CVM_ASSERT : CVM_OK;
    }
    if (kind == CVM_LEGACY_ECDSA || kind == CVM_LEGACY_CARRY || kind == CVM_LEGACY_POINT) {
        TRY(resolve(v,h->args+1,&b));
        TRY(resolve(v,h->args+2,&c));
        if (kind == CVM_LEGACY_ECDSA) return signature(f,a,b,c);
        TRY(resolve(v,h->args+3,&d));
        if (kind == CVM_LEGACY_POINT) return random_point(f,a,b,c,d);
        return carry(v,a,b,c,d);
    }
    TRY(integer(v,a,&x));
    ap.seg = 1;
    ap.off = v->r.ap;
    switch (kind) {
    case CVM_LEGACY_MEMCPY:
        if (!FITS_WORD(x) || x.limb[0] == ULONG_MAX) return CVM_ASSERT;
        return enter(f,x.limb[0]);
    case CVM_LEGACY_NOT_ZERO: return cvm_zero(&x) ? CVM_ASSERT : CVM_OK;
    case CVM_LEGACY_NN: return u128(&x) ? CVM_OK : CVM_ASSERT;
    case CVM_LEGACY_IS_NN: return bit(v,ap,!u128(&x));
    case CVM_LEGACY_IS_NN_OUT:
        felt_neg(&x,&x);
        felt_sub(&x,&x,&one);
        return bit(v,ap,!u128(&x));
    default: break;
    }
    TRY(resolve(v,h->args+1,&b));
    switch (kind) {
    case CVM_LEGACY_IS_250: return bit(v,b,!(x.limb[3] >> 58));
    case CVM_LEGACY_IS_SMALL:
        return bit(v,b,!(x.limb[3] >> 59) && (x.limb[3] != (1UL<<59)-1 ||
                   x.limb[2] != ULONG_MAX || x.limb[1] != ULONG_MAX ||
                   x.limb[0] < ULONG_MAX-255));
    case CVM_LEGACY_SQRT:
        if (x.limb[3] >> 58 || !cvm_isqrt(&y,&x)) return CVM_ASSERT;
        return put(v,b,&y);
    case CVM_LEGACY_SPLIT:
        if (x.limb[3] >> 58) return CVM_ASSERT;
        TRY(resolve(v,h->args+2,&c));
        memset(&y,0,sizeof y);
        y.limb[0] = x.limb[2];
        y.limb[1] = x.limb[3];
        x.limb[2] = x.limb[3] = 0;
        TRY(put(v,b,&y));
        return put(v,c,&x);
    case CVM_LEGACY_DIVREM:
        TRY(integer(v,b,&y));
        if (y.limb[3] || y.limb[2] || y.limb[1] > (1UL<<59)+17 ||
            (y.limb[1] == (1UL<<59)+17 && y.limb[0]) ||
            !cvm_divrem(q.limb,rem.limb,x.limb,4,y.limb)) return CVM_ASSERT;
        TRY(resolve(v,h->args+2,&c));
        TRY(resolve(v,h->args+3,&d));
        TRY(put(v,c,&q));
        return put(v,d,&rem);
    default: return CVM_HINT;
    }
}
