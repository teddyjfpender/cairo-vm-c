/* The struct that GetExecutionInfo shows, and the check that a transaction
 * can be shown at all. */
#include "info.h"

static int list_valid(const Felt *data, size_t n)
{
    if (n && !data) return 0;
    for (; n; --n) if (!felt_valid(data+n-1)) return 0;
    return 1;
}

/* Starknet always names at least L1 gas and L2 gas. */
static int bounds_valid(const CvmBound *b, size_t n)
{
    size_t i;
    if (!b) return !n;
    if (n < 2) return 0;
    for (i = 0; i < n; ++i)
        if (cvm_zero(&b[i].resource) || !felt_valid(&b[i].resource) ||
            !felt_valid(&b[i].max_amount) || !felt_valid(&b[i].max_price)) return 0;
    return 1;
}

/* A version is 0 to 3, with 2^128 added for a simulation. */
static int version_valid(const Felt *v)
{
    return v->limb[0] <= 3 && !v->limb[1] && v->limb[2] <= 1 && !v->limb[3];
}

/* Blockifier's CurrentTransactionInfo::create_default_unlimited has
 * version zero. Keep rejecting old signed transactions with stray bounds. */
static int default_view(const CvmTxInfo *t)
{
    static const Felt l2 = {{1,0,0,0}};
    return cvm_zero(&t->version) && cvm_zero(&t->account) && cvm_zero(&t->nonce) &&
        cvm_zero(&t->hash) && cvm_zero(&t->tip) && !t->signature_count &&
        !t->paymaster_count && !t->deployment_count && !t->proof_fact_count &&
        t->bound_count == 3 && cvm_same(&t->nonce_da_mode,&l2) && cvm_same(&t->fee_da_mode,&l2);
}

CVM_COLD
const char *cvm_tx_fault(const CvmTxInfo *tx)
{
#define FELT(x) if (!felt_valid(&tx->x)) return "tx." #x;
#define LIST(x,n) if (!list_valid(tx->x,tx->n)) return "tx." #x;
#define BOUNDS(x,n) if (!bounds_valid(tx->x,tx->n)) return "tx." #x;
    TX_CELLS(FELT,LIST,BOUNDS,FELT,LIST)
#undef FELT
#undef LIST
#undef BOUNDS
    if (!version_valid(&tx->version)) return "tx.version";
    if (cvm_zero(&tx->chain_id)) return "tx.chain_id";
    if (tx->version.limb[0] == 3) {
        if (!tx->bounds) return "tx.bounds";
    } else if (tx->bounds && !default_view(tx)) return "tx.version";
    if (tx->bounds) return cvm_zero(&tx->max_fee) ? NULL : "tx.max_fee";
#define SKIP(x)
#define SKIP_LIST(x,n)
#define LATER(x) if (!cvm_zero(&tx->x)) return "tx." #x;
#define LATER_LIST(x,n) if (tx->n) return "tx." #x;
    TX_CELLS(SKIP,SKIP_LIST,SKIP_LIST,LATER,LATER_LIST)
#undef SKIP
#undef SKIP_LIST
#undef LATER
#undef LATER_LIST
    return NULL;
}

/* The rule of Starknet, for transactions of version 3 only. Such a one has at
 * least two bounds. */
CvmTxInfo cvm_tx_shown(const CvmTxInfo *tx, CvmWord shown)
{
    CvmTxInfo t;
    t = *tx;
    if (t.version.limb[0] != 3) return t;
    if (shown & CVM_SHOW_VERSION_1) t.version.limb[0] = 1;
    if (shown & CVM_SHOW_TWO_BOUNDS) t.bound_count = 2;
    return t;
}

/* The next free cell of the arrays, and what all cells point into. */
typedef struct { CvmValue *cells; long seg; size_t end; } Sheet;

static CvmValue *put_felt(CvmValue *x, const Felt *f)
{
    x->kind = CVM_FELT;
    x->as.f = *f;
    return x+1;
}

static CvmValue *put_word(CvmValue *x, CvmWord n)
{
    Felt f = {{0,0,0,0}};
    f.limb[0] = n;
    return put_felt(x,&f);
}

static CvmValue *put_pointer(CvmValue *x, const Sheet *s, size_t off)
{
    x->kind = CVM_PTR;
    x->as.p.seg = s->seg;
    x->as.p.off = off;
    return x+1;
}

/* Two pointers around a copy of the array. An empty one has equal ends. */
static CvmValue *put_list(CvmValue *x, Sheet *s, const Felt *data, size_t n)
{
    size_t i;
    x = put_pointer(x,s,s->end);
    for (i = 0; i < n; ++i) (void)put_felt(s->cells+s->end++,data+i);
    return put_pointer(x,s,s->end);
}

static CvmValue *put_bounds(CvmValue *x, Sheet *s, const CvmBound *b, size_t n)
{
    CvmValue *y;
    size_t i;
    x = put_pointer(x,s,s->end);
    for (i = 0; i < n; ++i, s->end += 3) {
        y = put_felt(s->cells+s->end,&b[i].resource);
        y = put_felt(y,&b[i].max_amount);
        (void)put_felt(y,&b[i].max_price);
    }
    return put_pointer(x,s,s->end);
}

/* An old transaction has no such field: two zeros instead of two pointers. */
static CvmValue *put_nothing(CvmValue *x)
{
    return put_word(put_word(x,0),0);
}

size_t cvm_info_size(const CvmTxInfo *tx, size_t limit)
{
    size_t n;
    n = ARRAYS_AT;
#define SKIP(x)
#define LIST(x,n_) if (tx->n_ > limit) return 0; n += tx->n_;
#define BOUNDS(x,n_) if (tx->n_ > limit) return 0; n += 3*tx->n_;
    TX_CELLS(SKIP,LIST,BOUNDS,SKIP,LIST)
#undef SKIP
#undef LIST
#undef BOUNDS
    return n <= limit ? n : 0;
}

void cvm_info_write(CvmValue *cells, long seg, const CvmBlockInfo *block,
                    const CvmTxInfo *tx, const CvmCall *call)
{
    CvmValue *x;
    Sheet s;
    s.cells = cells;
    s.seg = seg;
    s.end = ARRAYS_AT;
    x = cells;
#define WORD(f) x = put_word(x,block->f);
#define FELT(f) x = put_felt(x,&block->f);
    BLOCK_CELLS(WORD,FELT)
#undef WORD
#undef FELT
#define FELT(f) x = put_felt(x,&tx->f);
#define LIST(f,n) x = put_list(x,&s,tx->f,tx->n);
#define BOUNDS(f,n) x = tx->f ? put_bounds(x,&s,tx->f,tx->n) : put_nothing(x);
#define LATER_LIST(f,n) x = tx->bounds ? put_list(x,&s,tx->f,tx->n) : put_nothing(x);
    TX_CELLS(FELT,LIST,BOUNDS,FELT,LATER_LIST)
#undef FELT
#undef LIST
#undef BOUNDS
#undef LATER_LIST
#define POINTER(at) x = put_pointer(x,&s,at);
#define FELT(f) x = put_felt(x,&call->f);
    CALL_CELLS(POINTER,FELT)
#undef POINTER
#undef FELT
    (void)x;
}
