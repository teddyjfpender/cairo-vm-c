#include <string.h>
#include "internal.h"
#include "poseidon.h"
#include "poseidon_batch.h"
#include "keccak.h"
#include "modulo.h"

typedef struct { unsigned inputs, width; } Layout;
static const Layout layouts[] = {
    {0,0}, {1,1}, {1,1}, {1,1}, {2,5}, {2,3}, {3,6}, {5,7}, {8,16}, {3,3}, {2,2}, {7,7}, {7,7}
};

void cvm_use_table(Cvm *v, const CvmPedersenTable *table)
{
    v->table = table;
}

CVM_COLD
CvmError cvm_bind(Cvm *v, long seg, CvmBuiltin kind)
{
    Segment *s;
    CvmValue zero = {CVM_FELT, {{{0,0,0,0}}}};
    if (seg < 2 || (size_t)seg >= v->count) return CVM_ADDRESS;
    s = v->segments+seg;
    if (kind < CVM_OUTPUT || kind > CVM_MUL_MOD ||
        s->used || s->builtin || s->arena_info) return CVM_BUILTIN;
    if (kind == CVM_ARENA) {
        if (seg < 3 || s[-1].builtin || s[-1].used || s[-1].arena_info)
            return CVM_BUILTIN;
        if (s->cap < 3) return CVM_LIMIT;
        s[-1].arena_info = 1;
        s->data[0].kind = CVM_PTR;
        s->data[0].as.p.seg = seg-1;
        s->data[0].as.p.off = 0;
        s->data[1] = s->data[2] = zero;
        s->used = 3;
    }
    s->builtin = kind;
    return CVM_OK;
}

CVM_COLD
CvmError cvm_signatures(Cvm *v, long seg, const CvmSignature *s, size_t n)
{
    if (seg < 2 || (size_t)seg >= v->count) return CVM_ADDRESS;
    if (v->segments[seg].builtin != CVM_ECDSA || (!s && n) ||
        n > v->segments[seg].cap/2) return CVM_BUILTIN;
    v->segments[seg].signatures = s;
    v->segments[seg].signature_count = n;
    return CVM_OK;
}

CvmError cvm_validate_value(CvmBuiltin kind, const CvmValue *x)
{
    if (kind == CVM_RANGE128 || kind == CVM_RANGE96) {
        if (x->kind != CVM_FELT || x->as.f.limb[3] || x->as.f.limb[2] ||
            (kind == CVM_RANGE96 && x->as.f.limb[1] >> 32)) return CVM_BUILTIN;
    }
    return CVM_OK;
}

/* The rule of the Cairo 0 VM for a cell x of an ECDSA segment, applied when it is
 * written: a key is a felt, and with its message there it must have a signature
 * from a hint that ran before. A message may wait for its key, and is a felt if
 * the key came first. No rule looks at a pointer that came before its key. */
CvmError cvm_signed(const Cvm *v, CvmAddr a, const CvmValue *x)
{
    const Segment *s;
    const CvmValue *key, *message, *other;
    SignedPair *p;
    if ((size_t)a.seg >= v->count || v->segments[a.seg].builtin != CVM_ECDSA) return CVM_OK;
    s = v->segments+a.seg;
    other = (a.off^1) < s->used ? s->data+(a.off^1) : NULL;
    key = a.off & 1 ? other : x;
    message = a.off & 1 ? x : other;
    if (a.off & 1) {
        if (!key || key->kind != CVM_FELT) return CVM_OK;
        if (message->kind != CVM_FELT) return CVM_BUILTIN;
    } else {
        if (key->kind != CVM_FELT) return CVM_BUILTIN;
        if (!message || message->kind != CVM_FELT) return CVM_OK;
    }
    if (a.off/2 >= v->signed_count) return CVM_BUILTIN;
    p = v->pairs_signed+a.off/2;
    if (p->good) return CVM_OK;
    if (!p->given || !cvm_ecdsa_fast(&key->as.f,&message->as.f,&p->signature.r,
                                     &p->signature.s,v->curve)) return CVM_BUILTIN;
    p->good = 1;
    return CVM_OK;
}

/* An explicit cross-frame result cache owns its own accounting. Otherwise
 * remember only results we computed here. A supplied output must still be
 * compared against that result by cvm_validate. */
static int pedersen(const Cvm *v, size_t index, Felt *out, const Felt in[2])
{
    PairResult *pair, *other;
    CvmWord bit;
    size_t i;
    if (v->cache || index >= CVM_PAIRS) return cvm_hash_pair(v,out,in);
    pair = v->pairs->slots + index;
    bit = 1UL << index;
    if ((v->pairs->valid & bit) && !memcmp(pair->input,in,sizeof pair->input)) {
        *out = pair->output;
        return 1;
    }
    /* A second row may repeat a storage key within the same frame.
       Look only in earlier computed slots of this bounded prefix. */
    for (i = 0; i < index; ++i) {
        other = v->pairs->slots + i;
        if ((v->pairs->valid & (1UL << i)) &&
            !memcmp(other->input,in,sizeof other->input)) {
            *out = other->output;
            *pair = *other;
            v->pairs->valid |= bit;
            return 1;
        }
    }
    if (!cvm_pedersen_memo(out,in,v->table,&v->pairs->prefix)) return 0;
    /* Copy by value. GCC 14 with ASan and AVX-512 otherwise lowers
       a 64-byte memcpy here to an aligned load from the stack. */
    pair->input[0] = in[0];
    pair->input[1] = in[1];
    pair->output = *out;
    v->pairs->valid |= bit;
    return 1;
}

static CvmError instance(const Cvm *v, const Segment *s, size_t base,
                         Felt out[8], int validating)
{
    Felt in[8];
    Layout l;
    const CvmValue *cell;
    InstanceResult *last;
    size_t slot = 0;
    unsigned i;
    int valid;
    l = layouts[s->builtin];
    /* Follow Lean's left-to-right input checks. A missing later cell
     * must not mask an earlier type or Keccak width violation. */
    if (base > s->used) return CVM_MISSING;
    for (i = 0; i < l.inputs; ++i) {
        if (i >= s->used-base) return CVM_MISSING;
        cell = &s->data[base+i];
        if (!cell->kind) return CVM_MISSING;
        if (cell->kind != CVM_FELT) {
            /* These two deduction contracts report no candidate for
             * a non-felt input. See unanswered(). */
            if (s->builtin == CVM_BITWISE || s->builtin == CVM_PEDERSEN)
                return CVM_MISSING;
            return CVM_BUILTIN;
        }
        in[i] = cell->as.f;
        if (s->builtin == CVM_KECCAK && (in[i].limb[3] >> 8))
            return CVM_BUILTIN;
    }
    /* Both coordinates (or multiple words) may be requested independently
     * and then checked at the stop pointer. Cache only computed outputs.
     * The caller still checks each supplied cell against the expected word. */
    last = NULL;
    if (s->builtin == CVM_EC_OP || s->builtin == CVM_KECCAK ||
        s->builtin == CVM_POSEIDON) {
        slot = (base/l.width) % CVM_RESULTS;
        last = v->results->slots + slot;
        if (v->results->kind[slot] == s->builtin &&
            !memcmp(in,last->input,l.inputs*sizeof(Felt))) {
            memcpy(out,last->output,(l.width-l.inputs)*sizeof(Felt));
            return CVM_OK;
        }
        /* Validation visits rows in ascending order. On a miss avoid
         * evicting a later computed output before it can be verified.
         * This matters for segments larger than CVM_RESULTS and for
         * multiple builtin kinds sharing the same slot. */
        if (validating && v->results->kind[slot] != CVM_NONE) last = NULL;
    }
    switch (s->builtin) {
    case CVM_ECDSA:
        if (base/2 >= s->signature_count) return CVM_MISSING;
        valid = cvm_ecdsa_fast(in, in+1, &s->signatures[base/2].r,
                               &s->signatures[base/2].s, v->curve);
        break;
    case CVM_BITWISE:
        if ((in[0].limb[3] | in[1].limb[3]) >> 59) return CVM_BUILTIN;
        for (i = 0; i < 4; ++i) {
            out[0].limb[i] = in[0].limb[i] & in[1].limb[i];
            out[1].limb[i] = in[0].limb[i] ^ in[1].limb[i];
            out[2].limb[i] = in[0].limb[i] | in[1].limb[i];
        }
        return CVM_OK;
    case CVM_POSEIDON:
        valid = v->cache ? cvm_cached_poseidon(v->cache,out,in) : cvm_poseidon(out,in);
        break;
    case CVM_PEDERSEN: valid = pedersen(v,base/l.width,out,in); break;
    case CVM_EC_OP: valid = cvm_ec_op_fast(out,in,v->curve,v->bases); break;
    case CVM_KECCAK: valid = cvm_keccak(out,in); break;
    default: return CVM_BUILTIN;
    }
    if (!valid) return CVM_BUILTIN;
    if (last) {
        memcpy(last->input,in,l.inputs*sizeof(Felt));
        memcpy(last->output,out,(l.width-l.inputs)*sizeof(Felt));
        v->results->kind[slot] = s->builtin;
    }
    return CVM_OK;
}

CvmError cvm_deduce(const Cvm *v, CvmAddr a, CvmValue *r)
{
    const Segment *s;
    Layout l;
    size_t pos;
    Felt out[8];
    if ((unsigned long)a.seg >= v->count) return CVM_ADDRESS;
    s = v->segments+a.seg;
    l = layouts[s->builtin];
    if (l.width == l.inputs) return CVM_MISSING;
    pos = a.off % l.width;
    if (pos < l.inputs) return CVM_MISSING;
    if (a.off >= s->cap) return FULL(v,a.seg);
    if (s->builtin == CVM_BITWISE) {
        /* Deduction requests one output. Keep instance() as the
         * independent full-width check at the stop pointer. */
        size_t base = a.off-pos;
        const CvmValue *in;
        unsigned i;
        if (s->used < base+2) return CVM_MISSING;
        in = s->data+base;
        if (in[0].kind != CVM_FELT || in[1].kind != CVM_FELT) return CVM_MISSING;
        if ((in[0].as.f.limb[3] | in[1].as.f.limb[3]) >> 59) return CVM_BUILTIN;
        for (i = 0; i < 4; ++i) {
            CvmWord x = in[0].as.f.limb[i], y = in[1].as.f.limb[i];
            out[0].limb[i] = pos == 2 ? x & y : pos == 3 ? x ^ y : x | y;
        }
        r->kind = CVM_FELT;
        r->as.f = out[0];
        return CVM_OK;
    }
    TRY(instance(v,s,a.off-pos,out,0));
    r->kind = CVM_FELT;
    r->as.f = out[pos-l.inputs];
    return CVM_OK;
}

#ifdef CVM_USE_INT128
/* A cold table-backed segment can share a final inversion. Never bypass
 * the worker cache, overwrite a previous memo or insert a repeated row.
 * Keep prefix changes private until every supplied output agrees. Any
 * miss here resumes the ordinary path at the first uncommitted row. */
static __attribute__((noinline)) size_t settle_pairs(const Cvm *v, Segment *s,
                                                      size_t base, int fill)
{
    Felt in[2*CVM_PED_GROUP], out[CVM_PED_GROUP];
    PairMemo *m = v->pairs;
    PedersenPrefix prefix;
    CvmValue *cell;
    size_t n, i, j, index;

    n = (s->used-base+1)/3;
    if (n > CVM_PED_GROUP) n = CVM_PED_GROUP;
    if (n < 2 || n > (s->cap-base)/3) return 0;
    for (i = 0; i < n; ++i) {
        cell = s->data+base+3*i;
        if (cell[0].kind != CVM_FELT || cell[1].kind != CVM_FELT) return 0;
        in[2*i] = cell[0].as.f;
        in[2*i+1] = cell[1].as.f;
        index = base/3+i;
        if (index >= CVM_PAIRS) continue;
        if (m->valid & (1UL << index)) return 0;
        for (j = 0; j < base/3; ++j)
            if ((m->valid & (1UL << j)) &&
                !memcmp(m->slots[j].input,in+2*i,2*sizeof(Felt))) return 0;
        for (j = 0; j < i; ++j)
            if (!memcmp(in+2*j,in+2*i,2*sizeof(Felt))) return 0;
    }
    if (m->prefix.valid) prefix = m->prefix;
    else memset(&prefix,0,sizeof prefix);
    if (!cvm_pedersen_group(out,in,n,v->table,&prefix)) return 0;
    for (i = 0; i < n && base+3*i+2 < s->used; ++i) {
        cell = s->data+base+3*i+2;
        if (cell->kind && (cell->kind != CVM_FELT ||
            memcmp(&cell->as.f,out+i,sizeof(Felt)))) return 0;
    }
    m->prefix = prefix;
    for (i = 0; i < n; ++i) {
        index = base/3+i;
        if (index < CVM_PAIRS) {
            m->slots[index].input[0] = in[2*i];
            m->slots[index].input[1] = in[2*i+1];
            m->slots[index].output = out[i];
            m->valid |= 1UL << index;
        }
        cell = s->data+base+3*i+2;
        if (fill && (base+3*i+2 >= s->used || !cell->kind)) {
            cell->kind = CVM_FELT;
            cell->as.f = out[i];
        }
    }
    if (fill && s->used < base+3*n) s->used = base+3*n;
    return 3*n;
}
#endif

#ifdef CVM_POSEIDON_BATCH
/* A final scan may see a long run of independent, already written rows.
 * Use only complete inputs and preserve both caches. On an invalid input,
 * cached result or output mismatch, leave the segment untouched and let
 * instance() produce its usual ordered result, including partial fills. */
static __attribute__((noinline)) int settle_batch(const Cvm *v, Segment *s,
                                                  size_t base, size_t rows,
                                                  int fill)
{
    Felt row[24], input[3];
    const CvmValue *src;
    CvmValue *dst;
    InstanceResult *entry;
    size_t i, j, slot;

    for (i = 0; i < rows; ++i) {
        src = s->data + base + 6*i;
        for (j = 0; j < 3; ++j) {
            if (src[j].kind != CVM_FELT || !felt_valid(&src[j].as.f)) return 0;
            row[3*i+j] = src[j].as.f;
        }
        slot = (base/6+i) % CVM_RESULTS;
        if (v->results->kind[slot] == CVM_POSEIDON &&
            !memcmp(row+3*i,v->results->slots[slot].input,3*sizeof(Felt)))
            return 0;
        if (v->cache && cvm_poseidon_probe(v->cache,row+3*i,NULL)) return 0;
    }
    /* Padding is private to the kernel. Never inspect segment cells
     * or touch a cache entry for a lane beyond the last real row. */
    if (rows < 8) memset(row+3*rows,0,(8-rows)*3*sizeof(Felt));
    cvm_poseidon_batch(row);
    for (i = 0; i < rows; ++i) {
        src = s->data + base + 6*i + 3;
        for (j = 0; j < 3 && base+6*i+3+j < s->used; ++j) {
            if (!src[j].kind) continue;
            if (src[j].kind != CVM_FELT ||
                memcmp(&src[j].as.f,row+3*i+j,sizeof(Felt))) return -1;
        }
    }
    for (i = 0; i < rows; ++i) {
        src = s->data + base + 6*i;
        slot = (base/6+i) % CVM_RESULTS;
        for (j = 0; j < 3; ++j) input[j] = src[j].as.f;
        if (v->cache) cvm_poseidon_probe(v->cache,input,row+3*i);
        if (v->results->kind[slot] == CVM_NONE) {
            entry = v->results->slots + slot;
            memcpy(entry->input,input,sizeof input);
            memcpy(entry->output,row+3*i,3*sizeof(Felt));
            v->results->kind[slot] = CVM_POSEIDON;
        }
        if (fill) {
            dst = s->data + base + 6*i + 3;
            for (j = 0; j < 3; ++j) {
                if (base+6*i+3+j < s->used && dst[j].kind) continue;
                dst[j].kind = CVM_FELT;
                dst[j].as.f = row[3*i+j];
            }
        }
    }
    if (fill && s->used < base+6*rows) s->used = base+6*rows;
    return 1;
}
#endif

/* The Rust VM lets an instance of these two stand when an input is a pointer,
 * whatever its outputs are. It only fails when a program reads one. */
static int unanswered(const Segment *s, size_t base)
{
    return (s->builtin == CVM_BITWISE || s->builtin == CVM_PEDERSEN) &&
           s->used-base > 1 && s->data[base].kind && s->data[base+1].kind;
}

/* fill also writes the outputs that are missing. They are computed here anyway.
 * Without it nothing is written, which is what cvm_validate promises. */
static CvmError settle(const Cvm *v, long seg, CvmAddr *stop, int fill)
{
    Segment *s;
    CvmError e;
    Layout l;
    size_t base, i;
    CvmValue x;
    Felt out[8];
#ifdef CVM_POSEIDON_BATCH
#ifdef CVM_IFMA_RUNTIME
    int batch = cvm_poseidon_width() == 8 ? 0 : -1;
#else
    int batch = 0;
#endif
#endif
    if (seg < 2 || (size_t)seg >= v->count) return CVM_ADDRESS;
    s = v->segments+seg;
    l = layouts[s->builtin];
    if (!l.width) return CVM_BUILTIN;
    base = 0;
    if (s->builtin == CVM_OUTPUT) base = s->used;
    if (s->builtin == CVM_RANGE128 || s->builtin == CVM_RANGE96) {
        /* A range cell is its own complete instance. Check it directly
         * without copying a field value into the general builtin path. */
        for (; base < s->used; ++base) {
            if (!s->data[base].kind) return CVM_MISSING;
            TRY(cvm_validate_value(s->builtin,s->data+base));
        }
    }
    if (s->builtin == CVM_ADD_MOD || s->builtin == CVM_MUL_MOD) {
        if (!cvm_mod_segment(v,seg,s->builtin == CVM_MUL_MOD)) return CVM_BUILTIN;
        base = s->used;
    }
    if (s->builtin == CVM_ECDSA && v->sign_at_write) {
        /* Nearly all are known to be good. A pair that some write put there
         * without the rule is checked now. */
        for (stop->seg = seg; base < s->used; base += 2) {
            if (base+1 >= s->used || !s->data[base].kind || !s->data[base+1].kind)
                return CVM_MISSING;
            stop->off = base;
            TRY(cvm_signed(v,*stop,s->data+base));
        }
    }
    if (s->builtin == CVM_ARENA) base = 3 + (s->used-3+2)/3*3;
#ifdef CVM_USE_INT128
    if (s->builtin == CVM_PEDERSEN && v->table && !v->cache) {
        size_t consumed;
        while (base < s->used && s->used-base >= 5 && (consumed = settle_pairs(v,s,base,fill)) != 0)
            base += consumed;
    }
#endif
    while (base < s->used) {
#ifdef CVM_POSEIDON_BATCH
        /* Count complete input triples, including a final row whose
         * outputs have not been written. Below three rows prefer scalar.
         * After a mismatch (-1), finish in order up to the first error
         * without recomputing overlapping batches. A cache hit (0)
         * requires only one scalar row before we can try again. */
        if (s->builtin == CVM_POSEIDON && batch >= 0 && s->used-base >= 15) {
            size_t rows = s->used-base >= 45 ? 8 : (s->used-base+3)/6;
            if (s->cap-base >= 6*rows) {
                batch = settle_batch(v,s,base,rows,fill);
                if (batch > 0) {
                    base += 6*rows;
                    continue;
                }
            }
        }
#endif
        e = instance(v,s,base,out,1);
        if (e == CVM_MISSING && !fill && unanswered(s,base)) {
            base += l.width;
            continue;
        }
        if (e) return e;
        if (fill) {
            if (s->cap-base < l.width) return FULL(v,seg);
            if (s->used-base < l.width) s->used = base+l.width;
        }
        for (i = l.inputs; i < l.width && base+i < s->used; ++i) {
            if (!s->data[base+i].kind && !fill) continue;
            x.kind = CVM_FELT;
            x.as.f = out[i-l.inputs];
            if (!s->data[base+i].kind) s->data[base+i] = x;
            if (!cvm_equal(s->data+base+i, &x)) return CVM_BUILTIN;
        }
        base += l.width;
    }
    if (base > s->cap) return FULL(v,seg);
    stop->seg = seg;
    stop->off = base;
    return CVM_OK;
}

CvmError cvm_validate(const Cvm *v, long seg, CvmAddr *stop)
{
    return settle(v,seg,stop,0);
}

CvmError cvm_complete(Cvm *v, long seg, CvmAddr *stop)
{
    return settle(v,seg,stop,1);
}

size_t cvm_builtin_width(CvmBuiltin kind)
{
    return layouts[kind].width;
}

CVM_COLD
CvmError cvm_validate_final(const Cvm *v, long seg, size_t capacity, CvmAddr *stop)
{
    CvmAddr end;
    TRY(cvm_validate(v,seg,&end));
    if (end.off > capacity || (v->segments[seg].builtin == CVM_OUTPUT &&
        v->segments[seg].used != capacity)) return CVM_BUILTIN;
    *stop = end;
    return CVM_OK;
}
