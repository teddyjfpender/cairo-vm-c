#include <string.h>
#include "encode.h"
#include "internal.h"

#if CHAR_BIT != 8
#error "Encoded Cairo records need 8-bit bytes"
#endif

typedef struct {
    unsigned char data[7680];
    size_t n;
    CvmBytes sink;
    void *ctx;
} Buffer;

static CvmError flush(Buffer *b)
{
    CvmError e;
    if (!b->n) return CVM_OK;
    e = b->sink(b->ctx,b->data,b->n);
    b->n = 0;
    return e;
}

/* On most machines a word has its bytes in the order of the file already. */
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define SAME_ORDER
#endif

static void emit(Buffer *b, CvmWord x)
{
#ifdef SAME_ORDER
    memcpy(b->data+b->n,&x,sizeof x);
    b->n += sizeof x;
#else
    int i;
    for (i = 0; i < 8; ++i) {
        b->data[b->n++] = (unsigned char)x;
        x >>= 8;
    }
#endif
}

static CvmError cell(void *ctx, CvmWord key, const Felt *f)
{
    Buffer *b;
    int i;
    b = ctx;
    emit(b,key);
    for (i = 0; i < 4; ++i) emit(b,f->limb[i]);
    return b->n == sizeof b->data ? flush(b) : CVM_OK;
}

CvmError cvm_encode_memory(const Cvm *v, const CvmRange *r, size_t count,
                           CvmBytes sink, void *ctx)
{
    Buffer b;
    CvmError e;
    if (!sink) return CVM_OPERAND;
    b.n = 0;
    b.sink = sink;
    b.ctx = ctx;
    e = cvm_relocate_memory(v,r,count,cell,&b);
    return e ? e : flush(&b);
}

CvmError cvm_encode_trace(const CvmRange *r, size_t count, const CvmRegs *trace,
                          size_t steps, CvmBytes sink, void *ctx)
{
    Buffer b;
    CvmAbsolute row;
    CvmError e;
    size_t i;
    if (!r || !sink || (!trace && steps)) return CVM_OPERAND;
    b.n = 0;
    b.sink = sink;
    b.ctx = ctx;
    for (i = 0; i < steps; ++i) {
        e = cvm_relocate_regs(r,count,trace[i],&row);
        if (e) return e;
        emit(&b,row.ap);
        emit(&b,row.fp);
        emit(&b,row.pc);
        if (b.n == sizeof b.data) {
            e = flush(&b);
            if (e) return e;
        }
    }
    return flush(&b);
}

/* memory.bin in a Cairo PIE keeps segment identifiers. Addresses have
 * a 63-bit payload. A pointer uses the same payload and bit 255. */
#define PIE_TAG 0x8000000000000000UL
#define PIE_LIMIT 0x800000000000UL

static CvmWord load_word(const unsigned char *p)
{
    CvmWord x;
#ifdef SAME_ORDER
    memcpy(&x,p,sizeof x);
#else
    int i;
    x = 0;
    for (i = 7; i >= 0; --i) x = (x << 8) | p[i];
#endif
    return x;
}

static int pie_address(CvmAddr a, CvmWord *out)
{
    if ((CvmWord)a.seg >= 65536 || a.off >= PIE_LIMIT) return 0;
    *out = ((CvmWord)a.seg << 47) | a.off;
    return 1;
}

CVM_COLD
CvmError cvm_encode_pie(const Cvm *v, CvmBytes sink, void *ctx)
{
    Buffer b;
    CvmAddr a;
    CvmValue x;
    CvmWord key;
    Felt value;
    CvmError e;
    if (!v || !sink || v->count > 65536) return CVM_OPERAND;
    if (v->temp_count) return CVM_ADDRESS;
    b.n = 0;
    b.sink = sink;
    b.ctx = ctx;
    for (a.seg = 0; (size_t)a.seg < v->count; ++a.seg) {
        for (a.off = 0; a.off < cvm_size(v,a.seg); ++a.off) {
            x = cvm_read(v,a);
            if (x.kind == CVM_EMPTY) continue;
            if (!pie_address(a,&key)) return CVM_ADDRESS;
            if (x.kind == CVM_PTR) {
                if ((CvmWord)x.as.p.seg >= v->count ||
                    !pie_address(x.as.p,&value.limb[0])) return CVM_ADDRESS;
                value.limb[1] = value.limb[2] = 0;
                value.limb[3] = PIE_TAG;
            } else value = x.as.f;
            e = cell(&b,key | PIE_TAG,&value);
            if (e) return e;
        }
    }
    return flush(&b);
}

static CvmAddr unpack(CvmWord x)
{
    CvmAddr a;
    a.seg = (long)((x >> 47) & 65535);
    a.off = x & (PIE_LIMIT-1);
    return a;
}

CVM_COLD
static CvmError pie_record(const unsigned char *data, CvmAddr *a, CvmValue *x)
{
    CvmWord low, hi;
    *a = unpack(load_word(data));
    low = load_word(data+8);
    hi = load_word(data+32);
    if (hi & PIE_TAG) {
        if (hi != PIE_TAG || (low & PIE_TAG) || load_word(data+16) ||
            load_word(data+24)) return CVM_OPERAND;
        x->kind = CVM_PTR;
        x->as.p = unpack(low);
    } else {
        x->kind = CVM_FELT;
        x->as.f.limb[0] = low;
        x->as.f.limb[1] = load_word(data+16);
        x->as.f.limb[2] = load_word(data+24);
        x->as.f.limb[3] = hi;
    }
    return CVM_OK;
}

/* Preflight the complete sorted stream. Unique addresses mean validating
 * against the initial state suffices for every write. The caller keeps the
 * bytes immutable across both passes. */
CVM_COLD
CvmError cvm_load_pie(Cvm *v, const unsigned char *data, size_t n)
{
    CvmWord prev, key;
    CvmAddr a;
    CvmValue x = { CVM_FELT, {{{0,0,0,0}}} };
    size_t i;
    if (!v || (!data && n) || n % 40 || v->count > 65536) return CVM_OPERAND;
    prev = PIE_TAG-1;
    for (i = 0; i < n; i += 40) {
        key = load_word(data+i);
        if (key <= prev) return CVM_ADDRESS;
        prev = key;
        TRY(pie_record(data+i,&a,&x));
        if (x.kind == CVM_PTR && ((size_t)x.as.p.seg >= v->count ||
            x.as.p.off > v->segments[x.as.p.seg].cap)) return CVM_ADDRESS;
        TRY(cvm_check(v,a,&x));
    }
    for (i = 0; i < n; i += 40) {
        TRY(pie_record(data+i,&a,&x));
        cvm_put(v,a,&x);
    }
    return CVM_OK;
}
