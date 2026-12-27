/* Reuse the serial/parallel suite's complete ordered output encoding.
 * These counters are only linked into the Linux diagnostic. */
#define main bf_fixture_main
#include "../test_parallel.c"
#undef main
#define BF_WORK_FIXTURE
#include "work.c"

typedef struct { atomic_ulong calls, ns; } Span;
static Span history, fee, admission, conflict, publication, closing, hydration, changes, aliases;
static _Thread_local int exporting;

static void charge(Span *span, unsigned long start)
{
    unsigned long ns = now(CLOCK_THREAD_CPUTIME_ID)-start;
    atomic_fetch_add_explicit(&span->ns,ns,memory_order_relaxed);
    atomic_fetch_add_explicit(&span->calls,1,memory_order_relaxed);
}

#define SPAN(type,name,metric,params,arguments) \
    type __real_##name params; \
    type __wrap_##name params \
    { \
        unsigned long begin = now(CLOCK_THREAD_CPUTIME_ID); \
        type answer = __real_##name arguments; \
        charge(&metric,begin); \
        return answer; \
    }

SPAN(int,bf_state_preprocess,history,
     (BfState *s, unsigned long height, const Felt *old),(s,height,old))
SPAN(BfFeeStatus,bf_fee_compute_at,fee,
     (const BfSchedule *v, const BfFeeSpec *f, const BfUsage *u, BfBill *bill),(v,f,u,bill))
SPAN(BfStatus,bf_bouncer_try,admission,
     (BfBouncer *b, BfState *s, size_t d, const BfSchedule *v, const BfReceipt *r,
      int blob, BfResolve fn, void *ctx),(b,s,d,v,r,blob,fn,ctx))
SPAN(BfTurn,bf_overlay_conflict,conflict,
     (const BfState *s, const BfState *local, size_t n, unsigned long *tag),(s,local,n,tag))
SPAN(int,bf_overlay_publish,publication,(BfState *s, const BfState *local),(s,local))
SPAN(int,bf_state_os_reads,hydration,(BfState *s, BfVisit fn, void *ctx),(s,fn,ctx))
SPAN(int,bf_state_compressed_diff,aliases,(BfState *s, BfVisit fn, void *ctx),(s,fn,ctx))

/* Admission also visits the journal. Attribute only the final ordinary
 * export to changes, not those nested visits. */
int __real_bf_bouncer_finalize(BfBouncer *, BfState *);
int __wrap_bf_bouncer_finalize(BfBouncer *b, BfState *s)
{
    unsigned long begin = now(CLOCK_THREAD_CPUTIME_ID);
    int ok = __real_bf_bouncer_finalize(b,s);
    charge(&closing,begin);
    exporting = ok;
    return ok;
}

int __real_bf_state_diff(BfState *, size_t, BfVisit, void *);
int __wrap_bf_state_diff(BfState *s, size_t depth, BfVisit fn, void *ctx)
{
    if (!exporting) return __real_bf_state_diff(s,depth,fn,ctx);
    exporting = 0;
    unsigned long begin = now(CLOCK_THREAD_CPUTIME_ID);
    int ok = __real_bf_state_diff(s,depth,fn,ctx);
    charge(&changes,begin);
    return ok;
}

static void emit(FILE *stream, const char *key, Span *s)
{
    fprintf(stream,",\"%s\":{\"calls\":%lu,\"cpu_ns\":%lu}",key,
            atomic_load(&s->calls),atomic_load(&s->ns));
}

int main(int argc, char **argv)
{
    enum { N = 96, RUNS = 4 };
    World world;
    BfInput inputs[N];
    Args args[N];
    BfSummary summaries[RUNS], reference;
    BfParallelStats stats;
    Trace traces[RUNS] = {{0}}, serial = {0};
    FILE *stream;
    char *record = NULL;
    size_t i, width, bytes = 0;
    unsigned long fallback = 0, release_ns;
    unsigned long begin, setup_ns, prepare_ns, cold, warm, cleanup_ns, retries = 0;
    int mode;

    CHECK(argc == 3);
    if (!strcmp(argv[1],"heavy")) mode = HEAVY;
    else if (!strcmp(argv[1],"independent")) mode = INDEPENDENT;
    else if (!strcmp(argv[1],"shared")) mode = SHARED;
    else { CHECK(!strcmp(argv[1],"single")); mode = SINGLE; }
    CHECK(!strcmp(argv[2],"1") || !strcmp(argv[2],"4"));
    width = (size_t)atoi(argv[2]);

    begin = now_ns();
    setup(&world);
    world.session = bf_session_create(world.engine);
    CHECK(world.session);
    setup_ns = now_ns()-begin;
    begin = now_ns();
    prepare(&world,inputs,args,N,mode);
    prepare_ns = now_ns()-begin;
    cold = warm = 0;
    for (i = 0; i < RUNS; ++i) {
        world.trace = &traces[i];
        exporting = 0;
        begin = now_ns();
        BfStatus status = bf_session_run_capture(world.session,&world.host,&world.block,
            &world.old_hash,&world.config,inputs,N,width,&stats,revert,NULL,&summaries[i]);
        unsigned long elapsed = now_ns()-begin;
        if (!i) cold = elapsed;
        else warm += elapsed;
        CHECK(status == BF_INCLUDED && summaries[i].index == N);
        CHECK(stats.workers == (mode == SINGLE ? 1 : width));
        retries += stats.retries;
    }
    begin = now_ns();
    bf_session_destroy(world.session);
    world.session = NULL;
    cleanup_ns = now_ns()-begin;
    CHECK(blocks == RUNS && history.calls == RUNS && closing.calls == RUNS);
    CHECK(hydration.calls == RUNS && changes.calls == RUNS && aliases.calls == RUNS);
    CHECK(matching >= N*RUNS && admission.calls == N*RUNS && fee.calls >= N*RUNS);
    CHECK(transfer.calls == N*RUNS && validation.calls >= N*RUNS && execution.calls >= N*RUNS);

    if (stats.workers == 1) CHECK(!conflict.calls && !publication.calls && !retries);
    else {
        CHECK(publication.calls && publication.calls == conflict.calls &&
              publication.calls <= N*RUNS);
        fallback = N*RUNS-publication.calls;
        if (mode != SHARED) CHECK(!fallback && !retries);
    }

    /* Freeze the counters before the serial reference uses the same
     * wrapped functions. Publish only after every comparison succeeds. */
    stream = open_memstream(&record,&bytes);
    CHECK(stream);
    emit(stream,"history",&history);
    emit(stream,"fee_compute",&fee);
    emit(stream,"admission",&admission);
    emit(stream,"conflict",&conflict);
    emit(stream,"publish",&publication);
    emit(stream,"finalize",&closing);
    emit(stream,"os_reads",&hydration);
    emit(stream,"diff",&changes);
    emit(stream,"compressed",&aliases);
    fputs("}\n",stream);
    write_work(stream);
    CHECK(!ferror(stream) && !fclose(stream) && record && bytes);

    CHECK(run(&world,inputs,N,0,&serial,NULL,&reference) == BF_INCLUDED);
    CHECK(serial.receipts == N && serial.reverted == N/5 && serial.paid == serial.fees);
    CHECK(serial.diagnostics == serial.reverted && serial.paid && serial.exports);
    for (i = 0; i < RUNS; ++i) {
        CHECK(!memcmp(&reference,&summaries[i],sizeof reference));
        CHECK(traces[i].diagnostics == serial.diagnostics && traces[i].exports == serial.exports);
        CHECK(traces[i].len == serial.len && serial.len);
        CHECK(!memcmp(traces[i].bytes,serial.bytes,serial.len));
        free(traces[i].bytes);
    }
    free(serial.bytes);
    begin = now_ns();
    cvm_class_destroy(world.play);
    cvm_class_destroy(world.account);
    cvm_engine_destroy(world.engine);
    release_ns = now_ns()-begin;
    fprintf(stderr,"{\"profile\":\"%s\",\"requested\":%lu,\"workers\":%lu,"
            "\"tx_per_block\":%d,\"rounds\":%d,\"retries\":%lu,\"setup_ns\":%lu,"
            "\"prepare_ns\":%lu,\"first_ns\":%lu,\"warm_sum_ns\":%lu,\"teardown_ns\":%lu,"
            "\"release_ns\":%lu,\"serial_fallback_txs\":%lu",
            argv[1],(unsigned long)width,(unsigned long)stats.workers,N,RUNS,retries,
            setup_ns,prepare_ns,cold,warm,cleanup_ns,release_ns,fallback);
    CHECK(fwrite(record,1,bytes,stderr) == bytes);
    free(record);
    return 0;
}
