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
CVM_COLD
static const char *lower(const CvmLegacyHint *h, CvmHint *row)
{
    static const unsigned char arity[] = {
        0,1,1,2,1,1,1,2,2,3,4,2,3,0,0,0,4,3,0,0,1,1,4,
        2,3,2,2,2,1,4,3,3,3,2,1,1,1,2,
        3,3,3,2,2,1,1,4,4,4,4,
        3,3,2,3,2,2,1,3,4,3,3,3,3,3,4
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
    case CVM_LEGACY_ARC_FIRST: row->kind = CVM_ARC_FIRST; break;
    case CVM_LEGACY_ARC_SECOND: row->kind = CVM_ARC_SECOND; break;
    default:
        row->kind = CVM_NO_HINT;
        return NULL;
    }
    return cvm_hint_refused(row);
}

CVM_COLD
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

CVM_COLD
CvmError cvm_legacy_compile(const CvmEngine *engine, const Felt *code, size_t words,
                            const CvmLegacyHint *hints, size_t n,
                            const CvmEntry *entries, size_t count,
                            const CvmLegacyMessage *messages, size_t message_count,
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
    if (!engine || (words && !code) || (n && !hints) || (count && !entries) ||
        (message_count && !messages))
        return CVM_OPERAND;
    wrong->reason = "class too large or out of memory";
    if (words > 0x7ffffffeUL || count > (size_t)-1/sizeof *entries ||
        n > (size_t)-1/sizeof *rows || message_count > (size_t)-1/sizeof *messages)
        return CVM_LIMIT;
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
    c->message_count = message_count;
    c->messages = message_count ? malloc(message_count*sizeof *messages) : NULL;
    c->legacy = malloc((n ? n : 1)*sizeof *c->legacy);
    /* The empty class can be deployed but has no executable entry. */
    c->program = words ? cvm_program(code,words) : NULL;
    if (c->program) c->hints = cvm_plan_hints(c->program,rows,n);
    free(rows);
    if ((count && !c->entries) || (message_count && !c->messages) || !c->legacy || (words && !c->hints)) {
        cvm_class_destroy(c);
        return CVM_LIMIT;
    }
    for (i = 0; i < n; ++i) c->legacy[i] = hints[i].kind;
    if (count) memcpy(c->entries,entries,count*sizeof *entries);
    if (message_count) memcpy(c->messages,messages,message_count*sizeof *messages);
    wrong->reason = NULL;
    *out = c;
    return CVM_OK;
}

/* Keep one copy of the address, integer and comparison helpers shared
 * by dozens of cases in the Cairo 0 hint dispatcher. */

/* Dereference the pointer, if any, only after checking its cell. Negative
 * offsets wrap to an out-of-range stack index, rejected by the memory API. */
CVM_APART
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

CVM_APART
static CvmError integer(const Cvm *v, CvmAddr at, Felt *x)
{
    CvmValue a;
    a = cvm_read(v,at);
    if (a.kind != CVM_FELT) return CVM_OPERAND;
    *x = a.as.f;
    return CVM_OK;
}

CVM_APART
static CvmError put(Cvm *v, CvmAddr at, const Felt *x)
{
    CvmValue a;
    a.kind = CVM_FELT;
    a.as.f = *x;
    TRY_ROOM(v,cvm_write(v,at,a));
    return CVM_OK;
}

static CvmError bit(Cvm *v, CvmAddr at, int yes)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = yes != 0;
    return put(v,at,&x);
}

/* Extra space belongs to the depth machine, grows only on demand, and is
 * charged to limits.bytes. No heap allocation in a warmed call. */
CVM_COLD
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
    p = malloc(n*width);
    if (!p) { (void)cvm_over(w,NULL); return NULL; }
    if (*cap) memcpy(p,data,*cap*width);
    free(data);
    w->bytes += extra;
    *cap = n;
    return p;
}

static CvmError enter(Frame *f, const Felt *n)
{
    Machine *m;
    LegacyScope *p;
    m = f->machine;
    if (f->scope_count >= f->w->limits.stack) return cvm_over(f->w,"limits.stack");
    if (f->scope_count == m->scope_cap) {
        p = grow(f,m->scopes,&m->scope_cap,sizeof *p,f->scope_count+1);
        if (!p) return CVM_LIMIT;
        m->scopes = p;
    }
    p = m->scopes+f->scope_count++;
    p->has_n = n != NULL;
    if (n) p->n = *n;
    p->outer_arc = f->vm->excluded_arc;
    f->vm->excluded_arc = 0;
    return CVM_OK;
}

CVM_COLD
static CvmError signature(Frame *f, CvmAddr at, CvmAddr r, CvmAddr s)
{
    CvmValue x;
    Machine *m;
    Segment *seg;
    SignedPair *p;
    Felt sr, ss;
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
    f->vm->pairs_signed = m->signatures;
    if (n >= f->vm->signed_count) {
        memset(m->signatures+f->vm->signed_count,0,
               (n+1-f->vm->signed_count)*sizeof *m->signatures);
        f->vm->signed_count = n+1;
    }
    p = m->signatures+n;
    TRY(integer(f->vm,r,&sr));
    TRY(integer(f->vm,s,&ss));
    /* The first signature for a pair stays, whatever later hints say. */
    if (p->given) return CVM_OK;
    p->signature.r = sr;
    p->signature.s = ss;
    p->given = 1;
    return CVM_OK;
}

static int u128(const Felt *a) { return !(a->limb[2] | a->limb[3]); }

CVM_APART
static int less(const Felt *a, const Felt *b)
{
    int i;
    for (i = 3; i >= 0; --i)
        if (a->limb[i] != b->limb[i]) return a->limb[i] < b->limb[i];
    return 0;
}

/* For three hints with x at or over their limit. Versions of the Rust VM differ about
 * the limit itself, so there is no verdict. */
static const Felt two_250 = {{0,0,0,1UL<<58}};
static CvmError over(const Felt *x, const Felt *limit)
{
    return less(limit,x) ? CVM_ASSERT : CVM_HINT;
}

static int has_range_check(const Frame *f)
{
    long i;
    for (i = 2; i < f->system.seg; ++i)
        if (f->vm->segments[i].builtin == CVM_RANGE128) return 1;
    return 0;
}

static CvmWord bit_length(const Felt *a)
{
    int i;
    CvmWord n, x;
    for (i = 3; i >= 0; --i) {
        x = a->limb[i];
        if (x) {
            n = (CvmWord)i * 64;
            while (x) { ++n; x >>= 1; }
            return n;
        }
    }
    return 0;
}

static CvmError advance(CvmAddr *at, CvmWord count)
{
    if (at->off > ULONG_MAX-count) return CVM_ADDRESS;
    at->off += count;
    return CVM_OK;
}

/* signed_div_rem uses the centered field representative and Python
 * floor division. Starknet accepts a quotient from -bound to +bound, both
 * included, and writes neither cell for any other. So the biased quotient
 * goes from 0 to 2*bound, which is at most 2^128. */
CVM_COLD
static CvmError signed_divrem(Cvm *v, const CvmExpr *refs, const Felt *x, CvmAddr b)
{
    static const Felt one = {{1,0,0,0}};
    static const Felt max_div = {{0,(1UL<<59)+17,0,0}};
    static const Felt max_bound = {{0,1UL<<63,0,0}};
    CvmAddr at;
    Felt div, bound, magnitude, q, r;
    int negative;

    TRY(integer(v,b,&div));
    if (cvm_zero(&div) || less(&max_div,&div)) return CVM_ASSERT;
    TRY(resolve(v,refs+2,&at));
    TRY(integer(v,at,&bound));
    if (less(&max_bound,&bound)) return CVM_ASSERT;
    felt_neg(&magnitude,x);
    negative = less(&magnitude,x);
    if (!negative) magnitude = *x;
    if (!cvm_divrem(q.limb,r.limb,magnitude.limb,4,div.limb)) return CVM_ASSERT;
    if (negative && !cvm_zero(&r)) {
        felt_add(&q,&q,&one);
        felt_sub(&r,&div,&r);
    }
    /* q is the magnitude of the floor quotient. */
    if (less(&bound,&q)) return CVM_ASSERT;
    if (negative) felt_sub(&q,&bound,&q);
    else felt_add(&q,&q,&bound);
    TRY(resolve(v,refs+3,&at));
    TRY(put(v,at,&r));
    TRY(advance(&at,1));
    return put(v,at,&q);
}

/* The two Blake2s layouts mask out four 32-bit words per felt. Keccak
 * keeps the entire quotient after division by 2^64, even for inputs
 * larger than a Uint128. Read both operands before writing to the span. */
CVM_COLD
static CvmError hash_words(Cvm *v, CvmLegacyKind kind, CvmAddr at, CvmAddr low, CvmAddr high)
{
    Felt in[2];
    CvmValue out[8];
    CvmAddr dst[8];
    int i, j, n;
    TRY(integer(v,low,in));
    TRY(integer(v,high,in+1));
    n = kind == CVM_LEGACY_KECCAK_WRITE ? 4 : 8;
    memset(out,0,sizeof out);
    for (i = 0; i < n; ++i) {
        dst[i] = at;
        TRY(advance(dst+i,i));
        out[i].kind = CVM_FELT;
        if (kind == CVM_LEGACY_KECCAK_WRITE) {
            if (i%2) memcpy(out[i].as.f.limb,in[i/2].limb+1,3*sizeof(CvmWord));
            else out[i].as.f.limb[0] = in[i/2].limb[0];
        } else {
            j = kind == CVM_LEGACY_BLAKE_BE ? 7-i : i;
            out[i].as.f.limb[0] = (in[j/4].limb[(j/2)%2] >> (32*(j%2))) & 0xffffffffUL;
        }
    }
    return cvm_hint_commit(v,dst,out,n);
}

/* Keccak packing cuts at 1..5 or 7 bytes, always within the low limb. */
static void split_bytes(Felt *high, Felt *low, const Felt *x, unsigned bytes)
{
    unsigned i, bits;
    bits = bytes*8;
    memset(low,0,sizeof *low);
    low->limb[0] = x->limb[0] & ((1UL<<bits)-1);
    for (i = 0; i < 3; ++i)
        high->limb[i] = (x->limb[i] >> bits) | (x->limb[i+1] << (64-bits));
    high->limb[3] = x->limb[3] >> bits;
}

/* Rust's uint256_add loads both structures even for add_low. Read before
 * publishing either carry so an output cannot supply a missing input. */
CVM_COLD
static CvmError carry(Cvm *v, CvmLegacyKind kind, CvmAddr a, CvmAddr b,
                      CvmAddr low, CvmAddr high)
{
    Felt x, y, t;
    int c;
    TRY(integer(v,a,&x));
    TRY(integer(v,b,&y));
    felt_add(&t,&x,&y);
    c = !u128(&t);
    if (kind != CVM_LEGACY_CARRY_128) {
        TRY(advance(&a,1));
        TRY(advance(&b,1));
        TRY(integer(v,a,&x));
        TRY(integer(v,b,&y));
        if (kind == CVM_LEGACY_CARRY) {
            memset(&t,0,sizeof t);
            t.limb[0] = (CvmWord)c;
            felt_add(&t,&x,&t);
            felt_add(&t,&t,&y);
            TRY(bit(v,high,!u128(&t)));
        }
    }
    return bit(v,low,c);
}

/* Pack sum(cell[i] * 2^(128*i)), without assuming prior range checks.
 * Even a full felt plus the previous carry fits 252 bits. The last
 * two words hold the excess over the nominal width, usually zero. */
CVM_COLD
static CvmError pack(const Cvm *v, CvmAddr at, int count, int expanded, CvmWord *out)
{
    CvmWord lo, hi, extra;
    Felt x;
    int i;
    lo = hi = 0;
    if (expanded) TRY(advance(&at,1)); /* div.b01, div.b23 at +1, +3 */
    for (i = 0; i < count; ++i) {
        if (i) TRY(advance(&at,expanded ? 2 : 1));
        TRY(integer(v,at,&x));
        out[2*i] = x.limb[0]+lo;
        extra = out[2*i] < lo;
        out[2*i+1] = x.limb[1]+hi+extra;
        extra = out[2*i+1] < hi || (extra && out[2*i+1] == hi);
        lo = x.limb[2]+extra;
        hi = x.limb[3]+(lo < x.limb[2]);
    }
    out[2*count] = lo;
    out[2*count+1] = hi;
    return CVM_OK;
}

/* Uint384 and Uint768 truncate each output to exactly 128 bits.
 * Uint256 masks only its low limb. Its high limb is a felt, with value
 * at most p-1 + floor((p-1)/2^128), so it needs at most one reduction. */
CVM_COLD
static CvmError unpack(Cvm *v, CvmAddr at, int count, const CvmWord *in)
{
    static const Felt one = {{1,0,0,0}};
    Felt x;
    int i;
    for (i = 0; i < count; ++i) {
        if (i) TRY(advance(&at,1));
        x.limb[0] = in[2*i];
        x.limb[1] = in[2*i+1];
        x.limb[2] = x.limb[3] = 0;
        if (count == 2 && i == 1) {
            x.limb[2] = in[4];
            x.limb[3] = in[5];
            if (!felt_valid(&x)) {
                x.limb[3] -= (1UL<<59)+17;
                felt_sub(&x,&x,&one);
            }
        }
        TRY(put(v,at,&x));
    }
    return CVM_OK;
}

CVM_COLD
static CvmError divide_wide(Cvm *v, CvmLegacyKind kind, CvmAddr a,
                            CvmAddr div, CvmAddr quotient, CvmAddr remainder)
{
    CvmWord x[14], y[8], q[14], r[8];
    int n, m;
    m = kind == CVM_LEGACY_DIV_384 || kind == CVM_LEGACY_DIV_768 ? 3 : 2;
    n = kind == CVM_LEGACY_DIV_768 ? 6 : m;
    TRY(pack(v,a,n,0,x));
    TRY(pack(v,div,m,kind == CVM_LEGACY_DIV_256_EXPANDED,y));
    if (!cvm_divrem_legacy(q,r,x,2*n+2,y,2*m+2)) return CVM_ASSERT;
    TRY(unpack(v,quotient,n,q));
    return unpack(v,remainder,m,r);
}

/* Match uint256_sub including the Rust fallback for an oversized subtrahend.
 * On underflow Rust first reduces b, then wraps at 256 bits if necessary. */
CVM_COLD
static CvmError subtract_256(Cvm *v, CvmAddr a, CvmAddr b, CvmAddr res)
{
    CvmWord x[6], y[6], z[6], borrow;
    int i;
    TRY(pack(v,a,2,0,x));
    TRY(pack(v,b,2,0,y));
    for (i = 5; i >= 0 && x[i] == y[i]; --i) {}
    if (i >= 0 && x[i] < y[i]) y[4] = y[5] = 0;
    borrow = 0;
    for (i = 0; i < 6; ++i) {
        z[i] = x[i]-y[i]-borrow;
        borrow = x[i] < y[i] || (borrow && x[i] == y[i]);
    }
    if (borrow) z[4] = z[5] = 0;
    return unpack(v,res,2,z);
}

CVM_COLD
static CvmError sqrt_256(Cvm *v, CvmAddr n, CvmAddr root, int as_felt)
{
    Felt in[2], out[5];
    CvmWord x[6];
    TRY(pack(v,n,2,0,x));
    if (x[4] || x[5]) return CVM_ASSERT; /* the root would need 129 bits */
    memset(in,0,sizeof in);
    memcpy(in[0].limb,x,2*sizeof *x);
    memcpy(in[1].limb,x+2,2*sizeof *x);
    if (!cvm_isqrt256(out,in)) return CVM_ASSERT;
    out[0].limb[1] = out[1].limb[0];
    TRY(put(v,root,out));
    if (as_felt) return CVM_OK;
    TRY(advance(&root,1));
    memset(out,0,sizeof *out);
    return put(v,root,out);
}

/* Cairo 0 RandomEcPoint is deterministic in the five input words. The
 * standard hint hashes their 32-byte big-endian encodings, then hashes
 * seed[1..] followed by a ten-byte little-endian trial number. */
CVM_COLD
static CvmError random_point(Frame *f, CvmAddr p, CvmAddr m, CvmAddr q, CvmAddr s)
{
    static const CvmWord initial[] = {
        0x6a09e667UL, 0xbb67ae85UL, 0x3c6ef372UL, 0xa54ff53aUL,
        0x510e527fUL, 0x9b05688cUL, 0x1f83d9abUL, 0x5be0cd19UL
    };
    CvmWord seed[8], block[16], digest[8], high;
    volatile CvmWord *init;
    Cvm *v;
    CvmAddr at;
    Felt x, y, shift;
    size_t i, j;
    v = f->vm;
    /* Keep the two SHA initializations word-sized. Like the 64-byte
     * Pedersen key in builtin.c, an ASan-instrumented AVX-512 stack
     * slot need not be aligned for a full-vector store. */
    init = seed;
    for (i = 0; i < 8; ++i) init[i] = initial[i];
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
        init = digest;
        for (j = 0; j < 8; ++j) init[j] = initial[j];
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

/* Only Cairo 0 rows without a native hint lowering reach this large
 * dispatcher. Keep its switch out of the ordinary Cairo 1 hot path. */
CVM_COLD
CvmError cvm_legacy_hint(Cvm *v, const CvmHint *h, CvmHost *host)
{
    static const Felt one = {{1,0,0,0}};
    Frame *f;
    CvmAddr a, b, c, d, ap;
    CvmValue l, r;
    LegacyScope *scope;
    CvmLegacyKind kind;
    unsigned bytes;
    Felt x, y, q, rem;
    f = host->context;
    kind = f->image->legacy[h-f->image->hints->hints];
    switch (kind) {
    case CVM_LEGACY_ENTER: return enter(f,NULL);
    case CVM_LEGACY_EXIT:
        if (!f->scope_count) return CVM_ASSERT;
        v->excluded_arc = f->machine->scopes[--f->scope_count].outer_arc;
        return CVM_OK;
    case CVM_LEGACY_ARC_LAST: return v->excluded_arc == 3 ? CVM_OK : CVM_ASSERT;
    default: break;
    }
    TRY(resolve(v,h->args,&a));
    if (kind == CVM_LEGACY_CONTINUE) {
        if (!f->scope_count) return CVM_ASSERT;
        scope = f->machine->scopes+f->scope_count-1;
        if (!scope->has_n) return CVM_ASSERT;
        /* Rust's memcpy and memset share a field-valued scope counter. */
        if (scope->n.limb[0]) --scope->n.limb[0];
        else felt_sub(&scope->n,&scope->n,&one);
        return bit(v,a,!cvm_zero(&scope->n));
    }
    if (kind == CVM_LEGACY_NOT_EQUAL) {
        TRY(resolve(v,h->args+1,&b));
        l = cvm_read(v,a);
        r = cvm_read(v,b);
        if (!l.kind || l.kind != r.kind ||
            (l.kind == CVM_PTR && l.as.p.seg != r.as.p.seg)) return CVM_OPERAND;
        return cvm_equal(&l,&r) ? CVM_ASSERT : CVM_OK;
    }
    ap.seg = 1;
    ap.off = v->r.ap;
    switch (kind) {
    case CVM_LEGACY_BLAKE_SMALL:
        TRY(resolve(v,h->args+1,&b));
        l = cvm_read(v,a);
        r = cvm_read(v,b);
        if (l.kind != CVM_PTR || r.kind != CVM_PTR) return CVM_OPERAND;
        if (SAME(l.as.p,r.as.p)) return bit(v,ap,0);
        TRY(integer(v,r.as.p,&x));
        return bit(v,ap,FITS_WORD(x) && x.limb[0] < (1UL<<63));
    case CVM_LEGACY_BLAKE_LE: case CVM_LEGACY_BLAKE_BE: case CVM_LEGACY_KECCAK_WRITE:
        l = cvm_read(v,a);
        if (l.kind != CVM_PTR) return CVM_OPERAND;
        TRY(resolve(v,h->args+1,&b));
        TRY(resolve(v,h->args+2,&c));
        return hash_words(v,kind,l.as.p,b,c);
    case CVM_LEGACY_KECCAK_INPUT_3: case CVM_LEGACY_KECCAK_INPUT_6:
    case CVM_LEGACY_KECCAK_INPUT_9: case CVM_LEGACY_KECCAK_INPUT_12:
    case CVM_LEGACY_KECCAK_INPUT_15:
        l = cvm_read(v,a);
        if (l.kind != CVM_PTR) return CVM_OPERAND;
        bytes = kind-CVM_LEGACY_KECCAK_INPUT_3+1;
        TRY(advance(&l.as.p,3*bytes));
        TRY(integer(v,l.as.p,&x));
        TRY(resolve(v,h->args+1,&b));
        TRY(resolve(v,h->args+2,&c));
        split_bytes(&q,&rem,&x,bytes);
        TRY(put(v,b,&q));
        return put(v,c,&rem);
    case CVM_LEGACY_ARCS:
        /* Cairo 0 asserts a <= b on canonical integers before performing
         * the same arc split that Cairo 1 requests without the assertion. */
        TRY(resolve(v,h->args+1,&b));
        TRY(integer(v,b,&x));
        TRY(resolve(v,h->args+2,&c));
        TRY(integer(v,c,&y));
        l = cvm_read(v,a);
        if (l.kind != CVM_PTR) return CVM_OPERAND;
        if (less(&y,&x)) return CVM_ASSERT;
        return cvm_hint_arcs(v,l.as.p,&x,&y);
    case CVM_LEGACY_NN_256: case CVM_LEGACY_NN_384:
        TRY(advance(&a,kind == CVM_LEGACY_NN_256 ? 1 : 2));
        TRY(integer(v,a,&x));
        return bit(v,ap,u128(&x) && !(x.limb[1] >> 63));
    case CVM_LEGACY_SQRT_256: case CVM_LEGACY_SQRT_256_FELT:
        TRY(resolve(v,h->args+1,&b));
        return sqrt_256(v,a,b,kind == CVM_LEGACY_SQRT_256_FELT);
    case CVM_LEGACY_CARRY_LOW: case CVM_LEGACY_CARRY_128:
    case CVM_LEGACY_CARRY: case CVM_LEGACY_SUB_256: case CVM_LEGACY_ECDSA:
        TRY(resolve(v,h->args+1,&b));
        TRY(resolve(v,h->args+2,&c));
        if (kind == CVM_LEGACY_ECDSA) return signature(f,a,b,c);
        if (kind == CVM_LEGACY_SUB_256) return subtract_256(v,a,b,c);
        d = c;
        if (kind == CVM_LEGACY_CARRY) TRY(resolve(v,h->args+3,&d));
        return carry(v,kind,a,b,c,d);
    case CVM_LEGACY_POINT:
    case CVM_LEGACY_DIV_256: case CVM_LEGACY_DIV_256_EXPANDED:
    case CVM_LEGACY_DIV_384: case CVM_LEGACY_DIV_768:
        TRY(resolve(v,h->args+1,&b));
        TRY(resolve(v,h->args+2,&c));
        TRY(resolve(v,h->args+3,&d));
        if (kind == CVM_LEGACY_POINT) return random_point(f,a,b,c,d);
        return divide_wide(v,kind,a,b,c,d);
    case CVM_LEGACY_POW_BIT:
        /* Previous PowLocals.exp is the fifth member, locs.bit the first. */
        TRY(advance(&a,4));
        break;
    default: break;
    }
    TRY(integer(v,a,&x));
    /* These know the bound of a range check from the builtin. */
    if ((kind == CVM_LEGACY_NN || kind == CVM_LEGACY_IS_NN || kind == CVM_LEGACY_IS_NN_OUT ||
         kind == CVM_LEGACY_SIGNED_DIVREM ||
         kind == CVM_LEGACY_DIVREM || kind == CVM_LEGACY_POSITIVE) && !has_range_check(f))
        return CVM_BUILTIN;
    switch (kind) {
    case CVM_LEGACY_MEMCPY: return enter(f,&x);
    case CVM_LEGACY_IS_ZERO: return cvm_zero(&x) ? CVM_OK : CVM_ASSERT;
    case CVM_LEGACY_KECCAK_PARTIAL: return bit(v,ap,FITS_WORD(x) && x.limb[0] < 8);
    case CVM_LEGACY_PARITY: return bit(v,ap,(int)(x.limb[0]&1));
    case CVM_LEGACY_GE_2: return bit(v,ap,!FITS_WORD(x) || x.limb[0] >= 2);
    case CVM_LEGACY_GE_10: return bit(v,ap,!FITS_WORD(x) || x.limb[0] >= 10);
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
    case CVM_LEGACY_SHA_WORD: return bit(v,b,!FITS_WORD(x) || x.limb[0] >= 4);
    case CVM_LEGACY_KECCAK_WORD: return bit(v,b,!FITS_WORD(x) || x.limb[0] >= 8);
    case CVM_LEGACY_KECCAK_BYTES:
        if (!FITS_WORD(x)) return CVM_ASSERT;
        TRY(resolve(v,h->args+2,&c));
        y = x;
        y.limb[0] /= 8;
        x.limb[0] %= 8;
        TRY(put(v,b,&y));
        return put(v,c,&x);
    case CVM_LEGACY_KECCAK_OUTPUT:
        TRY(resolve(v,h->args+2,&c));
        TRY(resolve(v,h->args+3,&d));
        split_bytes(&q,&rem,&x,7);
        memset(&y,0,sizeof y);
        y.limb[0] = q.limb[2];
        y.limb[1] = q.limb[3];
        q.limb[2] = q.limb[3] = 0;
        TRY(put(v,b,&y));
        TRY(put(v,c,&q));
        return put(v,d,&rem);
    case CVM_LEGACY_BITS:
        memset(&y,0,sizeof y);
        y.limb[0] = bit_length(&x);
        return put(v,b,&y);
    case CVM_LEGACY_POW_BIT: return bit(v,b,(int)(x.limb[0]&1));
    case CVM_LEGACY_POSITIVE:
        if (u128(&x)) return bit(v,b,!cvm_zero(&x));
        felt_neg(&y,&x);
        return u128(&y) ? bit(v,b,0) : CVM_ASSERT;
    case CVM_LEGACY_ASSERT_LE: case CVM_LEGACY_ASSERT_LE_08:
    case CVM_LEGACY_ASSERT_LT: case CVM_LEGACY_IS_LE:
        TRY(integer(v,b,&y));
        if (kind == CVM_LEGACY_IS_LE) return bit(v,ap,less(&y,&x));
        if (kind == CVM_LEGACY_ASSERT_LT) return less(&x,&y) ? CVM_OK : CVM_ASSERT;
        if (less(&y,&x)) return CVM_ASSERT;
        if (kind == CVM_LEGACY_ASSERT_LE) return CVM_OK;
        if (!has_range_check(f)) return CVM_BUILTIN;
        TRY(resolve(v,h->args+2,&c));
        felt_sub(&rem,&y,&x);
        return bit(v,c,u128(&x) && u128(&rem));
    case CVM_LEGACY_SPLIT_INT:
        TRY(integer(v,b,&y));
        TRY(resolve(v,h->args+2,&c));
        TRY(integer(v,c,&q));
        TRY(resolve(v,h->args+3,&d));
        r = cvm_read(v,d);
        if (r.kind != CVM_PTR) return CVM_OPERAND;
        if (!cvm_divrem(NULL,rem.limb,x.limb,4,y.limb)) return CVM_ASSERT;
        if (!less(&rem,&q)) return over(&rem,&q);
        return put(v,r.as.p,&rem);
    case CVM_LEGACY_IS_250: return bit(v,b,!(x.limb[3] >> 58));
    case CVM_LEGACY_IS_SMALL:
        return bit(v,b,!(x.limb[3] >> 59) && (x.limb[3] != (1UL<<59)-1 ||
                   x.limb[2] != ULONG_MAX || x.limb[1] != ULONG_MAX ||
                   x.limb[0] < ULONG_MAX-255));
    case CVM_LEGACY_SQRT:
        if (x.limb[3] >> 58) return over(&x,&two_250);
        if (!cvm_isqrt(&y,&x)) return CVM_ASSERT;
        return put(v,b,&y);
    case CVM_LEGACY_SPLIT_64:
        TRY(resolve(v,h->args+2,&c));
        y.limb[0] = x.limb[1];
        y.limb[1] = x.limb[2];
        y.limb[2] = x.limb[3];
        y.limb[3] = 0;
        x.limb[1] = x.limb[2] = x.limb[3] = 0;
        TRY(put(v,b,&y));
        return put(v,c,&x);
    case CVM_LEGACY_SPLIT_FELT: case CVM_LEGACY_SPLIT_128:
    case CVM_LEGACY_SPLIT:
        if (kind == CVM_LEGACY_SPLIT && x.limb[3] >> 58) return over(&x,&two_250);
        TRY(resolve(v,h->args+2,&c));
        memset(&y,0,sizeof y);
        y.limb[0] = x.limb[2];
        y.limb[1] = x.limb[3];
        x.limb[2] = x.limb[3] = 0;
        TRY(put(v,b,&y));
        return put(v,c,&x);
    case CVM_LEGACY_SIGNED_DIVREM: return signed_divrem(v,h->args,&x,b);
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
