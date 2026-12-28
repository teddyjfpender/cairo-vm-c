/* The state changes of one request: a table of the values known so far, the
 * undo journal, the access log, and the questions to the host. */
#include <string.h>
#include "worker.h"
#include "journal.h"

/* Addresses and storage keys are below 2^251, so these name rows that no
 * contract can reach: the class of a contract and the hash of a block. */
static const Felt class_key = {{0,0,0,1UL << 59}};
static const Felt block_address = {{1,0,0,1UL << 59}};

CVM_COLD
CvmError cvm_stop(CvmWorker *w, CvmReason why, CvmError error)
{
    if (!error) error = CVM_HINT;
    if (w->status != CVM_RETURNED) return error;
    w->status = why < CVM_WHY_LIMIT ? CVM_ENDED :
        why < CVM_WHY_HOST_FAIL ? CVM_UNSUPPORTED : CVM_HOST_FAILED;
    w->failure.reason = why;
    if (why == CVM_WHY_VM || why == CVM_WHY_HINT || why == CVM_WHY_LIMIT)
        w->failure.error = error;
    return error;
}

CVM_COLD
CvmError cvm_blame(CvmWorker *w, const char *name, CvmReason why)
{
    if (w->status == CVM_RETURNED) w->failure.field = name;
    return cvm_stop(w,why,CVM_HINT);
}

CVM_COLD
CvmError cvm_over(CvmWorker *w, const char *name)
{
    if (w->status == CVM_RETURNED) w->failure.field = name;
    return cvm_stop(w,CVM_WHY_LIMIT,CVM_LIMIT);
}

CVM_COLD
CvmError cvm_refuse(CvmWorker *w, const Target *t, CvmReason why)
{
    CvmRefused *r;
    if (w->status == CVM_RETURNED) {
        r = &w->failure.refused;
        r->kind = t->kind;
        r->via = t->via;
        r->contract = t->contract;
        r->class_hash = t->class_hash;
        r->selector = t->selector;
    }
    return cvm_stop(w,why,CVM_HINT);
}

void cvm_unanswered(Felt *x) { memset(x,0xff,sizeof *x); }

CvmError cvm_answer(CvmWorker *w, const char *name, int code, int none)
{
    if (code == CVM_HOST_OK || (none && code == CVM_HOST_NONE)) return CVM_OK;
    return cvm_blame(w,name,code == CVM_HOST_CANNOT ? CVM_WHY_HOST_CANNOT : CVM_WHY_HOST_FAIL);
}

/* Contracts choose their keys. Mix in the seed so that nobody can prepare
 * keys that all fall on one row. */
static size_t home(const CvmWorker *w, const Felt *a, const Felt *k)
{
    CvmWord h, s;
    int i;
    memcpy(&h,w->request->seed,sizeof h);
    memcpy(&s,w->request->seed+sizeof h,sizeof s);
    for (i = 0; i < 4; ++i) {
        h = (h ^ a->limb[i])*0x9e3779b97f4a7c15UL;
        h ^= h >> 32;
        h = (h ^ k->limb[i] ^ s)*0xff51afd7ed558ccdUL;
        h ^= h >> 29;
    }
    return h & (w->table_size-1);
}

/* Double a half-full index in the reserved space. Only the probe slots
 * move. Every undo record still addresses the original bucket, including
 * unassigned rows from a rolled-back child. No host callbacks run here.
 * The answer is the free slot for one more row, a and k. */
CVM_APART
static size_t expand(CvmWorker *w, const Felt *a, const Felt *k)
{
    const Felt *address, *key;
    size_t i, j;
    w->table_size *= 2;
    memset(w->slots,0,w->table_size*sizeof *w->slots);
    for (j = 0;; ++j) {
        if (j < w->taken_count) {
            address = &w->table[j].slot.address;
            key = &w->table[j].slot.key;
        } else {
            address = a;
            key = k;
        }
        i = home(w,address,key);
        while (w->slots[i]) i = (i+1) & (w->table_size-1);
        if (j == w->taken_count) return i;
        w->slots[i] = j+1;
    }
}

/* Dense rows keep a handful of writes on the same page even with a fresh
 * seed. Search before growing so a hit is always legal at the limit. */
static CvmError locate(CvmWorker *w, const Felt *a, const Felt *k, size_t *index)
{
    Bucket *b;
    size_t i, j;
    for (i = home(w,a,k); w->slots[i]; i = (i+1) & (w->table_size-1)) {
        j = w->slots[i]-1;
        b = w->table+j;
        if (cvm_same(&b->slot.key,k) && cvm_same(&b->slot.address,a)) {
            *index = j;
            return CVM_OK;
        }
    }
    if (w->taken_count == w->table_size/2) {
        if (w->table_size == w->max_slots) return cvm_over(w,"limits.accesses");
        i = expand(w,a,k);
    }
    j = w->taken_count++;
    b = w->table+j;
    b->used = b->mark = 0;
    b->slot.address = *a;
    b->slot.key = *k;
    /* The journal saves a before-image even for a first blind write. */
    memset(&b->slot.value,0,sizeof b->slot.value);
    w->slots[i] = j+1;
    *index = j;
    return CVM_OK;
}

void cvm_state_clear(CvmWorker *w)
{
    /* Expansion always clears the entire new prefix before reading it. */
    w->table_size = 64;
    memset(w->slots,0,w->table_size*sizeof *w->slots);
    w->taken_count = 0;
    w->written = w->emitted = w->sent = w->access_count = 0;
    w->class_count = w->word_count = 0;
}

Mark cvm_state_mark(const CvmWorker *w)
{
    return checkpoint(w->written,w->emitted,w->sent);
}

void cvm_state_close(CvmWorker *w, int failed, Mark m, size_t first_access)
{
    if (!close_call(failed,m,w->table,w->undo,&w->written,&w->emitted,&w->sent)) return;
    for (; first_access < w->access_count; ++first_access)
        w->accesses[first_access].undone = 1;
}

CvmError cvm_log_access(CvmWorker *w, size_t call, CvmWord kind, const Felt *contract,
                        const Felt *key, const Felt *value)
{
    CvmAccess *a;
    size_t i = 0;
    if (!reserve_item(&w->access_count,w->limits.accesses,&i))
        return cvm_over(w,"limits.accesses");
    a = w->accesses+i;
    memset(a,0,sizeof *a);
    a->kind = kind;
    a->call = call;
    if (contract) a->contract = *contract;
    if (key) a->key = *key;
    a->value = *value;
    return CVM_OK;
}

/* Each write has a log entry first, so the journal has room for it. */
static CvmError change(CvmWorker *w, const Felt *address, const Felt *key, const Felt *value)
{
    size_t i;
    TRY(locate(w,address,key,&i));
    journal_store(w->table,w->undo,&w->written,i,value);
    return CVM_OK;
}

/* Remember an answer of the host. No undo removes it. */
static CvmError learn(CvmWorker *w, const char *name, int code, Bucket *b, const Felt *value)
{
    TRY(cvm_answer(w,name,code,0));
    if (!felt_valid(value)) return cvm_blame(w,name,CVM_WHY_HOST_FAIL);
    copy_value(&b->slot.value,value);
    b->used = 1;
    return CVM_OK;
}

CvmError cvm_storage_read(CvmWorker *w, size_t call, const Felt *key, Felt *value)
{
    const Felt *contract;
    Bucket *b;
    size_t i;
    contract = &w->calls[call].contract;
    TRY(locate(w,contract,key,&i));
    b = w->table+i;
    if (!b->used) {
        if (!w->host || !w->host->storage)
            return cvm_blame(w,"host.storage",CVM_WHY_NO_CALLBACK);
        cvm_unanswered(value);
        TRY(learn(w,"host.storage",w->host->storage(w->host->context,contract,key,value),b,value));
    }
    *value = b->slot.value;
    return cvm_log_access(w,call,CVM_ACCESS_READ,contract,key,value);
}

CvmError cvm_storage_write(CvmWorker *w, size_t call, const Felt *key, const Felt *value)
{
    TRY(cvm_log_access(w,call,CVM_ACCESS_WRITE,&w->calls[call].contract,key,value));
    return change(w,&w->calls[call].contract,key,value);
}

CvmError cvm_class_at(CvmWorker *w, const Felt *contract, Felt *hash)
{
    Bucket *b;
    size_t i;
    TRY(locate(w,contract,&class_key,&i));
    b = w->table+i;
    if (!b->used) {
        if (!w->host || !w->host->class_hash)
            return cvm_blame(w,"host.class_hash",CVM_WHY_NO_CALLBACK);
        cvm_unanswered(hash);
        TRY(learn(w,"host.class_hash",
                  w->host->class_hash(w->host->context,contract,hash),b,hash));
    }
    *hash = b->slot.value;
    return CVM_OK;
}

CVM_COLD
CvmError cvm_set_class(CvmWorker *w, size_t call, CvmWord kind, const Felt *contract,
                       const Felt *hash)
{
    TRY(cvm_log_access(w,call,kind,contract,NULL,hash));
    return change(w,contract,&class_key,hash);
}

CvmError cvm_block_hash(CvmWorker *w, size_t call, CvmWord number, Felt *hash)
{
    Felt key = {{0,0,0,0}};
    Bucket *b;
    size_t i;
    key.limb[0] = number;
    TRY(locate(w,&block_address,&key,&i));
    b = w->table+i;
    if (!b->used) {
        if (!w->host || !w->host->block_hash)
            return cvm_blame(w,"host.block_hash",CVM_WHY_NO_CALLBACK);
        cvm_unanswered(hash);
        TRY(learn(w,"host.block_hash",
                  w->host->block_hash(w->host->context,number,hash),b,hash));
    }
    *hash = b->slot.value;
    return cvm_log_access(w,call,CVM_ACCESS_BLOCK_HASH,NULL,&key,hash);
}

CvmError cvm_code_of(CvmWorker *w, const Felt *hash, const Target *call,
                     const CvmCode **code)
{
    KnownClass *k;
    size_t i;
    int answer;
    for (i = 0; i < w->class_count; ++i)
        if (cvm_same(&w->classes[i].hash,hash)) break;
    k = w->classes+i;
    if (i == w->class_count) {
        if (i > w->limits.calls) return cvm_over(w,"limits.calls");
        if (!w->host || !w->host->class_code)
            return cvm_blame(w,"host.class_code",CVM_WHY_NO_CALLBACK);
        memset(k,0,sizeof *k);
        k->hash = *hash;
        answer = w->host->class_code(w->host->context,hash,&k->code);
        TRY(cvm_answer(w,"host.class_code",answer,1));
        k->found = answer == CVM_HOST_OK;
        if (k->found && cvm_code_fault(&k->code,w->engine))
            return cvm_blame(w,"host.class_code",CVM_WHY_HOST_FAIL);
        ++w->class_count;
    }
    if (!k->found) {
        if (w->status == CVM_RETURNED) w->failure.value = *hash;
        return call ? cvm_refuse(w,call,CVM_WHY_NO_CLASS) :
            cvm_stop(w,CVM_WHY_NO_CLASS,CVM_HINT);
    }
    *code = &k->code;
    return CVM_OK;
}

Felt *cvm_words(CvmWorker *w, size_t n)
{
    Felt *at;
    if (n > w->limits.words-w->word_count) {
        (void)cvm_over(w,"limits.words");
        return NULL;
    }
    at = w->words+w->word_count;
    w->word_count += n;
    return at;
}

CvmError cvm_add_event(CvmWorker *w, size_t call, const Felt *keys, size_t key_count,
                       const Felt *data, size_t data_count)
{
    CvmEmitted *e;
    size_t i = 0;
    if (!reserve_item(&w->emitted,w->limits.events,&i)) return cvm_over(w,"limits.events");
    e = w->events+i;
    e->call = call;
    e->contract = w->calls[call].contract;
    e->keys = keys;
    e->key_count = key_count;
    e->data = data;
    e->data_count = data_count;
    return CVM_OK;
}

CvmError cvm_add_message(CvmWorker *w, size_t call, const Felt *to,
                         const Felt *payload, size_t count)
{
    CvmSent *m;
    size_t i = 0;
    if (!reserve_item(&w->sent,w->limits.messages,&i)) return cvm_over(w,"limits.messages");
    m = w->messages+i;
    m->call = call;
    m->contract = w->calls[call].contract;
    m->to = *to;
    m->payload = payload;
    m->count = count;
    return CVM_OK;
}
