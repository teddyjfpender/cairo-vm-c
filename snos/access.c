#include "access.h"
#include <stdlib.h>
#include <string.h>

static int compare(const Felt *a, const Felt *b) {
    for (int i = 3; i >= 0; --i)
        if (a->limb[i] != b->limb[i]) return a->limb[i] < b->limb[i] ? -1 : 1;
    return 0;
}

typedef struct {
    Felt address, key;
    enum { ACCOUNT, SLOT, CLASS } kind;
    int deleted;
} Item;

static int order(const void *lhs, const void *rhs) {
    const Item *a = lhs, *b = rhs;
    if ((a->kind == CLASS) != (b->kind == CLASS)) return a->kind == CLASS ? 1 : -1;
    int c = compare(&a->address,&b->address);
    if (c) return c;
    if (a->kind != b->kind) return (int)a->kind-(int)b->kind;
    return compare(&a->key,&b->key);
}

void snos_access_free(SnosAccessPlan *plan) { free(plan); }

CvmError snos_access_plan(const SnosCapture *c, SnosAccessPlan **out) {
    const Felt zero = {{0}};
    if (!out) return CVM_OPERAND;
    *out = NULL;
    if (!c || !c->os_reads || !c->nos || (c->nwrites && !c->writes)) return CVM_OPERAND;
    if (c->nos > 1048576 || c->nwrites > 262144) return CVM_LIMIT;
    Item *items = malloc((c->nos+c->nwrites)*sizeof *items);
    if (!items) return CVM_LIMIT;
    size_t n = 0;
    for (size_t i = 0; i < c->nos; ++i) {
        const SnosRead *r = c->os_reads+i;
        if ((unsigned)r->space > BF_COMPILED_HASH || (r->address.limb[3] >> 59) ||
            (r->space == BF_STORAGE ? r->key.limb[3] >> 59 : compare(&r->key,&zero) != 0))
            goto invalid;
        items[n++] = (Item){r->address,r->key,r->space == BF_STORAGE ? SLOT :
                             r->space == BF_COMPILED_HASH ? CLASS : ACCOUNT,0};
    }
    /* The OS read set is authoritative for the keys. Only annotate
     * deletions, never derive parent values from the write journal. */
    for (size_t i = 0; i < c->nwrites; ++i) {
        const SnosWrite *w = c->writes+i;
        if (w->space == BF_STORAGE && !compare(&w->after,&zero))
            items[n++] = (Item){w->address,w->key,SLOT,1};
    }
    qsort(items,n,sizeof *items,order);
    size_t accounts = 0, classes = 0, keys = 0, deleted = 0, count = 0;
    for (size_t i = 0; i < n;) {
        size_t end = i+1, removed = items[i].deleted;
        while (end < n && !order(items+i,items+end)) removed += items[end++].deleted;
        Item x = items[i];
        if (x.kind == CLASS) ++classes;
        else {
            if (!count || compare(&items[count-1].address,&x.address)) ++accounts;
            if (x.kind == SLOT) {
                if (removed > 1 || end-i != 1+removed) goto invalid;
                x.deleted = removed != 0;
                ++keys;
                deleted += removed;
            }
        }
        items[count++] = x;
        i = end;
    }
    /* Object counts above are bounded, and the platform is LP64. */
    SnosAccessPlan *p = calloc(1,sizeof *p+accounts*sizeof(SnosAccess)+
                                 (classes+keys+deleted)*sizeof(Felt));
    if (!p) { free(items); return CVM_LIMIT; }
    SnosAccess *a = (SnosAccess *)(p+1);
    Felt *class_ids = (Felt *)(a+accounts), *slots = class_ids+classes, *gone = slots+keys;
    p->accounts = a;
    p->classes = class_ids;
    for (size_t i = 0; i < count; ++i) {
        Item *x = items+i;
        if (x->kind == CLASS) { class_ids[p->nclasses++] = x->address; continue; }
        if (!p->count || compare(&a[p->count-1].address,&x->address)) {
            a[p->count++] = (SnosAccess){x->address,slots,gone,0,0};
        }
        if (x->kind == SLOT) {
            ++p->nkeys;
            ++a[p->count-1].count;
            *slots++ = x->key;
            if (x->deleted) {
                ++a[p->count-1].ndeleted;
                *gone++ = x->key;
            }
        }
    }
    free(items);
    *out = p;
    return CVM_OK;
invalid:
    free(items);
    return CVM_OPERAND;
}
