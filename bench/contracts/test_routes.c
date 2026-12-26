/* No external artifacts. Exercise a minimal Cairo 1 StorageWrite class. */
#include "routes.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static Felt num(CvmWord n)
{
    Felt f = {{0,0,0,0}};
    f.limb[0] = n;
    return f;
}

static CvmProgram *build(size_t *length, int panic)
{
    static const CvmWord code[] = {
        0x480680017fff8000UL, 0,    /* push StorageWrite */
        0x400280007ffb7fffUL,       /* system[0] = [ap-1] */
        0x400380017ffb7ffaUL,       /* system[1] = gas */
        0x480680017fff8000UL, 0,    /* push address domain */
        0x400280027ffb7fffUL,
        0x480280007ffc8000UL,       /* push calldata[0] */
        0x400280037ffb7fffUL,       /* store key */
        0x480280017ffc8000UL,       /* push calldata[1] */
        0x400280047ffb7fffUL,       /* store value */
        0x480280057ffb8000UL,       /* syscall at PC 11, push remaining gas */
        0x482680017ffb8000UL, 7,    /* outgoing system cursor */
        0x480680017fff8000UL, 0,    /* panic flag */
        0x480a7ffc7fff8000UL,       /* echo calldata span */
        0x480a7ffd7fff8000UL,
        0x208b7fff7fff7ffeUL
    };
    Felt words[sizeof code / sizeof *code];
    size_t i;
    *length = sizeof code / sizeof *code;
    for (i = 0; i < *length; ++i) words[i] = num(code[i]);
    words[1] = num(0x6167655772697465UL);
    words[1].limb[1] = 0x53746f72UL;
    words[15] = num(panic);
    return cvm_program(words,*length);
}

static void expect_value(RouteVM *vm, CvmWord key, CvmWord value)
{
    RouteSlot slot;
    slot.address = num(1);
    slot.key = num(key);
    assert(route_read(vm,&slot) == CVM_OK);
    assert(slot.value.limb[0] == value);
}

int main(void)
{
    CvmProgram *program;
    CvmHints *hints;
    CvmHint syscall;
    RouteEntry entry;
    RouteContract contract;
    RouteCall calls[129];
    RouteReceipt r;
    RouteSlot initial[2];
    RouteVM *vm;
    Felt args[4];
    CvmWord returned;
    const Felt *payload;
    size_t length, i, n;

    program = build(&length,0);
    assert(program);
    memset(&syscall,0,sizeof syscall);
    syscall.pc = 11;
    syscall.kind = CVM_SYSCALL;
    syscall.args[0].kind = CVM_DEREF;
    syscall.args[0].a.fp = 1;
    syscall.args[0].a.offset = -5;
    hints = cvm_hints(program,&syscall,1);
    assert(hints);
    memset(&entry,0,sizeof entry);
    entry.selector = num(2);
    contract.address = num(1);
    contract.code = program;
    contract.hints = hints;
    contract.length = length;
    contract.entries = &entry;
    contract.count = 1;
    initial[0].address = contract.address;
    initial[0].key = num(3);
    initial[0].value = num(5);
    initial[1] = initial[0];
    assert(!route_new(&contract,1,initial,2,NULL,NULL));
    vm = route_new(&contract,1,initial,1,NULL,NULL);
    assert(vm);
    calls[0].caller = num(7);
    calls[0].address = contract.address;
    calls[0].selector = entry.selector;
    calls[0].args = args;
    calls[0].count = 2;
    args[0] = num(3);
    args[1] = num(11);
    /* Distinct keys with the same initial bucket. */
    args[2] = num(3+8192);
    args[3] = num(13);
    calls[1] = calls[0];
    calls[1].args = args+2;
    assert(route_execute(vm,calls,2,&r) == CVM_OK);
    assert(r.written == 2 && r.syscalls == 2 && r.emitted == 0);
    assert(r.calls == 2 && r.returned == 2 && r.steps == 30);
    assert(r.results[0].count == 2 && r.results[0].gas == 1110000000UL-49970);
    assert(r.results[1].data[1].limb[0] == 13);
    expect_value(vm,3,11);
    expect_value(vm,3+8192,13);
    route_rewind(vm);
    expect_value(vm,3,5);
    expect_value(vm,3+8192,0);

    /* A bad second selector invalidates earlier effects, including the
     * first call's return data. Then reuse the VM for a valid call. */
    calls[1].selector = num(17);
    assert(route_execute(vm,calls,2,&r) == CVM_MISSING);
    assert(r.calls == 1 && r.syscalls == 1);
    assert(!r.written && !r.emitted && !r.returned);
    expect_value(vm,3,5);
    calls[1] = calls[0];
    calls[1].count = 129;
    assert(route_execute(vm,calls,2,&r) == CVM_LIMIT);
    expect_value(vm,3,5);
    calls[1].count = 1;
    assert(route_execute(vm,calls,2,&r) == CVM_MISSING);
    expect_value(vm,3,5);
    /* Hit the call cap after many writes to the same slot. Undo must
     * restore its original value in reverse order. */
    for (i = 1; i < 129; ++i) calls[i] = calls[0];
    assert(route_execute(vm,calls,129,&r) == CVM_LIMIT);
    assert(r.calls == 128 && !r.written && !r.returned && !r.emitted);
    expect_value(vm,3,5);
    assert(route_execute(vm,calls,1,&r) == CVM_OK);
    expect_value(vm,3,11);
    /* Truncated lookup keys cannot identify cached dispatches. Both
     * failures must roll back the insertion in the first call. */
    route_rewind(vm);
    calls[0].args = args+2;
    calls[1] = calls[0];
    calls[1].address.limb[2] = 1;
    assert(route_execute(vm,calls,2,&r) == CVM_MISSING);
    expect_value(vm,3+8192,0);
    calls[1] = calls[0];
    calls[1].selector.limb[3] = 1;
    assert(route_execute(vm,calls,2,&r) == CVM_MISSING);
    expect_value(vm,3+8192,0);
    /* Reuse a reverted bucket for a different key, then rewind. */
    args[2] = num(3+2*8192);
    assert(route_execute(vm,calls,1,&r) == CVM_OK);
    expect_value(vm,3+2*8192,13);
    expect_value(vm,3+8192,0);
    route_rewind(vm);
    expect_value(vm,3+2*8192,0);
    args[3].limb[3] = (CvmWord)-1;
    assert(route_execute(vm,calls,1,&r) == CVM_OPERAND);
    assert(!r.steps && !r.written && !r.returned);
    args[3] = num(13);
    /* Fill every bucket across transactions, including one pre-existing
     * key. Repeated writes must never overflow the rewind journal. */
    for (i = 0; i < 8192; ++i) {
        args[2] = num(i);
        assert(route_execute(vm,calls,1,&r) == CVM_OK);
        assert(route_execute(vm,calls,1,&r) == CVM_OK);
    }
    args[2] = num(8192);
    assert(route_execute(vm,calls,1,&r) == CVM_LIMIT);
    expect_value(vm,3,13);
    route_rewind(vm);
    route_rewind(vm);
    for (i = 0; i < 8192; ++i) expect_value(vm,i,i == 3 ? 5 : 0);
    calls[0].args = args;
    route_free(vm);
    cvm_hints_free(hints);
    cvm_program_free(program);

    /* A contract panic after StorageWrite rolls back the write and
     * preserves only the panic words until the next transaction. */
    program = build(&length,1);
    assert(program);
    hints = cvm_hints(program,&syscall,1);
    assert(hints);
    contract.code = program;
    contract.hints = hints;
    vm = route_new(&contract,1,initial,1,NULL,NULL);
    assert(vm);
    assert(route_execute(vm,calls,1,&r) == CVM_ASSERT);
    assert(r.calls == 1 && !r.written && !r.emitted && !r.returned);
    assert(route_panic_gas(vm,&returned) && returned == 1110000000UL-49970);
    payload = route_failure(vm,&n);
    assert(n == 2 && payload && payload[0].limb[0] == 3 && payload[1].limb[0] == 11);
    expect_value(vm,3,5);
    calls[0].selector = num(17);
    assert(route_execute(vm,calls,1,&r) == CVM_MISSING);
    assert(!route_failure(vm,&n) && n == 0);
    assert(!route_panic_gas(vm,&returned));
    calls[0].selector = entry.selector;
    route_gas_exact(vm,0);
    /* The fixed test program expects the two-cell success response. */
    assert(route_execute(vm,calls,1,&r) == CVM_HINT);
    assert(!route_panic_gas(vm,&returned) && !r.written);
    route_gas(vm,0);
    assert(route_execute(vm,calls,1,&r) == CVM_ASSERT);
    assert(route_panic_gas(vm,&returned) && returned == 1110000000UL-49970);
    route_free(vm);
    cvm_hints_free(hints);
    cvm_program_free(program);
    puts("routes: storage, collisions, rollback, panic, bounds and reuse passed");
    return 0;
}
