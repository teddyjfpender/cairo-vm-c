/* Exercise changing worker layouts between short calls. Alternate success,
 * pre-execution limit and reuse, including after releasing the old class. */
#include "contract.h"

#ifdef NDEBUG
#error "worker reuse checks require assertions"
#endif

static Script script;
static size_t code_words;

static int observe(void *context, const CvmWitness *seen)
{
    const World *w;
    CvmValue x;
    const CvmAddr start = {0,0};

    w = context;
    x = cvm_read(seen->memory,start);
    assert(x.kind == CVM_FELT && same(&x.as.f,script.code[0]));
    assert(cvm_size(seen->memory,0) == code_words + 1);
    assert(seen->error == CVM_OK && seen->steps);
    assert(cvm_size(seen->memory,4+(long)script.entries[0].count) == w->call.count);
    return CVM_HOST_OK;
}

static void loop(size_t plain, size_t builtin, CvmWord flags)
{
    static const CvmBuiltin order[] = {
        CVM_PEDERSEN,CVM_RANGE128,CVM_BITWISE,CVM_EC_OP,CVM_POSEIDON,CVM_ARENA
    };
    static const size_t shapes[] = {0,6,6,1,0,4,2,2,5,3,0};
    static Felt input[514];
    World w;
    CvmLimits limits;
    size_t i,j,n;

    memset(&limits,0,sizeof limits);
    limits.flags = flags;
    limits.cells = plain;
    limits.builtin_cells = builtin;
    open_world(&w,&limits);
    w.look = observe;
    w.call.args = input;
    w.call.flags = CVM_COUNT_HOLES;
    for (i = 0; i < sizeof shapes/sizeof *shapes; ++i) {
        n = shapes[i];
        memset(&script,0,sizeof script);
        entry(&script,CVM_EXTERNAL,num(1));
        script.entries[0].count = n;
        memcpy(script.entries[0].builtins,order,n*sizeof order[0]);
        for (j = 0; j < i; ++j) push(&script,num(i+j));
        for (j = 0; j < n; ++j) hand(&script,0);
        leave(&script,0,ARGS,0,1);
        code_words = script.n+1;
        place(&w,0,&script);
        input[0] = num(i);
        for (j = 0; j < 4; ++j) {
            w.call.count = j%2 == 0 ? plain+1 : j == 1 ? 1 : plain;
            if (!(j%2)) {
                assert(run(&w,0,num(1)) == CVM_UNSUPPORTED);
                assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_LIMIT));
                /* Oversized calldata fails before binding a class. No
                 * witness may inspect an earlier, destroyed program. */
                assert(!w.witnesses);
                assert(w.r.failure.field && !strcmp(w.r.failure.field,"limits.cells"));
            } else {
                assert(run(&w,0,num(1)) == CVM_RETURNED);
                assert(w.r.result_count == 1 && same(w.r.result,num(i)));
                assert(w.witnesses == 1);
            }
        }
        cvm_class_destroy(w.classes[0]);
        w.classes[0] = NULL;
    }
    close_world(&w);
}

int main(void)
{
    int f;
    for (f = 0; f < 4; ++f) {
        loop(64,513,(CvmWord)f);
        loop(513,64,(CvmWord)f);
        loop(256,256,(CvmWord)f);
    }
    puts("528 worker calls, including 264 refusals and 132 class lifetimes passed");
    return 0;
}
