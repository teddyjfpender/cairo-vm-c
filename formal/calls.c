/* Run a small CASM image and syscall hints compiled by calls.py through the
 * embedding interface, and print what the receipt says. The test protocol
 * carries no expected observations into this program. */
#include "engine.h"
#include "starknet_0_14_4.h"
#include <stdio.h>
#include <string.h>
#define CHECK(p) do { if (!(p)) { fprintf(stderr,"calls.c:%d: %s\n",__LINE__,#p); return 2; } } while (0)

static Felt num(CvmWord n)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = n;
    return x;
}

static int print_num(const Felt *x)
{
    if (x->limb[1] || x->limb[2] || x->limb[3]) return 0;
    printf(" %lu",x->limb[0]);
    return 1;
}

/* Contract 1 has 5 in slot 0, everything else is empty. */
static CvmWord before(CvmWord contract, CvmWord key)
{
    return contract == 1 && key == 0 ? 5 : 0;
}

static int storage(void *context, const Felt *contract, const Felt *key, Felt *value)
{
    (void)context;
    *value = num(before(contract->limb[0],key->limb[0]));
    return CVM_HOST_OK;
}

/* Contracts 1 and 2 have the same class. */
static int class_hash(void *context, const Felt *contract, Felt *hash)
{
    (void)context;
    *hash = num(contract->limb[0] == 1 || contract->limb[0] == 2 ? 100 : 0);
    return CVM_HOST_OK;
}

int main(void)
{
    static const char *const names[] = {"returned", "panicked", "ended", "unsupported"};
    static Felt words[4096], args[16];
    static CvmHint ops[64];
    static CvmEntry entries[16];
    CvmLimits limits;
    CvmCallbacks host;
    CvmRequest call;
    CvmReceipt r;
    CvmEngine *engine;
    CvmClass *image;
    CvmWorker *worker;
    const CvmCall *c;
    const CvmAccess *a;
    size_t i, j, n, h, k, pass, returned, syscalls;
    CvmWord raw, contract, value;
    char hex[80];

    memset(&limits,0,sizeof limits);
    memset(&host,0,sizeof host);
    memset(&call,0,sizeof call);
    CHECK(scanf("%lu %lu %lu %lu %lu",&n,&h,&k,&raw,&limits.messages) == 5);
    CHECK(n && n <= 4096 && h <= 64 && k && k <= 16);
    for (i = 0; i < n; ++i)
        CHECK(scanf("%79s",hex) == 1 && felt_parse(words+i,hex));
    for (i = 0; i < h; ++i) {
        CHECK(scanf("%lu %lu",&ops[i].pc,&ops[i].args[0].imm.limb[0]) == 2);
        ops[i].kind = CVM_SYSCALL;
        ops[i].args[0].kind = CVM_ADD_IMM;
        ops[i].args[0].a.fp = 1;
        ops[i].args[0].a.offset = -5;
    }
    for (i = 0; i < k; ++i) {
        CHECK(scanf("%lu",&entries[i].pc) == 1 && entries[i].pc < n);
        entries[i].kind = CVM_EXTERNAL;
        entries[i].selector = num(i+1);
    }
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,0,&engine));
    CHECK(!cvm_class_compile(engine,words,n,ops,h,entries,k,&image,NULL));
    CHECK(!cvm_worker_create(engine,&limits,&worker));
    host.storage = storage;
    host.class_hash = class_hash;
    call.rules = &starknet_0_14_4;
    call.host = &host;
    call.code.image = image;
    call.code.metering = CVM_BY_GAS;
    call.class_hash = num(100);
    call.mode = CVM_EXECUTE;
    call.kind = CVM_EXTERNAL;
    call.selector = num(1);
    call.contract = num(1);
    for (i = 0; i < 16; ++i) args[i] = num(i);
    call.args = args;
    call.count = 16;
    /* The model counts from the first instruction, after the entry charge. */
    call.gas = raw+starknet_0_14_4.entry;
    for (pass = 0; pass < 2; ++pass) {
        cvm_worker_call(worker,&call,&r);
        CHECK(r.status <= CVM_UNSUPPORTED);
        returned = syscalls = 0;
        for (i = 0; i < r.calls; ++i) {
            c = cvm_call_at(worker,i);
            returned += c->status == CVM_RETURNED && !c->undone;
            for (j = 0; j < c->own.syscall_count; ++j) syscalls += c->own.syscalls[j].count;
        }
        printf("%s %d %lu %lu %lu %lu\n",names[r.status],(int)r.failure.reason,r.gas_left,
               r.calls,returned,syscalls);
        for (contract = 1; contract <= 2; ++contract) for (j = 0; j < 2; ++j) {
            value = before(contract,j);
            for (i = 0; i < r.access_count; ++i) {
                a = r.accesses+i;
                if (a->apply && a->contract.limb[0] == contract && a->key.limb[0] == j)
                    value = a->value.limb[0];
            }
            printf("slot %lu %lu %lu\n",contract,j,value);
        }
        for (i = 0; i < r.access_count; ++i) {
            a = r.accesses+i;
            if (!a->apply) continue;
            printf("write");
            CHECK(print_num(&a->contract) && print_num(&a->key) && print_num(&a->value));
            puts("");
        }
        for (i = 0; i < r.event_count; ++i) {
            CHECK(r.events[i].key_count == 1 && !r.events[i].data_count);
            printf("emit");
            CHECK(print_num(&r.events[i].contract) && print_num(r.events[i].keys));
            puts("");
        }
        for (i = 0; i < r.message_count; ++i) {
            CHECK(r.messages[i].count == 1);
            printf("send");
            CHECK(print_num(&r.messages[i].contract) && print_num(&r.messages[i].to) &&
                  print_num(r.messages[i].payload));
            puts("");
        }
    }
    cvm_worker_destroy(worker);
    cvm_class_destroy(image);
    cvm_engine_destroy(engine);
    return 0;
}
