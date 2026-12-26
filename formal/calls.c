/* Execute a small CASM image and syscall hints compiled by calls.py.
 * The test protocol carries no expected observations into the host. */
#include "routes.h"
#include <stdio.h>
#include <string.h>
#define CHECK(p) do { if (!(p)) { fprintf(stderr,"calls.c:%d: %s\n",__LINE__,#p); return 2; } } while (0)

static Felt num(CvmWord n)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = n;
    return x;
}

static int print_num(Felt x)
{
    if (x.limb[1] || x.limb[2] || x.limb[3]) return 0;
    printf(" %lu",x.limb[0]);
    return 1;
}

int main(void)
{
    Felt words[4096], args[16];
    CvmHint ops[64];
    RouteEntry entries[16];
    RouteContract classes[2];
    RouteCall call;
    RouteSlot seed, key;
    RouteVM *vm;
    RouteReceipt log;
    RouteMessage messages[32];
    RouteMessages out;
    RouteMessages invalid;
    CvmProgram *program;
    CvmHints *hints;
    CvmError error;
    size_t i, n, h, k, pass;
    CvmWord available, gas, sender;
    int panic, legacy;
    char hex[80];

    CHECK(scanf("%lu %lu %lu %lu %lu %d",&n,&h,&k,&available,&out.capacity,&legacy)==6);
    CHECK(n && n<=4096 && h<=64 && k && k<=16 && out.capacity<=32);
    out.data = messages;
    for (i=0; i<n; ++i) {
        CHECK(scanf("%79s",hex)==1 && felt_parse(words+i,hex));
    }
    program = cvm_program(words,n);
    CHECK(program);
    memset(ops,0,sizeof ops);
    for (i=0; i<h; ++i) {
        CHECK(scanf("%lu %lu",&ops[i].pc,&ops[i].args[0].imm.limb[0])==2);
        ops[i].kind = CVM_SYSCALL;
        ops[i].args[0].kind = CVM_ADD_IMM;
        ops[i].args[0].a.fp = 1;
        ops[i].args[0].a.offset = -5;
    }
    hints = cvm_hints(program,ops,h);
    CHECK(hints);
    memset(entries,0,sizeof entries);
    for (i=0; i<k; ++i) {
        CHECK(scanf("%lu",&entries[i].pc)==1 && entries[i].pc<n);
        entries[i].selector = num(i);
    }
    for (i=0; i<2; ++i) {
        classes[i].address = num(i+1);
        classes[i].code = program;
        classes[i].hints = hints;
        classes[i].length = n;
        classes[i].entries = entries;
        classes[i].count = k;
    }
    seed.address = num(1);
    seed.key = num(0);
    seed.value = num(5);
    vm = route_new(classes,2,&seed,1,NULL,NULL);
    CHECK(vm);
    memset(&call,0,sizeof call);
    call.address = seed.address;
    call.args = args;
    call.count = 16;
    for (i=0; i<16; ++i) args[i] = num(i);
    invalid.data = NULL;
    invalid.capacity = 1;
    CHECK(route_execute_effects(vm,&call,1,&log,&invalid)==CVM_OPERAND && !invalid.count);
    invalid.data = messages;
    invalid.capacity = (size_t)-1;
    CHECK(route_execute_effects(vm,&call,1,&log,&invalid)==CVM_OPERAND && !invalid.count);
    route_gas_exact(vm,ULONG_MAX-9999);
    CHECK(route_execute_effects(vm,&call,1,&log,&out)==CVM_OPERAND && !out.count);
    route_gas_exact(vm,available);
    for (pass=0; pass<2; ++pass) {
        if (legacy) {
            CHECK(route_execute(vm,&call,1,&log)==CVM_HINT);
            CHECK(!log.written && !log.emitted && !log.returned);
        }
        error = route_execute_effects(vm,&call,1,&log,&out);
        gas = 0;
        panic = route_panic_gas(vm,&gas);
        if (error == CVM_OK) {
            CHECK(!panic && log.returned && !log.results[log.returned-1].count);
            gas = log.results[log.returned-1].gas;
        } else CHECK(!log.returned && !log.written && !log.emitted && !out.count);
        printf("%s %d %lu %lu %lu %lu\n",cvm_error(error),panic,gas,log.calls,log.returned,log.syscalls);
        for (sender=1; sender<=2; ++sender) for (i=0; i<2; ++i) {
            key.address = num(sender);
            key.key = num(i);
            CHECK(route_read(vm,&key)==CVM_OK);
            printf("slot %lu %lu",sender,i);
            CHECK(print_num(key.value));
            puts("");
        }
        for (i=0; i<log.written; ++i) {
            printf("write");
            CHECK(print_num(log.writes[i].address) && print_num(log.writes[i].key) &&
                  print_num(log.writes[i].value));
            puts("");
        }
        for (i=0; i<log.emitted; ++i) {
            CHECK(log.events[i].keys==1 && log.events[i].total==1);
            printf("emit");
            CHECK(print_num(log.events[i].address) && print_num(log.events[i].cells[0]));
            puts("");
        }
        for (i=0; i<out.count; ++i) {
            CHECK(messages[i].count==1);
            printf("send");
            CHECK(print_num(messages[i].from) && print_num(messages[i].to) &&
                  print_num(messages[i].payload[0]));
            puts("");
        }
        route_rewind(vm);
    }
    route_free(vm);
    cvm_hints_free(hints);
    cvm_program_free(program);
    return 0;
}
