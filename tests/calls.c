/* Calls inside calls: results, gas, undo, limits and records. */
#include "contract.h"
#include "revert_text.h"

static char diagnostic[16384];

enum { WRITE_PANIC = 1, CATCH, CHAIN, LIBRARY, PEEK, RETURN, FOREVER };

/* Slot := value, one event and one message, all naming value. */
static void leave_traces(Script *s, CvmWord slot, CvmWord value)
{
    ask(s,"StorageWrite");
    word(s,0); word(s,slot); word(s,value);
    answer(s,5,0);
    ask(s,"EmitEvent");
    args(s,value,value+1); args(s,0,0);
    answer(s,6,0);
    ask(s,"SendMessageToL1");
    word(s,99); args(s,value,value+1);
    answer(s,5,0);
}
/* Their price: 49,970 + 0 + 2,770 + 600. */
#define TRACES 53340UL
#define ENTRY 10000UL
#define CALL 81360UL            /* 91,360 less the prepaid 10,000 */
#define LIBRARY_CALL 78660UL

static size_t call(Script *s, const char *name, CvmWord target, CvmWord selector)
{
    ask(s,name);
    word(s,target); word(s,selector); args(s,0,16);
    return answer(s,6,2);
}

/* Contracts 1 and 2 share this script. */
static void shop_and_bank(Script *s)
{
    size_t r;
    memset(s,0,sizeof *s);
    entry(s,CVM_EXTERNAL,num(WRITE_PANIC));
    leave_traces(s,1,8);
    leave(s,1,ARGS,3,5);
    entry(s,CVM_EXTERNAL,num(CATCH));
    leave_traces(s,1,7);
    r = call(s,"CallContract",2,WRITE_PANIC);
    leave_traces(s,2,9);
    leave(s,0,SPAN,r+2,0);
}

/* A writes, calls B, which writes and panics. A catches, writes and returns
 * what it was told. */
static void caught(void)
{
    static Script s;
    World w;
    const CvmCall *a, *b;
    const CvmReceipt *r;
    open_world(&w,NULL);
    shop_and_bank(&s);
    place(&w,0,&s);
    place(&w,1,&s);
    assert(run(&w,0,num(CATCH)) == CVM_RETURNED);
    r = &w.r;
    assert(is(&w,CVM_RETURNED,CVM_WHY_NOTHING));
    assert(r->result_count == 3 && same(r->result,num(3)) && same(r->result+1,num(4)) &&
           same(r->result+2,text("ENTRYPOINT_FAILED")));
    /* The spent gas of the failed call stays spent. */
    assert(r->gas_used == ENTRY+TRACES+CALL+(ENTRY+TRACES)+TRACES);
    assert(r->gas_left == w.call.gas-r->gas_used);
    assert(r->calls == 2);
    a = cvm_call_at(w.worker,0);
    b = cvm_call_at(w.worker,1);
    assert(!cvm_call_at(w.worker,2));
    assert(a->parent == CVM_NO_CALL && a->depth == 1 && a->status == CVM_RETURNED && !a->undone);
    assert(b->parent == 0 && b->depth == 2 && b->status == CVM_PANICKED && b->undone);
    assert(b->via == CVM_SYS_CALL_CONTRACT && same(&b->caller,num(1)) &&
           same(&b->contract,num(2)) && same(&b->class_hash,num(101)) &&
           same(&b->selector,num(WRITE_PANIC)) && b->count == 16 && same(b->args+15,num(15)));
    assert(b->result_count == 2 && same(b->result+1,num(4)));
    assert(b->gas_given == w.call.gas-ENTRY-TRACES-CALL && b->gas_used == ENTRY+TRACES);
    /* Three writes happened, the one of B is undone. */
    assert(r->access_count == 3);
    assert(r->accesses[0].kind == CVM_ACCESS_WRITE && r->accesses[0].apply &&
           same(&r->accesses[0].contract,num(1)) && same(&r->accesses[0].value,num(7)));
    assert(r->accesses[1].call == 1 && r->accesses[1].undone && !r->accesses[1].apply &&
           same(&r->accesses[1].contract,num(2)));
    assert(r->accesses[2].call == 0 && r->accesses[2].apply && same(&r->accesses[2].key,num(2)));
    assert(r->event_count == 2 && same(r->events[0].keys,num(7)) && same(r->events[1].keys,num(9)));
    assert(r->events[1].key_count == 1 && !r->events[1].data_count &&
           same(&r->events[1].contract,num(1)));
    assert(r->message_count == 2 && same(r->messages[0].payload,num(7)) &&
           same(r->messages[1].payload,num(9)) && same(&r->messages[1].to,num(99)) &&
           r->messages[1].count == 1);
    /* Work of the failed call counts. */
    assert(r->total.syscalls[CVM_SYS_STORAGE_WRITE].count == 3);
    assert(r->total.syscalls[CVM_SYS_SEND_MESSAGE_TO_L1].items == 3);
    assert(a->own.syscalls[CVM_SYS_CALL_CONTRACT].count == 1 &&
           !b->own.syscalls[CVM_SYS_CALL_CONTRACT].count);
    assert(r->total.steps == a->own.steps+b->own.steps && !r->by_steps.steps);
    assert(w.asked[0] == 0 && w.asked[1] == 1 && w.asked[2] == 1 && w.witnesses == 2);
    /* At pre-0.13.4 replay, even an explicit catch cannot retain the
     * outer writes. Initial reads are still needed for proof execution. */
    w.call.flags = CVM_ABORT_INNER_FAILURE | CVM_COUNT_HOLES;
    assert(run(&w,0,num(CATCH)) == CVM_ENDED);
    assert(is(&w,CVM_ENDED,CVM_WHY_VM) && r->calls == 2);
    assert(!r->event_count && !r->message_count && r->access_count == 2);
    assert(!r->accesses[0].apply && r->accesses[0].undone);
    assert(!r->accesses[1].apply && r->accesses[1].undone);
    w.call.flags = 0;
    /* The outermost call panics: nothing survives. */
    assert(run(&w,1,num(WRITE_PANIC)) == CVM_PANICKED);
    assert(is(&w,CVM_PANICKED,CVM_WHY_NOTHING));
    assert(r->result_count == 2 && same(r->result,num(3)) && r->gas_used == ENTRY+TRACES);
    assert(!r->event_count && !r->message_count && r->access_count == 1 &&
           r->accesses[0].undone && !r->accesses[0].apply);
    close_world(&w);
}

/* Contract 1+d writes 10+d to its slot 0, calls contract 2+d and returns or
 * panics as bit d says. The deepest of the four has no one to call. Compare
 * the outcome with a tree walk that knows nothing of journals. */
static void chains(void)
{
    static Script s;
    World w;
    CvmLimits limits;
    CvmWord gas;
    unsigned fails, d, live[4], kept, stop;
    size_t cell[4];
    const CvmCall *c;
    size_t i;
    memset(&limits,0,sizeof limits);
    limits.flags = CVM_WORKER_CHECKED;
    for (stop = 0; stop <= 4; ++stop) for (fails = 0; fails < 32; ++fails) {
        /* Bit 4 repeats everything on the plain reference loop. */

        open_world(&w,fails & 16 ? &limits : NULL);
        for (d = 0; d < 4; ++d) {
            memset(&s,0,sizeof s);
            entry(&s,CVM_EXTERNAL,num(CHAIN));
            ask(&s,"StorageWrite");
            word(&s,0); word(&s,0); word(&s,10+d);
            answer(&s,5,0);
            if (d < 3) call(&s,"CallContract",d+2,CHAIN);
            ask(&s,"StorageRead");
            word(&s,0); word(&s,0);
            cell[d] = answer(&s,4,1);
            ask(&s,"EmitEvent");
            args(&s,d,d+1); args(&s,0,0);
            answer(&s,6,0);
            if (stop == d) call(&s,"CallContract",9,CHAIN);
            leave(&s,(int)(fails >> d & 1),SYSTEM,cell[d]+2,cell[d]+3);
            place(&w,(int)d,&s);
        }
        run(&w,0,num(CHAIN));
        /* Stop after a child returned or panicked, at each possible depth.
         * The four writes and reads up through the stopping call survive
         * in the log, all undone. No event survives, even from a sibling. */
        if (stop < 4) {
            assert(is(&w,CVM_ENDED,CVM_WHY_NO_CONTRACT));
            assert(w.r.failure.call == stop && w.r.calls == 4);
            assert(w.r.access_count == 8-stop && !w.r.event_count && !w.r.message_count);
            for (i = 0; i < w.r.access_count; ++i) {
                const CvmAccess *a = w.r.accesses+i;
                d = (unsigned)(i < 4 ? i : 7-i);
                assert(a->call == d && same(&a->contract,num(d+1)));
                assert(a->kind == (i < 4 ? CVM_ACCESS_WRITE : CVM_ACCESS_READ));
                assert(a->undone && !a->apply && same(&a->value,num(10+d)));
                assert(cvm_call_at(w.worker,d)->undone);
            }
            close_world(&w);
            continue;
        }
        assert(is(&w,fails & 1 ? CVM_PANICKED : CVM_RETURNED,CVM_WHY_NOTHING));
        /* Its own write is there after the child, failed or not. */
        assert(w.r.result_count == 1 && same(w.r.result,num(10)));
        gas = 0;
        for (d = 4; d-- > 0;) gas += ENTRY+49970+14070+(d < 3 ? CALL : 0);
        assert(w.r.gas_used == gas && w.r.calls == 4);
        kept = 0;
        for (d = 0; d < 4; ++d) {
            live[d] = !(fails >> d & 1) && (!d || live[d-1]);
            kept += live[d];
            c = cvm_call_at(w.worker,d);
            assert(c->depth == d+1 && c->undone == !live[d]);
            assert(c->status == (fails >> d & 1 ? CVM_PANICKED : CVM_RETURNED));
            assert(c->result_count == 1 && same(c->result,num(10+d)));
        }
        assert(w.r.event_count == kept && w.r.access_count == 8);
        /* The deepest call emits first. */
        for (i = 0; i < kept; ++i) assert(same(w.r.events[i].keys,num(kept-1-i)));
        for (i = 0; i < 8; ++i) {
            d = (unsigned)w.r.accesses[i].contract.limb[0]-1;
            assert(w.r.accesses[i].undone == !live[d]);
            assert(w.r.accesses[i].apply == (live[d] && w.r.accesses[i].kind == CVM_ACCESS_WRITE));
        }
        assert(!w.asked[0]);    /* every slot was written before it was read */
        close_world(&w);
    }
}

/* A library call keeps caller and contract and changes the class. */
static void library(void)
{
    static Script s, lib;
    World w;
    const CvmCall *c;
    size_t r;
    open_world(&w,NULL);
    memset(&s,0,sizeof s);
    memset(&lib,0,sizeof lib);
    entry(&s,CVM_EXTERNAL,num(LIBRARY));
    r = call(&s,"LibraryCall",101,PEEK);
    leave(&s,0,SPAN,r+2,0);
    entry(&lib,CVM_EXTERNAL,num(PEEK));
    ask(&lib,"StorageRead");
    word(&lib,0); word(&lib,3);
    r = answer(&lib,4,1);
    ask(&lib,"StorageWrite");
    word(&lib,0); word(&lib,4); word(&lib,44);
    answer(&lib,5,0);
    leave(&lib,0,SYSTEM,r+2,r+3);
    place(&w,0,&s);
    place(&w,1,&lib);
    assert(run(&w,0,num(LIBRARY)) == CVM_RETURNED);
    assert(w.r.result_count == 1 && same(w.r.result,num(1003)));
    assert(w.r.gas_used == ENTRY+LIBRARY_CALL+ENTRY+14070+49970);
    c = cvm_call_at(w.worker,1);
    assert(same(&c->contract,num(1)) && same(&c->caller,num(77)) &&
           same(&c->class_hash,num(101)) && c->via == CVM_SYS_LIBRARY_CALL);
    assert(w.r.accesses[1].apply && same(&w.r.accesses[1].contract,num(1)));
    assert(!w.asked[1] && w.asked[2] == 1);
    close_world(&w);
}

/* Does the failure name this call as the one that did not start? */
static int wanted(const World *w, CvmWord kind, CvmWord via, CvmWord contract,
                  CvmWord class_hash, Felt selector)
{
    const CvmRefused *x;
    x = &w->r.failure.refused;
    return x->kind == kind && x->via == via && same(&x->contract,num(contract)) &&
        same(&x->class_hash,num(class_hash)) && same(&x->selector,selector);
}

static int nothing_wanted(const World *w)
{
    return wanted(w,0,0,0,0,num(0));
}

/* A call into each of the ways not to run. */
static void refused(void)
{
    static Script s;
    World w;
    size_t r;
    CvmWord need;
    open_world(&w,NULL);
    memset(&s,0,sizeof s);
    entry(&s,CVM_EXTERNAL,num(1));      /* no such entry point */
    r = call(&s,"CallContract",1,55);
    leave(&s,0,SPAN,r+2,0);
    entry(&s,CVM_EXTERNAL,num(2));      /* nothing deployed */
    call(&s,"CallContract",9,1);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(3));      /* undeclared class */
    call(&s,"LibraryCall",105,1);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(4));      /* calls something that returns */
    r = call(&s,"CallContract",1,RETURN);
    leave(&s,0,SPAN,r+2,0);
    entry(&s,CVM_EXTERNAL,num(RETURN));
    leave(&s,0,ARGS,5,6);
    entry(&s,CVM_EXTERNAL,num(FOREVER));
    call(&s,"CallContract",1,FOREVER);
    leave(&s,0,ARGS,0,0);
    place(&w,0,&s);
    assert(run(&w,0,num(1)) == CVM_RETURNED);
    assert(w.r.result_count == 2 && same(w.r.result,text("ENTRYPOINT_NOT_FOUND")) &&
           same(w.r.result+1,text("ENTRYPOINT_FAILED")));
    assert(w.r.gas_used == ENTRY+CALL && w.r.calls == 2);
    assert(!cvm_call_at(w.worker,1)->gas_used && !cvm_call_at(w.worker,1)->own.steps);
    run(&w,0,num(2));
    assert(is(&w,CVM_ENDED,CVM_WHY_NO_CONTRACT));
    assert(w.r.failure.call == 0 && w.r.failure.depth == 1 &&
           same(&w.r.failure.syscall,text("CallContract")) && same(&w.r.failure.contract,num(1)));
    assert(w.r.failure.gas_left == w.call.gas-ENTRY-CALL);
    assert(wanted(&w,CVM_EXTERNAL,CVM_SYS_CALL_CONTRACT,9,0,num(1)));
    assert(same(&w.r.failure.value,num(0)));
    run(&w,0,num(3));
    assert(is(&w,CVM_ENDED,CVM_WHY_NO_CLASS));
    assert(wanted(&w,CVM_EXTERNAL,CVM_SYS_LIBRARY_CALL,1,105,num(1)));
    assert(same(&w.r.failure.value,num(105)));
    /* Just enough for the caller, the syscall and the entry of the callee, then
     * one less, which fails in the callee, and one less than the syscall. */
    need = ENTRY+CALL+ENTRY;
    w.call.gas = need;
    assert(run(&w,0,num(4)) == CVM_RETURNED && !w.r.gas_left && nothing_wanted(&w));
    assert(w.r.result_count == 1 && same(w.r.result,num(5)));
    w.call.gas = need-1;
    assert(run(&w,0,num(4)) == CVM_RETURNED);
    assert(w.r.gas_used == ENTRY+CALL && w.r.calls == 2);
    assert(w.r.result_count == 2 && same(w.r.result,text("Out of gas")) &&
           same(w.r.result+1,text("ENTRYPOINT_FAILED")));
    w.call.gas = ENTRY+CALL-1;
    assert(run(&w,0,num(4)) == CVM_RETURNED);
    assert(w.r.gas_used == ENTRY && w.r.calls == 1);
    assert(w.r.result_count == 1 && same(w.r.result,text("Out of gas")));
    /* The outermost call has the same two rules. */
    w.call.gas = ENTRY-1;
    assert(run(&w,0,num(RETURN)) == CVM_PANICKED && !w.r.gas_used);
    assert(w.r.result_count == 1 && same(w.r.result,text("Out of gas")));
    w.call.gas = 1000000000;
    assert(run(&w,0,num(56)) == CVM_PANICKED && !w.r.gas_used);
    assert(same(w.r.result,text("ENTRYPOINT_NOT_FOUND")));
    /* Fifty calls deep is fine, the next one ends the transaction. */
    run(&w,0,num(FOREVER));
    assert(is(&w,CVM_ENDED,CVM_WHY_DEPTH));
    assert(w.r.calls == 50 && w.r.failure.depth == 50 && w.r.failure.call == 49);
    assert(cvm_call_at(w.worker,49)->status == CVM_ENDED && cvm_call_at(w.worker,0)->pc);
    assert(wanted(&w,CVM_EXTERNAL,CVM_SYS_CALL_CONTRACT,1,100,num(FOREVER)));
    close_world(&w);
}

/* A builtin that refuses its input is an error of the contract and ends the
 * transaction. The host must not be sent to another VM for it. */
static void builtin_refuses(void)
{
    static Script s;
    World w;
    Felt big = {{0,0,1,0}}, point[5];
    int i;
    open_world(&w,NULL);
    memset(&s,0,sizeof s);
    entry(&s,CVM_EXTERNAL,num(1));      /* 2^128 is out of range */
    s.entries[0].count = 1;
    s.entries[0].builtins[0] = CVM_RANGE128;
    push(&s,big);
    op(&s,0x400280007ff97fffUL);
    entry(&s,CVM_EXTERNAL,num(2));      /* P+1*P meets equal points */
    s.entries[1].count = 1;
    s.entries[1].builtins[0] = CVM_EC_OP;
    point[0] = point[2] = hex("0x1ef15c18599971b7beced415a40f0c7deacfd9b0d1819e03d723d8bc943cfca");
    point[1] = point[3] = hex("0x5668060aa49730b7be4801df46ec62de53ecd11abe43a32873000c36e8dc1f");
    point[4] = num(1);
    for (i = 0; i < 5; ++i) {
        push(&s,point[i]);
        op(&s,0x400280007ff97fffUL+((CvmWord)i << 32));
    }
    op(&s,0x480280057ff98000UL);
    leave(&s,0,ARGS,0,0);
    place(&w,0,&s);
    for (i = 1; i <= 2; ++i) {
        run(&w,0,num((CvmWord)i));
        assert(is(&w,CVM_ENDED,CVM_WHY_VM));
        assert(w.r.failure.error == CVM_BUILTIN && !w.r.failure.call);
    }
    assert(w.r.failure.pc == s.entries[1].pc+15);
    close_world(&w);
}

/* A class writes behind an array that it was given. In Cairo 1 Starknet refuses that
 * only for the program, and when the class is done. The next call sees nothing of it.
 * tests/writes.py compares many more with Starknet. */
static void sealed(void)
{
    static Script s;
    static Felt many[64];
    static const CvmWord writes[] = {
        0x400380007ffd7ffcUL,           /* [[fp-3]] = [fp-4]: behind the calldata */
        0x400380037ffd7ffcUL,           /* and further on */
        0x4003802f7ffd7ffcUL            /* the last of 64 cells, if 16 are used */
    };
    World w;
    CvmLimits l;
    CvmWord i, last;
    int way;
    size_t r;
    last = sizeof writes/sizeof *writes;
    memset(&l,0,sizeof l);
    for (way = 0; way < 3; ++way) {
        l.flags = way == 1 ? CVM_WORKER_CHECKED : 0;
        l.cells = way == 2 ? 64 : 0;
        open_world(&w,&l);
        memset(&s,0,sizeof s);
        for (i = 0; i < last; ++i) {
            entry(&s,CVM_EXTERNAL,num(i+1));
            op(&s,writes[i]);
            leave(&s,0,ARGS,0,0);
        }
        entry(&s,CVM_EXTERNAL,num(++i));        /* the first cell that never fits */
        op(&s,0x400380307ffd7ffcUL);
        leave(&s,0,ARGS,0,0);
        entry(&s,CVM_EXTERNAL,num(++i));        /* read what nobody wrote */
        op(&s,0x480280007ffd8000UL);            /* [ap] = [[fp-3]], ap++ */
        leave(&s,0,ARGS,0,0);
        entry(&s,CVM_EXTERNAL,num(++i));        /* behind the answer of a call */
        r = call(&s,"CallContract",1,last+4);
        load_from(&s,r+3);
        op(&s,0x400180007fff7ffcUL);            /* [[ap-1]] = [fp-4] */
        leave(&s,0,ARGS,0,0);
        entry(&s,CVM_EXTERNAL,num(last+4));
        leave(&s,0,ARGS,0,0);
        for (i = last+5; i <= last+6; ++i) {    /* behind the program, with range_check96 */
            entry(&s,CVM_EXTERNAL,num(i));
            s.entries[i-1].count = 1;
            s.entries[i-1].builtins[0] = CVM_RANGE96;
            op(&s,0x1104800180018000UL); op(&s,4);      /* a call gives the address behind it */
            op(&s,0x010780017fff7fffUL); op(&s,4);
            op(&s,0x480a7fff7fff8000UL);
            op(&s,0x208b7fff7fff7ffeUL);
            op(&s,0x400180327fff7ffcUL);                /* [[ap-1]+50] = [fp-4] */
            if (i == last+6) op(&s,0x480a7ff97fff8000UL);       /* only this one returns the pointer */
            leave(&s,0,ARGS,0,0);
        }
        place(&w,0,&s);
        w.call.args = many;
        w.call.count = 16;
        for (i = 1; i <= last+3; ++i) {
            run(&w,0,num(i));
            if (i == last+1 && way == 2) {      /* a larger limit helps */
                assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_LIMIT));
                assert(!strcmp(w.r.failure.field,"limits.cells"));
            } else if (i == last+2) {
                assert(is(&w,CVM_ENDED,CVM_WHY_VM) && w.r.failure.error == CVM_MISSING);
            } else assert(w.r.status == CVM_RETURNED && !w.r.result_count);
            run(&w,0,num(last+2));              /* nothing is left of any of them */
            assert(is(&w,CVM_ENDED,CVM_WHY_VM) && w.r.failure.error == CVM_MISSING);
        }
        if (way == 2) {                 /* the calldata fills all cells of its segment */
            w.call.count = 64;
            run(&w,0,num(1));
            assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_LIMIT));
            assert(!strcmp(w.r.failure.field,"limits.cells"));
        }
        assert(run(&w,0,num(last+4)) == CVM_RETURNED);
        w.call.count = 0;
        run(&w,0,num(last+5));
        assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_RETURN));
        run(&w,0,num(last+6));
        assert(is(&w,CVM_ENDED,CVM_WHY_VM) && w.r.failure.error == CVM_ADDRESS);
        close_world(&w);
    }
}

static size_t deploy(Script *s, CvmWord class_hash, CvmWord salt, CvmWord n, CvmWord zero)
{
    ask(s,"Deploy");
    word(s,class_hash); word(s,salt); args(s,0,n); word(s,zero);
    return answer(s,7,3);
}

/* Exercise the real deployment rule in a call, with and without a table.
 * A wide constructor argument tests both high Pedersen digits. */
static void deploy_address(void)
{
    static Script s, child;
    CvmDeploy d;
    Felt expected;
    World w;
    CvmCallbacks original;
    size_t r;
    int tables;

    entry(&s,CVM_EXTERNAL,num(1));
    r = deploy(&s,101,201,3,0);
    leave(&s,0,SYSTEM,r+2,r+3);
    entry(&child,CVM_CONSTRUCTOR,hex("0x28ffe4ff0f226a9107253e17a904099aa4f63a02a5621de0576e5aa71bc5194"));
    leave(&child,0,ARGS,0,0);
    for (tables = 0; tables <= 1; ++tables) {
        open_world(&w,NULL);
        if (tables) {
            close_world(&w);
            assert(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&w.engine));
            assert(!cvm_worker_create(w.engine,NULL,&w.worker));
        }
        place(&w,0,&s);
        place(&w,1,&child);
        original = w.host;
        w.pool[2] = hex("0x800000000000011000000000000000000000000000000000000000000000000");
        d.deployer = num(1);
        d.class_hash = num(101);
        d.salt = num(201);
        d.args = w.pool;
        d.count = 3;
        assert(cvm_deploy_address(NULL,&d,&expected) == CVM_HOST_OK);
        w.host.deploy_address = cvm_deploy_address;
        assert(run(&w,0,num(1)) == CVM_RETURNED);
        assert(w.r.result_count == 1 && same(w.r.result,expected));
        assert(w.r.calls == 2 && same(&cvm_call_at(w.worker,1)->contract,expected));
        assert(w.r.gas_used == 2*ENTRY+137120+3*4850);
        assert(w.r.access_count == 1 && w.r.accesses[0].apply &&
               same(&w.r.accesses[0].contract,expected));
        w.host = original;
        assert(run(&w,0,num(1)) == CVM_RETURNED && w.asked[4] == 1);
        assert(w.r.result_count == 1 && same(w.r.result,d.salt));
        close_world(&w);
    }
}

static void deploys(void)
{
    static Script s, child, bare, bad;
    World w;
    CvmRules shallow;
    const CvmCall *c;
    size_t r;
    open_world(&w,NULL);
    memset(&s,0,sizeof s);
    memset(&child,0,sizeof child);
    memset(&bare,0,sizeof bare);
    memset(&bad,0,sizeof bad);
    entry(&child,CVM_CONSTRUCTOR,hex("0x28ffe4ff0f226a9107253e17a904099aa4f63a02a5621de0576e5aa71bc5194"));
    ask(&child,"StorageWrite");
    word(&child,0); word(&child,1); word(&child,5);
    answer(&child,5,0);
    leave(&child,0,ARGS,1,3);
    entry(&child,CVM_EXTERNAL,num(PEEK));
    ask(&child,"StorageRead");
    word(&child,0); word(&child,1);
    r = answer(&child,4,1);
    leave(&child,0,SYSTEM,r+2,r+3);
    entry(&bare,CVM_EXTERNAL,num(PEEK));
    leave(&bare,0,ARGS,0,0);
    entry(&bad,CVM_CONSTRUCTOR,num(0));
    leave(&bad,1,ARGS,0,0);
    /* Deploy at 200, call the new contract, return what it stored. */
    entry(&s,CVM_EXTERNAL,num(1));
    deploy(&s,101,200,3,0);
    r = call(&s,"CallContract",200,PEEK);
    leave(&s,0,SPAN,r+2,0);
    entry(&s,CVM_EXTERNAL,num(2));      /* the result of the constructor */
    r = deploy(&s,101,200,3,1);
    leave(&s,0,SPAN,r+3,0);
    entry(&s,CVM_EXTERNAL,num(3));      /* no constructor */
    r = deploy(&s,102,201,0,0);
    leave(&s,0,SYSTEM,r+2,r+3);
    entry(&s,CVM_EXTERNAL,num(4));      /* no constructor, but arguments */
    deploy(&s,102,201,1,0);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(5));      /* the constructor panics */
    deploy(&s,103,201,0,0);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(6));      /* twice */
    deploy(&s,102,201,0,0);
    deploy(&s,102,201,0,0);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(7));      /* at an old contract */
    deploy(&s,102,2,0,0);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(8));      /* undeclared class */
    deploy(&s,107,201,0,0);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(9));      /* neither zero nor one */
    deploy(&s,102,201,0,2);
    leave(&s,0,ARGS,0,0);
    place(&w,0,&s);
    place(&w,1,&child);
    place(&w,2,&bare);
    place(&w,3,&bad);
    assert(run(&w,0,num(1)) == CVM_RETURNED);
    assert(w.r.result_count == 1 && same(w.r.result,num(5)));
    /* 137,120 and three arguments of 4,850. */
    assert(w.r.gas_used == ENTRY+137120+3*4850+ENTRY+49970+CALL+ENTRY+14070);
    c = cvm_call_at(w.worker,1);
    assert(c->kind == CVM_CONSTRUCTOR && same(&c->caller,num(1)) && same(&c->contract,num(200)) &&
           c->via == CVM_SYS_DEPLOY && c->count == 3 &&
           same(&c->selector,hex("0x28ffe4ff0f226a9107253e17a904099aa4f63a02a5621de0576e5aa71bc5194")));
    assert(w.r.access_count == 3 && w.r.accesses[0].kind == CVM_ACCESS_DEPLOY &&
           w.r.accesses[0].apply && same(&w.r.accesses[0].contract,num(200)) &&
           same(&w.r.accesses[0].value,num(101)) && w.r.accesses[1].apply);
    assert(w.r.total.syscalls[CVM_SYS_DEPLOY].count == 1 &&
           w.r.total.syscalls[CVM_SYS_DEPLOY].items == 3);
    assert(run(&w,0,num(2)) == CVM_RETURNED && w.r.result_count == 2 && same(w.r.result,num(1)));
    assert(same(&cvm_call_at(w.worker,1)->caller,num(1)));
    assert(run(&w,0,num(3)) == CVM_RETURNED && same(w.r.result,num(201)));
    assert(w.r.gas_used == ENTRY+137120 && w.r.calls == 2 &&
           !cvm_call_at(w.worker,1)->own.steps);
    run(&w,0,num(4));
    assert(is(&w,CVM_ENDED,CVM_WHY_CONSTRUCTOR) && w.r.failure.call == 0);
    assert(wanted(&w,CVM_CONSTRUCTOR,CVM_SYS_DEPLOY,201,102,num(0)));
    run(&w,0,num(5));
    assert(is(&w,CVM_ENDED,CVM_WHY_CONSTRUCTOR));
    assert(nothing_wanted(&w) && w.r.calls == 2);
    assert(cvm_call_at(w.worker,1)->status == CVM_PANICKED &&
           cvm_call_at(w.worker,0)->status == CVM_ENDED);
    assert(w.r.access_count && w.r.accesses[0].kind == CVM_ACCESS_DEPLOY &&
           w.r.accesses[0].undone && !w.r.accesses[0].apply);
    run(&w,0,num(6));
    assert(is(&w,CVM_ENDED,CVM_WHY_ADDRESS_TAKEN));
    assert(wanted(&w,CVM_CONSTRUCTOR,CVM_SYS_DEPLOY,201,102,num(0)));
    run(&w,0,num(7));
    assert(is(&w,CVM_ENDED,CVM_WHY_ADDRESS_TAKEN));
    assert(wanted(&w,CVM_CONSTRUCTOR,CVM_SYS_DEPLOY,2,102,num(0)));
    run(&w,0,num(8));
    assert(is(&w,CVM_ENDED,CVM_WHY_NO_CLASS));
    assert(wanted(&w,CVM_CONSTRUCTOR,CVM_SYS_DEPLOY,201,107,num(0)));
    assert(same(&w.r.failure.value,num(107)));
    /* A constructor that exists is named also if it is one call too deep. */
    shallow = *w.call.rules;
    shallow.max_depth = 1;
    w.call.rules = &shallow;
    run(&w,0,num(5));
    assert(is(&w,CVM_ENDED,CVM_WHY_DEPTH) && w.r.failure.depth == 1);
    assert(wanted(&w,CVM_CONSTRUCTOR,CVM_SYS_DEPLOY,201,103,
        hex("0x28ffe4ff0f226a9107253e17a904099aa4f63a02a5621de0576e5aa71bc5194")));
    ++shallow.max_depth;
    run(&w,0,num(9));
    assert(is(&w,CVM_ENDED,CVM_WHY_ARGUMENT));
    assert(w.r.failure.cell == 6 && same(&w.r.failure.value,num(2)) && nothing_wanted(&w));
    assert(revert_text(diagnostic,sizeof diagnostic,w.worker,&w.call,&w.r,1));
    assert(strstr(diagnostic,"Invalid syscall input: 0x2; The deploy_from_zero field in "
                  "the deploy system call must be 0 or 1."));
    w.call.mode = CVM_VALIDATE;
    run(&w,0,num(3));
    assert(is(&w,CVM_ENDED,CVM_WHY_VALIDATE));
    w.call.flags = 0;
    /* An outermost constructor panics like any call, and may be missing. */
    w.call.kind = CVM_CONSTRUCTOR;
    assert(run(&w,3,num(0)) == CVM_PANICKED && w.r.gas_used == ENTRY);
    run(&w,2,num(0));
    assert(is(&w,CVM_ENDED,CVM_WHY_CONSTRUCTOR) && w.r.failure.call == CVM_NO_CALL);
    assert(wanted(&w,CVM_CONSTRUCTOR,0,3,102,num(0)));
    w.call.count = 0;
    assert(run(&w,2,num(0)) == CVM_RETURNED && !w.r.gas_used && w.r.calls == 1);
    close_world(&w);
}

/* A class change is seen by later calls and undone with its call. */
static void class_changes(void)
{
    static Script s, next;
    World w;
    size_t r;
    int i;
    open_world(&w,NULL);
    memset(&s,0,sizeof s);
    memset(&next,0,sizeof next);
    for (i = 0; i < 2; ++i) {
        entry(&s,CVM_EXTERNAL,num(1+(CvmWord)i));       /* change, then return or panic */
        ask(&s,"ReplaceClass");
        word(&s,101);
        answer(&s,3,0);
        leave(&s,i,ARGS,0,0);
        entry(&s,CVM_EXTERNAL,num(3+(CvmWord)i));
        call(&s,"CallContract",1,1+(CvmWord)i);
        r = call(&s,"CallContract",1,RETURN);
        leave(&s,0,SPAN,r+2,0);
    }
    entry(&s,CVM_EXTERNAL,num(RETURN));
    leave(&s,0,ARGS,1,2);
    entry(&s,CVM_EXTERNAL,num(9));
    ask(&s,"ReplaceClass");
    word(&s,107);
    answer(&s,3,0);
    leave(&s,0,ARGS,0,0);
    entry(&next,CVM_EXTERNAL,num(RETURN));
    leave(&next,0,ARGS,2,3);
    place(&w,0,&s);
    place(&w,1,&next);
    assert(run(&w,0,num(3)) == CVM_RETURNED && same(w.r.result,num(2)));
    assert(w.r.accesses[0].kind == CVM_ACCESS_REPLACE && w.r.accesses[0].apply);
    assert(same(&cvm_call_at(w.worker,2)->class_hash,num(101)));
    assert(run(&w,0,num(4)) == CVM_RETURNED && same(w.r.result,num(1)));
    assert(w.r.accesses[0].undone && !w.r.accesses[0].apply);
    /* Asked once, although the change in between was undone. */
    assert(w.asked[1] == 1 && w.asked[2] == 1);
    run(&w,0,num(9));
    assert(is(&w,CVM_ENDED,CVM_WHY_NO_CLASS));
    assert(nothing_wanted(&w) && same(&w.r.failure.value,num(107)));
    close_world(&w);
}

/* A failed call tells where each of its open Cairo functions was called. */
static void frames(void)
{
    enum { MOST = CVM_FRAMES+3 };
    static Script s;
    World w;
    CvmLimits limits;
    const CvmCall *c;
    size_t at[MOST+1][MOST], fails[MOST+1], i, n;
    int way;
    memset(&s,0,sizeof s);
    for (n = 0; n <= MOST; ++n) {
        entry(&s,CVM_EXTERNAL,num(100+n));
        /* Each function begins right behind the call to it. The calls of two
         * words are relative. Those of one word take the address from [ap-1]:
         * three words behind the return address that the last call left there. */
        for (i = 0; i < n; ++i) {
            if (i & 1) {
                op(&s,0x482680017fff8000UL);
                op(&s,3);
            }
            at[n][i] = s.n;
            op(&s,i & 1 ? 0x10907fff80018000UL : 0x1104800180018000UL);
            if (!(i & 1)) op(&s,2);
        }
        push(&s,num(3));
        fails[n] = s.n;
        op(&s,0x400680017fff7fffUL);        /* assert [ap-1] = 4 */
        op(&s,4);
        leave(&s,0,ARGS,0,0);
        entry(&s,CVM_EXTERNAL,num(200+n));
        call(&s,"CallContract",1,100+n);
        leave(&s,0,ARGS,0,0);
    }
    entry(&s,CVM_EXTERNAL,num(1));
    leave(&s,1,ARGS,0,0);
    memset(&limits,0,sizeof limits);
    for (way = 0; way < 4; ++way) {
        limits.flags = way & 1 ? CVM_WORKER_CHECKED : 0;
        open_world(&w,&limits);
        place(&w,0,&s);
        w.metering[0] = way & 2 ? CVM_BY_STEPS : CVM_BY_GAS;
        for (n = 0; n <= MOST; ++n) {
            run(&w,0,num(200+n));
            assert(is(&w,CVM_ENDED,CVM_WHY_VM) && w.r.failure.error == CVM_ASSERT);
            assert(w.r.calls == 2 && w.r.failure.call == 1 && nothing_wanted(&w));
            assert(revert_text(diagnostic,sizeof diagnostic,w.worker,&w.call,&w.r,1));
            assert(strstr(diagnostic,"An ASSERT_EQ instruction failed: 3 != 4.\n"));
            assert(!!strstr(diagnostic,"Error at pc=") == !!(way & 2));
            assert(!revert_text(diagnostic,8,w.worker,&w.call,&w.r,1));
            c = cvm_call_at(w.worker,1);
            assert(c->pc == fails[n] && w.r.failure.pc == fails[n]);
            assert(c->frame_count == (n < CVM_FRAMES ? n : CVM_FRAMES));
            for (i = 0; i < c->frame_count; ++i) assert(c->frames[i] == at[n][n-1-i]);
            c = cvm_call_at(w.worker,0);
            assert(c->pc && !c->frame_count);
        }
        assert(run(&w,0,num(1)) == CVM_PANICKED);
        assert(!cvm_worker_fault(w.worker));
        c = cvm_call_at(w.worker,0);
        assert(!c->pc && !c->frames && !c->frame_count);
        close_world(&w);
    }
}

/* Steps-metered classes take steps from one budget and cost no gas. */
static void steps_metered(void)
{
    static Script s;
    World w;
    const CvmCall *c;
    CvmWord steps, inner;
    size_t r;
    open_world(&w,NULL);
    memset(&s,0,sizeof s);
    entry(&s,CVM_EXTERNAL,num(1));
    call(&s,"CallContract",2,RETURN);
    r = call(&s,"CallContract",3,RETURN);
    leave(&s,0,SPAN,r+2,0);
    entry(&s,CVM_EXTERNAL,num(RETURN));
    leave(&s,0,ARGS,4,5);
    place(&w,0,&s);
    place(&w,1,&s);
    place(&w,2,&s);
    w.metering[1] = CVM_BY_STEPS;
    assert(run(&w,0,num(1)) == CVM_RETURNED);
    assert(w.r.gas_used == ENTRY+CALL+0+CALL+ENTRY);
    c = cvm_call_at(w.worker,1);
    assert(c->metering == CVM_BY_STEPS && c->gas_given == 10000000000UL && !c->gas_used);
    assert(cvm_call_at(w.worker,2)->metering == CVM_BY_GAS);
    assert(w.r.by_steps.steps == c->own.steps && w.r.total.steps > c->own.steps);
    inner = c->own.steps;
    w.call.steps = inner+1;
    assert(run(&w,0,num(1)) == CVM_RETURNED);
    w.call.steps = inner;
    run(&w,0,num(1));
    assert(is(&w,CVM_ENDED,CVM_WHY_STEPS));
    assert(w.r.failure.steps == inner && w.r.failure.depth == 1 && w.r.calls == 2);
    assert(w.r.failure.gas_left == w.call.gas-ENTRY-CALL);
    w.call.steps = inner-1;
    run(&w,0,num(1));
    assert(is(&w,CVM_ENDED,CVM_WHY_STEPS));
    assert(w.r.failure.steps == inner-1 && w.r.failure.depth == 2);
    assert(w.r.failure.gas_left == w.call.gas-ENTRY-CALL);
    /* Metered by steps at the top: so is everything below. */
    w.metering[0] = CVM_BY_STEPS;
    w.call.steps = 1000000;
    w.call.gas = 0;
    assert(run(&w,0,num(1)) == CVM_RETURNED && !w.r.gas_used && !w.r.gas_left);
    assert(cvm_call_at(w.worker,2)->metering == CVM_BY_STEPS);
    steps = w.r.total.steps;
    assert(w.r.by_steps.steps == steps);
    w.call.steps = steps;
    assert(run(&w,0,num(1)) == CVM_RETURNED);
    w.call.steps = steps-1;
    run(&w,0,num(1));
    assert(is(&w,CVM_ENDED,CVM_WHY_STEPS) && w.r.failure.steps == steps-1);
    close_world(&w);
}

/* Answers of the host that are errors or make no sense, at depth one. */
static int bad_storage(void *data, const Felt *contract, const Felt *key, Felt *value)
{
    (void)data; (void)contract; (void)key;
    memset(value,0xff,sizeof *value);
    return CVM_HOST_OK;
}

static int bad_class(void *data, const Felt *hash, CvmCode *code)
{
    (void)data; (void)hash; (void)code;
    return CVM_HOST_OK;         /* but no image */
}

static int bad_address(void *data, const CvmDeploy *d, Felt *contract)
{
    (void)data; (void)d;
    memset(contract,0,sizeof *contract);
    contract->limb[3] = 1UL << 59;      /* 2^251 */
    return CVM_HOST_OK;
}

static int busy_storage(void *data, const Felt *contract, const Felt *key, Felt *value)
{
    World *w = data;
    CvmReceipt r;
    (void)contract; (void)key;
    assert(cvm_worker_call(w->worker,&w->call,&r) == CVM_BAD_REQUEST);
    assert(r.failure.reason == CVM_WHY_BUSY);
    *value = num(6);
    return CVM_HOST_OK;
}

static void hosts(void)
{
    static const struct { int code; CvmStatus status; CvmReason why; } codes[] = {
        {CVM_HOST_NONE, CVM_HOST_FAILED, CVM_WHY_HOST_FAIL},
        {CVM_HOST_CANNOT, CVM_UNSUPPORTED, CVM_WHY_HOST_CANNOT},
        {CVM_HOST_FAIL, CVM_HOST_FAILED, CVM_WHY_HOST_FAIL},
        {17, CVM_HOST_FAILED, CVM_WHY_HOST_FAIL}
    };
    static Script s;
    World w;
    CvmCallbacks good;
    size_t i, r;
    open_world(&w,NULL);
    memset(&s,0,sizeof s);
    entry(&s,CVM_EXTERNAL,num(1));
    ask(&s,"StorageRead");
    word(&s,0); word(&s,1);
    r = answer(&s,4,1);
    leave(&s,0,SYSTEM,r+2,r+3);
    entry(&s,CVM_EXTERNAL,num(2));
    call(&s,"CallContract",3,1);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(3));
    call(&s,"LibraryCall",103,1);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(4));
    deploy(&s,100,300,0,0);
    leave(&s,0,ARGS,0,0);
    place(&w,0,&s);
    for (i = 0; i < 4; ++i) {
        w.code = codes[i].code;
        run(&w,0,num(1));
        assert(is(&w,codes[i].status,codes[i].why) && w.asked[0] == 1);
        run(&w,0,num(2));
        assert(is(&w,codes[i].status,codes[i].why) && w.asked[1] == 1);
        run(&w,0,num(4));
        assert(is(&w,codes[i].status,codes[i].why) && w.asked[4] == 1);
        if (!i) continue;       /* NONE is an answer to this question */
        run(&w,0,num(3));
        assert(is(&w,codes[i].status,codes[i].why) && w.asked[2] == 1);
    }
    w.code = CVM_HOST_OK;
    good = w.host;
    w.host.storage = bad_storage;
    run(&w,0,num(1));
    assert(is(&w,CVM_HOST_FAILED,CVM_WHY_HOST_FAIL));
    w.host.class_code = bad_class;
    run(&w,0,num(3));
    assert(is(&w,CVM_HOST_FAILED,CVM_WHY_HOST_FAIL));
    w.host.deploy_address = bad_address;
    run(&w,0,num(4));
    assert(is(&w,CVM_HOST_FAILED,CVM_WHY_HOST_FAIL));
    w.host.storage = busy_storage;
    assert(run(&w,0,num(1)) == CVM_RETURNED && same(w.r.result,num(6)));
    memset(&w.host,0,sizeof w.host);
    for (i = 1; i <= 4; ++i) {
        run(&w,0,num(i));
        assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_NO_CALLBACK));
    }
    w.host = good;
    assert(run(&w,0,num(1)) == CVM_RETURNED && same(w.r.result,num(1001)));
    close_world(&w);
}

/* Every limit of the library stops the call without a verdict, and the worker
 * goes on. Each needs one more than it is given. */
/* Below MetaTxV0 everybody sees its transaction, whatever their class is
 * otherwise shown. After it the caller sees its own again. */
static void meta_tree(void)
{
    static const char execute[] =
        "0x15d40a3d6ca2ac30f4031e42be28da9b056fef9bb7357ac5e85627ee876e5ad";
    static const struct { const char *how; CvmWord target; } below[] = {
        {"CallContract",3}, {"CallContract",4}, {"LibraryCall",102}, {"LibraryCall",103}};
    static Script top, middle, leaf;
    static const CvmWord flags[] = {0, CVM_WORKER_CHECKED, CVM_WORKER_TRACE};
    CvmLimits l;
    CvmBound bounds[3];
    World w;
    size_t i;
    memset(&top,0,sizeof top);
    memset(&middle,0,sizeof middle);
    memset(&leaf,0,sizeof leaf);
    entry(&leaf,CVM_EXTERNAL,num(1));
    ask(&leaf,"GetExecutionInfo"); answer(&leaf,2,1);
    leave(&leaf,0,ARGS,0,0);
    entry(&middle,CVM_EXTERNAL,hex(execute));
    for (i = 0; i < 4; ++i) call(&middle,below[i].how,below[i].target,1);
    ask(&middle,"GetExecutionInfo"); answer(&middle,2,1);
    leave(&middle,0,ARGS,0,0);
    entry(&top,CVM_EXTERNAL,num(1));
    ask(&top,"MetaTxV0");
    word(&top,2); put(&top,hex(execute)); args(&top,0,16); args(&top,3,5);
    answer(&top,8,2);
    ask(&top,"GetExecutionInfo"); answer(&top,2,1);
    call(&top,"CallContract",4,1);
    leave(&top,0,ARGS,0,0);
    for (i = 0; i < 3; ++i) {
        bounds[i].resource = num(41+i);
        bounds[i].max_amount = num(51+i);
        bounds[i].max_price = num(61+i);
    }
    for (i = 0; i < 6; ++i) {
        memset(&l,0,sizeof l);
        l.steps = 4096;
        l.flags = flags[i%3];
        open_world(&w,&l);
        w.info.version = num(3);
        w.info.version.limb[2] = i/3;           /* also as a simulation */
        w.info.account = num(1);
        w.info.nonce = num(34);
        w.info.tip = num(35);
        w.info.bounds = bounds;
        w.info.bound_count = 3;
        w.shown[3] = CVM_SHOW_VERSION_1 | CVM_SHOW_TWO_BOUNDS;
        place(&w,0,&top);
        place(&w,1,&middle);
        place(&w,2,&leaf);
        place(&w,3,&leaf);
        run(&w,0,num(1));
        assert(is(&w,CVM_RETURNED,CVM_WHY_NOTHING));
        /* contract.c compares every cell with the right transaction. */
        assert(w.r.calls == 7 && w.infos == 7 && w.metas == 1);
        close_world(&w);
    }
}

static int full(const World *w, const char *name)
{
    return is(w,CVM_UNSUPPORTED,CVM_WHY_LIMIT) && w->r.failure.field &&
        !strcmp(w->r.failure.field,name);
}

static void limits(void)
{
    static const char *const names[] = {"limits.steps", "limits.calls", "limits.words",
        "limits.accesses", "limits.events", "limits.messages", "limits.bytes"};
    static Script s;
    size_t at[7];
    CvmLimits l;
    World w;
    int i;
    size_t *field;
    memset(&s,0,sizeof s);
    entry(&s,CVM_EXTERNAL,num(CATCH));
    leave_traces(&s,1,7);
    leave_traces(&s,2,9);
    call(&s,"CallContract",1,RETURN);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(RETURN));
    leave(&s,0,ARGS,0,0);
    /* steps, calls, words, accesses, events, messages, bytes: just enough is
     * found by the program, not by the code under test. */
    at[0] = 0;
    for (i = 0; i < 7; ++i) {
        memset(&l,0,sizeof l);
        l.steps = 1000;
        l.segments = 17;
        l.stack = l.cells = l.builtin_cells = 256;
        field = i == 0 ? &l.steps : i == 1 ? &l.calls : i == 2 ? &l.words :
            i == 3 ? &l.accesses : i == 4 ? &l.events : i == 5 ? &l.messages : &l.bytes;
        /* 16 arguments twice, two events and two messages of one felt. */
        at[1] = 2; at[2] = 36; at[3] = 2; at[4] = 2; at[5] = 2; at[6] = 0;
        if (i && at[i]) *field = at[i];
        open_world(&w,&l);
        place(&w,0,&s);
        assert(run(&w,0,num(CATCH)) == CVM_RETURNED);
        if (!i) at[0] = w.r.total.steps;
        close_world(&w);
        *field = at[i]-1;
        if (i == 6) *field = 1000;
        open_world(&w,&l);
        place(&w,0,&s);
        run(&w,0,num(CATCH));
        assert(full(&w,names[i]));
        w.call.count = 0;
        if (i < 6) assert(run(&w,0,num(RETURN)) == CVM_RETURNED);
        close_world(&w);
    }
}

/* What Starknet does around a nested call that ends the transaction. */
static void around_a_nested_call(void)
{
    static Script s, bad;
    static Felt many[300];
    CvmRules shallow;
    CvmLimits l;
    CvmHint *hint;
    CvmWord all, k;
    World w;
    open_world(&w,NULL);
    memset(&s,0,sizeof s);
    memset(&bad,0,sizeof bad);
    entry(&s,CVM_EXTERNAL,num(1));
    deploy(&s,101,201,0,0);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(2));              /* nothing is there */
    call(&s,"CallContract",7,RETURN);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(3));              /* a call, then a wrong domain */
    call(&s,"CallContract",1,RETURN);
    ask(&s,"StorageRead");
    word(&s,1); word(&s,1);
    answer(&s,4,1);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(4));              /* more gas than there is */
    put(&s,text("StorageWrite"));
    word(&s,w.call.gas+1); word(&s,0); word(&s,1); word(&s,1);
    answer(&s,5,0);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(5));              /* a second hint behind the call */
    call(&s,"CallContract",1,RETURN);
    hint = s.hints+s.hint_count++;
    hint->pc = s.n;
    hint->kind = CVM_ALLOC;                     /* [ap] = a new segment */
    op(&s,0x040780017fff7fffUL); op(&s,1);      /* ap += 1 */
    push(&s,num(7));
    op(&s,0x400080007ffe7fffUL);                /* [[ap-2]] = [ap-1] */
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(RETURN));
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(8));              /* two syscalls at one place */
    call(&s,"CallContract",1,RETURN);
    s.hints[s.hint_count] = s.hints[s.hint_count-1];
    ++s.hint_count;
    leave(&s,0,ARGS,0,0);
    entry(&bad,CVM_CONSTRUCTOR,num(9));
    spend(&bad,12345);
    leave(&bad,1,ARGS,0,0);
    place(&w,0,&s);
    place(&w,1,&bad);
    /* The fee of the ended transaction includes what the constructor used. */
    run(&w,0,num(1));
    assert(is(&w,CVM_ENDED,CVM_WHY_CONSTRUCTOR));
    assert(cvm_call_at(w.worker,1)->gas_used == ENTRY+12345);
    assert(w.r.failure.gas_left == w.call.gas-ENTRY-137120-ENTRY-12345);
    run(&w,0,num(2));
    assert(is(&w,CVM_ENDED,CVM_WHY_NO_CONTRACT));
    shallow = *w.call.rules;
    shallow.max_depth = 1;
    w.call.rules = &shallow;
    run(&w,0,num(2));
    assert(is(&w,CVM_ENDED,CVM_WHY_DEPTH) && wanted(&w,CVM_EXTERNAL,0,7,0,num(RETURN)));
    shallow.max_depth = 2;
    assert(run(&w,0,num(5)) == CVM_RETURNED);
    run(&w,0,num(8));
    assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_HINT));
    run(&w,0,num(4));
    assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_RETURN) && w.r.failure.gas_left == w.call.gas);
    /* The steps of a nested call are gone for its caller, at once. */
    w.metering[0] = CVM_BY_STEPS;
    run(&w,0,num(3));
    assert(is(&w,CVM_ENDED,CVM_WHY_ARGUMENT));
    all = w.r.failure.steps;
    for (k = 0; k < 2; ++k) {
        w.call.flags = k ? CVM_COUNT_HOLES : 0;
        for (w.call.steps = 1; w.call.steps <= all; ++w.call.steps) {
            run(&w,0,num(3));
            assert(is(&w,CVM_ENDED,CVM_WHY_STEPS));
            assert(w.r.failure.steps == w.call.steps);
        }
    }
    close_world(&w);
    /* A class may go as soon as its call is over, whatever comes next. */
    memset(&l,0,sizeof l);
    l.cells = 256;
    open_world(&w,&l);
    place(&w,0,&s);
    assert(run(&w,0,num(RETURN)) == CVM_RETURNED);
    cvm_class_destroy(w.classes[0]);
    place(&w,0,&bad);
    w.call.kind = CVM_CONSTRUCTOR;
    w.call.args = many;
    w.call.count = sizeof many/sizeof *many;
    run(&w,0,num(0));
    assert(full(&w,"limits.cells") && !w.witnesses);
    w.call.count = 0;
    assert(run(&w,0,num(0)) == CVM_PANICKED);
    close_world(&w);
}

/* The hint of an instruction that adds one to ap. Its answer is [ap]. */
static CvmHint *witness(Script *s, CvmHintKind kind)
{
    CvmHint *h = s->hints+s->hint_count++;
    memset(h,0,sizeof *h);
    h->pc = s->n;
    h->kind = kind;
    op(s,0x040780017fff7fffUL); op(s,1);
    return h;
}

/* [[ap]] = 7 in new room, of a constant size if size is not zero. */
static void room(Script *s, CvmWord size)
{
    CvmHint *h;
    h = witness(s,size ? CVM_ALLOC_CONST : CVM_ALLOC);
    if (size) h->args[0].kind = CVM_IMM;
    h->args[0].imm = num(size);
    push(s,num(7));
    op(s,0x400080007ffe7fffUL);                 /* [[ap-2]] = [ap-1] */
}

/* A contract is called, panics and is caught. The next call at the same depth takes the
 * same machine, and must find nothing of the first: it ends as after a call that did
 * nothing. Each use alone would notice something else that was left behind. */
static void after_a_caught_panic(void)
{
    enum { NOTHING = 1, ROOM, ARCS, POINT, WAYS };
    static Script a, b;
    CvmLimits l;
    CvmReceipt first;
    CvmHint *h;
    Felt wrote[2];
    CvmWord left, use, panics;
    size_t r;
    World w;
    memset(&l,0,sizeof l);
    l.points = 1;
    open_world(&w,&l);
    memset(&b,0,sizeof b);
    for (panics = 0; panics < 2; ++panics) for (use = NOTHING; use < WAYS; ++use) {
        entry(&b,CVM_EXTERNAL,num(10*panics+use));
        if (use == ROOM) { room(&b,5); room(&b,0); }
        if (use == ARCS) {
            if (panics) {                       /* 3 <= 9: which arc is left out? */
                witness(&b,CVM_ALLOC);
                h = witness(&b,CVM_ARCS);
                h->args[0].kind = CVM_DEREF;
                h->args[0].a.offset = -1;
                h->args[1].kind = h->args[2].kind = CVM_IMM;
                h->args[1].imm = num(3);
                h->args[2].imm = num(9);
            } else witness(&b,CVM_ARC_FIRST);   /* refused, for want of a question */
        }
        if (use == POINT) {
            ask(&b,"Secp256k1New");
            word(&b,7); word(&b,0); word(&b,8); word(&b,0);
            answer(&b,6,2);
        }
        leave(&b,(int)panics,ARGS,0,1);
    }
    place(&w,1,&b);
    for (use = NOTHING; use < WAYS; ++use) for (left = NOTHING; left < WAYS; ++left) {
        memset(&a,0,sizeof a);
        entry(&a,CVM_EXTERNAL,num(1));
        call(&a,"CallContract",2,10+left);
        r = call(&a,"CallContract",2,use);
        leave(&a,0,SPAN,r+2,0);
        place(&w,0,&a);
        run(&w,0,num(1));
        assert(w.r.calls == 3 && cvm_call_at(w.worker,1)->status == CVM_PANICKED);
        if (left == NOTHING) {
            first = w.r;
            memset(wrote,0,sizeof wrote);
            if (first.result_count) wrote[0] = first.result[0];
            assert(use == ARCS ? is(&w,CVM_UNSUPPORTED,CVM_WHY_HINT) : is(&w,CVM_RETURNED,CVM_WHY_NOTHING));
        }
        assert(w.r.status == first.status && w.r.result_count == first.result_count);
        assert(w.r.failure.reason == first.failure.reason && w.r.failure.pc == first.failure.pc);
        if (first.result_count) assert(same(w.r.result,wrote[0]));
        cvm_class_destroy(w.classes[0]);
        w.classes[0] = NULL;
    }
    close_world(&w);
}

/* A call that makes MADE segments and writes one cell of each, at off. Then it
 * returns, or reads the cell in front, which nobody has written. Or off is for
 * its last builtin, and the first cell of each segment gets written. */
enum { MADE = 10, SMALL = 100, LARGE = 300 };
enum { RETURNS, READS, OVERFLOWS, CHECKS };

static Script made;

static void maker(Script *s, size_t ports, size_t extra, size_t off, int end)
{
    static const CvmBuiltin order[] = {CVM_PEDERSEN, CVM_RANGE128, CVM_BITWISE, CVM_EC_OP,
        CVM_POSEIDON, CVM_ARENA, CVM_RANGE96, CVM_ADD_MOD, CVM_MUL_MOD};
    CvmHint *hint;
    size_t i;
    memset(s,0,sizeof *s);
    entry(s,CVM_EXTERNAL,num(1));
    s->entries[0].count = ports;
    memcpy(s->entries[0].builtins,order,ports*sizeof *order);
    for (i = 0; i < extra; ++i) push(s,num(i));
    for (i = 0; i < MADE; ++i) {
        hint = s->hints+s->hint_count++;
        hint->pc = s->n;
        hint->kind = CVM_ALLOC;
        op(s,0x040780017fff7fffUL); op(s,1);        /* ap += 1 */
        push(s,num(7));
        /* [[ap-2]+off] = [ap-1] */
        op(s,0x400080007ffe7fffUL+((CvmWord)(end == CHECKS ? 0 : off) << 32));
    }
    if (end == READS) op(s,0x480080007ffe8000UL+((CvmWord)(off-1) << 32));
    if (end == CHECKS)                              /* [[fp-7]+off] = [ap-1] */
        op(s,0x400280007ff97fffUL+((CvmWord)off << 32));
    for (i = 0; i < ports; ++i) hand(s,0);
    leave(s,0,ARGS,0,0);
}

/* The code that the machine has is that of the class, up to the last word. */
static int see_code(void *world, const CvmWitness *seen)
{
    CvmValue x;
    CvmAddr a;
    (void)world;
    a.seg = 0;
    for (a.off = 0; a.off < made.n; ++a.off) {
        x = cvm_read(seen->memory,a);
        assert(x.kind == CVM_FELT && same(&x.as.f,made.code[a.off]));
    }
    /* The class adds a return, and the call where the prices are. */
    assert(cvm_size(seen->memory,0) == made.n+2);
    return CVM_HOST_OK;
}

/* A machine serves calls of many classes. None sees anything of the one before:
 * not its code, which is gone, nor its builtins, sizes, cells or counts. */
static void reuse(void)
{
    static const size_t ports[] = {0, 9, 0, 0, 5, 9, 9, 1, 6, 6, 0, 2, 8, 9, 8, 0};
    static Felt many[LARGE+1];
    World used, fresh;
    CvmLimits l;
    size_t cells, i, off, k;
    int large, way, end;
    memset(&l,0,sizeof l);
    l.segments = 32;
    for (large = 0; large < 2; ++large) for (way = 0; way < 4; ++way) {
        cells = l.cells = large ? LARGE : SMALL;
        l.builtin_cells = large ? SMALL : LARGE;
        l.flags = way == 2 ? CVM_WORKER_CHECKED : way == 3 ? CVM_WORKER_TRACE : 0;
        open_world(&used,&l);
        used.look = see_code;
        for (i = 0; i < 4*sizeof ports/sizeof *ports; ++i) {
            end = i%4 == CHECKS && !ports[i/4] ? RETURNS : (int)(i%4);
            off = end == OVERFLOWS ? cells : end == CHECKS ? l.builtin_cells-i/4%2 :
                cells-1-i%2;
            maker(&made,ports[i/4],i*5%7,off,end);     /* longer and shorter ones */
            place(&used,0,&made);
            used.call.flags = way == 1 ? CVM_COUNT_HOLES : 0;
            /* A call that cannot start leaves the machine alone. */
            used.call.args = many;
            used.call.count = cells+1;
            run(&used,0,num(1));
            assert(full(&used,"limits.cells") && !used.witnesses);
            used.call.args = used.pool;
            used.call.count = i%5;
            open_world(&fresh,&l);
            place(&fresh,0,&made);
            fresh.look = see_code;
            fresh.call.flags = used.call.flags;
            fresh.call.count = used.call.count;
            run(&used,0,num(1));
            run(&fresh,0,num(1));
            if (end == RETURNS) assert(is(&used,CVM_RETURNED,CVM_WHY_NOTHING));
            if (end == READS)
                assert(is(&used,CVM_ENDED,CVM_WHY_VM) && used.r.failure.error == CVM_MISSING);
            if (end == OVERFLOWS) assert(full(&used,"limits.cells"));
            /* One cell less may fit, but then the program returns wrong pointers. */
            if (end == CHECKS && off == l.builtin_cells)
                assert(full(&used,"limits.builtin_cells"));
            assert(used.r.status == fresh.r.status && used.r.gas_used == fresh.r.gas_used);
            assert(used.r.failure.reason == fresh.r.failure.reason &&
                   used.r.failure.error == fresh.r.failure.error &&
                   used.r.failure.pc == fresh.r.failure.pc &&
                   used.r.failure.field == fresh.r.failure.field);
            assert(used.r.total.steps == fresh.r.total.steps &&
                   used.r.total.holes == fresh.r.total.holes);
            for (k = 0; end == RETURNS && k <= CVM_MUL_MOD; ++k) assert(!used.r.total.builtins[k]);
            close_world(&fresh);
            cvm_class_destroy(used.classes[0]);
            used.classes[0] = NULL;
        }
        close_world(&used);
    }
}

/* The sums of a request with one call, after one with two. */
static void sums(void)
{
    static Script s;
    World w;
    const CvmResources *a, *b;
    size_t i;
    int steps;
    memset(&s,0,sizeof s);
    entry(&s,CVM_EXTERNAL,num(1));
    leave_traces(&s,1,7);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(2));
    leave_traces(&s,1,7);
    call(&s,"CallContract",1,1);
    leave(&s,0,ARGS,0,0);
    for (steps = 0; steps < 2; ++steps) {
        open_world(&w,NULL);
        place(&w,0,&s);
        w.metering[0] = steps ? CVM_BY_STEPS : CVM_BY_GAS;
        w.call.flags = CVM_COUNT_HOLES;
        a = &w.r.total;
        b = &w.r.by_steps;
        for (i = 2; i; --i) {
            assert(run(&w,0,num(i)) == CVM_RETURNED && w.r.calls == i);
            assert(a->syscalls[CVM_SYS_EMIT_EVENT].count == i);
            assert(a->syscalls[CVM_SYS_SEND_MESSAGE_TO_L1].items == i);
            assert(a->syscalls[CVM_SYS_CALL_CONTRACT].count == i-1);
            assert(a->steps && a->builtin_count == CVM_MUL_MOD+1 && a->syscall_count == CVM_SYS_COUNT);
            assert(b->builtin_count == a->builtin_count && b->syscall_count == a->syscall_count);
            assert(b->steps == (steps ? a->steps : 0) && b->holes == (steps ? a->holes : 0));
            assert(b->blakes == 0 && !b->builtins[CVM_PEDERSEN]);
            assert(b->syscalls[CVM_SYS_EMIT_EVENT].count == (steps ? i : 0));
            assert(b->syscalls[CVM_SYS_SEND_MESSAGE_TO_L1].items == (steps ? i : 0));
        }
        close_world(&w);
    }
}

/* One request writes more than a bitmap word of distinct slots. Reusing
 * the worker with the same seed must ask the host for every key again,
 * even with collisions and after every journal slot was used. */
static void table_reuse(void)
{
    enum { N = 80 };
    static Script s;
    World w;
    CvmLimits limits;
    size_t i, seed;
    memset(&limits,0,sizeof limits);
    limits.calls = 2;
    limits.accesses = N;
    open_world(&w,&limits);
    entry(&s,CVM_EXTERNAL,num(1));
    for (i = 0; i < N; ++i) {
        ask(&s,"StorageWrite");
        word(&s,0); word(&s,i+20); word(&s,i+1);
        answer(&s,5,0);
    }
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,num(2));
    for (i = 0; i < N; ++i) {
        ask(&s,"StorageRead");
        word(&s,0); word(&s,i+20);
        answer(&s,4,1);
    }
    leave(&s,0,ARGS,0,0);
    place(&w,0,&s);
    for (seed = 0; seed < 16; ++seed) {
        w.call.seed[0] = (unsigned char)seed;
        assert(run(&w,0,num(1)) == CVM_RETURNED && !w.asked[0]);
        assert(run(&w,0,num(2)) == CVM_RETURNED && w.asked[0] == N);
        assert(w.r.access_count == N);
        for (i = 0; i < N; ++i) assert(same(&w.r.accesses[i].value,num(0)));
    }
    close_world(&w);
}

static void operand_errors(void)
{
    static const struct {
        CvmWord instruction;
        const char *reason;
    } cases[] = {
        {0x480080007fff8000UL, "Memory addresses must be relocatable\n"},
        {0x4800800080008000UL, "op0 must be known in double dereference\n"},
        {0x481280017fff8000UL,
         "Couldn't compute operand op1. Unknown value for memory cell 1:8\n"},
        {0x4024800180018000UL,
         "Couldn't compute operand op0. Unknown value for memory cell 1:8\n"},
        {0x402480017fff7fffUL, "An ASSERT_EQ instruction failed: 3 != 7.\n"},
        {0x404480017fff7fffUL, "An ASSERT_EQ instruction failed: 3 != 12.\n"}
    };
    static Script s;
    World w;
    CvmLimits limits;
    size_t i, n, length;
    int way;
    memset(&limits,0,sizeof limits);
    for (way = 0; way < 2; ++way) {
        limits.flags = way ? CVM_WORKER_CHECKED : 0;
        open_world(&w,&limits);
        memset(&s,0,sizeof s);
        for (i = 0; i < sizeof cases/sizeof *cases; ++i) {
            entry(&s,CVM_EXTERNAL,num(i+1));
            push(&s,num(3));
            op(&s,cases[i].instruction);
            op(&s,4);
            leave(&s,0,ARGS,0,0);
        }
        place(&w,0,&s);
        for (i = 0; i < sizeof cases/sizeof *cases; ++i) {
            run(&w,0,num(i+1));
            assert(is(&w,CVM_ENDED,CVM_WHY_VM));
            length = revert_text(diagnostic,sizeof diagnostic,w.worker,&w.call,&w.r,1);
            n = strlen(cases[i].reason);
            if (length < n || strcmp(diagnostic+length-n,cases[i].reason))
                fprintf(stderr,"case %lu: %s\n",i,diagnostic);
            assert(length >= n && !strcmp(diagnostic+length-n,cases[i].reason));
        }
        close_world(&w);
    }
}

/* The caller reads the detail of a failure itself, without revert_text. */
static void fault_details(void)
{
    static const struct { CvmFaultKind kind; int before; CvmWord word, immediate; } cases[] = {
        {CVM_FAULT_ASSERT, 0, 0x402480017fff7fffUL, 4},     /* [ap-1] = [ap-1]+4 */
        {CVM_FAULT_NOT_PTR, 0, 0x480080007fff8000UL, 0},    /* [[ap-1]], a felt */
        {CVM_FAULT_DEREF, 0, 0x4800800080008000UL, 0},      /* [[ap]], empty */
        {CVM_FAULT_IMMEDIATE, 0, 0x480680007fff8000UL, 0},  /* not the next word */
        {CVM_FAULT_MUL, 0, 0x48527fff7ffe8000UL, 0},        /* a pointer times 3 */
        {CVM_FAULT_JUMP, 0, 0x010b7ffe7fff7fffUL, 0},       /* jmp rel, a pointer */
        {CVM_FAULT_DST, 0, 0x020680017fff8005UL, 2},        /* jump if [ap+5], empty */
        {CVM_FAULT_OP0, 0, 0x4024800180018000UL, 4},
        {CVM_FAULT_OP1, 0, 0x481280017fff8000UL, 0},
        {CVM_FAULT_RETURN_PC, 1, 0x1104800180018000UL, 2}   /* [ap+1] has a value */
    };
    static Script s;
    const CvmFault *fault;
    Felt wide = {{0,1,0,0}};
    CvmLimits limits;
    World w;
    size_t i, n;
    int way;
    n = sizeof cases/sizeof *cases;
    memset(&limits,0,sizeof limits);
    assert(!cvm_worker_fault(NULL));
    for (way = 0; way < 2; ++way) {
        limits.flags = way ? CVM_WORKER_CHECKED : 0;
        open_world(&w,&limits);
        assert(!cvm_worker_fault(w.worker));
        memset(&s,0,sizeof s);
        for (i = 0; i < n; ++i) {
            entry(&s,CVM_EXTERNAL,num(i+1));
            op(&s,0x1104800180018000UL); op(&s,2);          /* a frame of its own */
            push(&s,num(3));
            if (cases[i].before) {
                op(&s,0x400680017fff8001UL); op(&s,7);
            }
            op(&s,cases[i].word);
            op(&s,cases[i].immediate);
            leave(&s,0,ARGS,0,0);
        }
        entry(&s,CVM_EXTERNAL,num(n+1));
        put(&s,text("StorageRead"));
        put(&s,wide); word(&s,0); word(&s,1);
        answer(&s,4,1);
        leave(&s,0,ARGS,0,0);
        entry(&s,CVM_EXTERNAL,num(n+2));
        deploy(&s,101,201,0,2);
        leave(&s,0,ARGS,0,0);
        entry(&s,CVM_EXTERNAL,num(n+3));
        leave(&s,0,ARGS,0,0);
        entry(&s,CVM_EXTERNAL,num(n+4));        /* a call, then again: its pc fits, fp does not */
        op(&s,0x1104800180018000UL); op(&s,7);
        op(&s,0x40127fff7fff8001UL);            /* [ap+1] = [ap-1] */
        op(&s,0x400680017fff8000UL); op(&s,7);
        op(&s,0x010780017fff7fffUL);            /* jmp rel -5 */
        s.code[s.n++] = hex("0x800000000000010fffffffffffffffffffffffffffffffffffffffffffffffc");
        leave(&s,0,ARGS,0,0);
        s.code[s.entries[n+3].pc+7] = num(0x208b7fff7fff7ffeUL);
        place(&w,0,&s);
        run(&w,0,num(n+4));
        assert(is(&w,CVM_ENDED,CVM_WHY_VM));
        fault = cvm_worker_fault(w.worker);
        assert(fault && fault->kind == CVM_FAULT_RETURN_FP && fault->segment[0] == -1 &&
               same(fault->value,num(7)) && fault->segment[1] == 1);
        for (i = 0; i < n; ++i) {
            run(&w,0,num(i+1));
            assert(is(&w,CVM_ENDED,CVM_WHY_VM));
            fault = cvm_worker_fault(w.worker);
            assert(fault && fault->kind == cases[i].kind);
            if (fault->kind == CVM_FAULT_ASSERT)
                assert(fault->segment[0] == -1 && fault->segment[1] == -1 &&
                       same(fault->value,num(3)) && same(fault->value+1,num(7)));
            if (fault->kind == CVM_FAULT_MUL)
                assert(fault->segment[0] == 1 && fault->segment[1] == -1);
            if (fault->kind == CVM_FAULT_RETURN_PC)
                assert(fault->segment[0] == -1 && same(fault->value,num(7)) && !fault->segment[1] &&
                       same(fault->value+1,num(w.r.failure.pc+2)));
        }
        for (i = 0; i < 2; ++i) {
            run(&w,0,num(n+1+i));
            assert(is(&w,CVM_ENDED,CVM_WHY_ARGUMENT));
            fault = cvm_worker_fault(w.worker);
            assert(fault && fault->kind == (i ? CVM_FAULT_DEPLOY : CVM_FAULT_GAS));
        }
        assert(run(&w,0,num(n+3)) == CVM_RETURNED && !cvm_worker_fault(w.worker));
        close_world(&w);
    }
}

int main(void)
{
    table_reuse();
    caught();
    chains();
    library();
    meta_tree();
    refused();
    builtin_refuses();
    deploy_address();
    deploys();
    class_changes();
    frames();
    operand_errors();
    fault_details();
    steps_metered();
    hosts();
    sealed();
    limits();
    around_a_nested_call();
    after_a_caught_panic();
    reuse();
    sums();
    puts("nested calls, undo, deployment, open functions, metering, host answers, limits and reuse");
    return 0;
}
