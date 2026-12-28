#include "output.h"
#include "access.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

enum { BUFFER = 65536 };
struct SnosOutput {
    SnosFormat format;
    SnosOutputSink sink;
    void *ctx;
    ZSTD_CCtx *z;
    unsigned char json[BUFFER], compressed[BUFFER];
    size_t used;
    int failed;
    SnosOutputStats stats;
};

void snos_output_free(SnosOutput *o) {
    if (!o) return;
    ZSTD_freeCCtx(o->z);
    free(o);
}

SnosOutput *snos_output_new(SnosFormat format, SnosOutputSink sink, void *ctx) {
    if (!sink || (unsigned)format > SNOS_WITNESS_ZSTD) return NULL;
    SnosOutput *o = calloc(1,sizeof *o);
    if (!o) return NULL;
    o->format = format;
    o->sink = sink;
    o->ctx = ctx;
    if (format == SNOS_WITNESS_ZSTD) {
        o->z = ZSTD_createCCtx();
        if (!o->z || ZSTD_isError(ZSTD_CCtx_setParameter(o->z,ZSTD_c_compressionLevel,1)) ||
            ZSTD_isError(ZSTD_CCtx_setParameter(o->z,ZSTD_c_checksumFlag,1))) {
            snos_output_free(o);
            return NULL;
        }
    }
    return o;
}

static void send_bytes(SnosOutput *o, const unsigned char *data, size_t size) {
    if (!size) return;
    if (o->sink(o->ctx,data,size) != 1) o->failed = 1;
    else o->stats.written_bytes += size;
}

static void flush(SnosOutput *o, int end) {
    if (o->failed) return;
    size_t size = o->used;
    o->stats.json_bytes += size;
    o->used = 0;
    if (!o->z) { send_bytes(o,o->json,size); return; }
    ZSTD_inBuffer in = {o->json,size,0};
    size_t left;
    do {
        ZSTD_outBuffer out = {o->compressed,BUFFER,0};
        size_t pos = in.pos;
        left = ZSTD_compressStream2(o->z,&out,&in,end ? ZSTD_e_end : ZSTD_e_continue);
        if (ZSTD_isError(left) || (in.pos == pos && !out.pos && (in.pos < size || (end && left)))) {
            o->failed = 1;
            return;
        }
        send_bytes(o,o->compressed,out.pos);
    } while (!o->failed && (in.pos < size || (end && left)));
}

static void append(SnosOutput *o, const char *s, size_t size) {
    if (o->failed) return;
    if (size > BUFFER) { o->failed = 1; return; }
    if (size > BUFFER-o->used) flush(o,0);
    if (!o->failed) {
        memcpy(o->json+o->used,s,size);
        o->used += size;
    }
}

#define LITERAL(o,s) append((o),(s),sizeof(s)-1)
static void character(SnosOutput *o, char ch) {
    if (o->used == BUFFER) flush(o,0);
    if (!o->failed) o->json[o->used++] = (unsigned char)ch;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf,2,3)))
#endif
static void format(SnosOutput *o, const char *fmt, ...) {
    if (o->failed) return;
    char buf[384];
    va_list ap;
    va_start(ap,fmt);
    int n = vsnprintf(buf,sizeof buf,fmt,ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof buf) o->failed = 1;
    else append(o,buf,(size_t)n);
}

static void word(SnosOutput *o, Felt f) {
    if (BUFFER-o->used < FELT_HEX_SIZE+2) flush(o,0);
    if (o->failed) return;
    o->json[o->used++] = '"';
    char *hex = (char *)o->json+o->used;
    felt_hex(hex,&f);
    o->used += strlen(hex);
    o->json[o->used++] = '"';
}

static void words(SnosOutput *o, const Felt *a, size_t n) {
    character(o,'[');
    for (size_t i = 0; i < n && !o->failed; ++i) {
        if (i) character(o,',');
        word(o,a[i]);
    }
    character(o,']');
}

static void transaction(SnosOutput *o, const BfReceipt *r, const BfWitness *w) {
    LITERAL(o,"{\"hash\":"); word(o,r->hash);
    LITERAL(o,",\"fee\":"); word(o,r->bill.fee);
    format(o,",\"reverted\":%s,\"steps\":%zu,\"syscalls\":%zu,\"calls\":[",
           r->status == BF_REVERTED ? "true" : "false",r->steps,r->syscalls);
    for (size_t i = 0; i < r->ncalls; ++i) {
        const BfCall *v = r->calls+i;
        format(o,"%s{\"parent\":",i ? "," : "");
        if (v->parent == BF_ROOT) LITERAL(o,"null"); else format(o,"%zu",v->parent);
        format(o,",\"phase\":%d,\"kind\":%lu,\"gas\":\"%lu\",\"gas_left\":\"%lu\","
               "\"failed\":%d,\"delegate\":%d,\"sierra\":%d,\"steps\":%zu,\"caller\":",
               v->phase,v->kind,v->gas,v->gas_left,v->failed,v->delegate,v->sierra,v->steps);
        word(o,v->caller);
        LITERAL(o,",\"contract\":"); word(o,v->contract);
        LITERAL(o,",\"selector\":"); word(o,v->selector);
        LITERAL(o,",\"class_hash\":"); word(o,v->class_hash);
        LITERAL(o,",\"calldata\":"); words(o,w->calldata[i].args,w->calldata[i].count);
        LITERAL(o,",\"result\":"); words(o,v->result,v->count);
        character(o,'}');
    }
    LITERAL(o,"],\"accesses\":[");
    for (size_t i = 0; i < w->naccesses; ++i) {
        const CvmAccess *v = w->accesses+i;
        format(o,"%s{\"call\":%zu,\"kind\":%lu,\"undone\":%d,\"apply\":%d,\"contract\":",
               i ? "," : "",v->call,v->kind,v->undone,v->apply);
        word(o,v->contract);
        LITERAL(o,",\"key\":"); word(o,v->key);
        LITERAL(o,",\"value\":"); word(o,v->value);
        character(o,'}');
    }
    LITERAL(o,"],\"events\":[");
    for (size_t i = 0; i < r->nevents; ++i) {
        const BfEvent *e = r->events+i;
        format(o,"%s{\"call\":%zu,\"contract\":",i ? "," : "",e->call);
        word(o,e->contract);
        LITERAL(o,",\"keys\":"); words(o,e->keys,e->nkeys);
        LITERAL(o,",\"data\":"); words(o,e->data,e->ndata);
        character(o,'}');
    }
    LITERAL(o,"],\"messages\":[");
    for (size_t i = 0; i < r->nmessages; ++i) {
        const BfMessage *m = r->messages+i;
        format(o,"%s{\"call\":%zu,\"from\":",i ? "," : "",m->call); word(o,m->from);
        LITERAL(o,",\"to\":"); word(o,m->to);
        LITERAL(o,",\"payload\":"); words(o,m->payload,m->count);
        character(o,'}');
    }
    LITERAL(o,"]}");
}

static void prefetch(SnosOutput *o, const SnosAccessPlan *p) {
    LITERAL(o,",\"plan\":{\"classes\":");
    words(o,p->classes,p->nclasses);
    LITERAL(o,",\"accounts\":[");
    for (size_t i = 0; i < p->count; ++i) {
        const SnosAccess *a = p->accounts+i;
        if (i) character(o,',');
        character(o,'[');
        word(o,a->address);
        character(o,',');
        words(o,a->keys,a->count);
        character(o,',');
        words(o,a->deletions,a->ndeleted);
        character(o,']');
    }
    LITERAL(o,"]}");
}

const char *snos_output_write(SnosOutput *o, const SnosPending *p, SnosOutputStats *stats) {
    if (stats) *stats = (SnosOutputStats){0};
    if (!o || !p || !p->input.count || p->input.count != p->job.capture.count ||
        !p->job.decoded.request.block || p->input.height != p->job.decoded.request.block->number)
        return "invalid capture for output";
    o->used = 0;
    o->failed = 0;
    o->stats = (SnosOutputStats){0};
    if (o->z && ZSTD_isError(ZSTD_CCtx_reset(o->z,ZSTD_reset_session_only)))
        return "cannot reset witness encoder";
    int plan = o->format == SNOS_PLAN_JSON, details = o->format >= SNOS_WITNESS_JSON;
    const SnosCapture *c = &p->job.capture;
    size_t calls = 0, accesses = 0;
    if (!c->witnesses || !c->transactions) return "missing captured witness";
    for (size_t i = 0; i < c->count; ++i) {
        if (c->witnesses[i].ncalls != c->transactions[i].receipt.ncalls) return "witness call count mismatch";
        calls += c->witnesses[i].ncalls;
        accesses += c->witnesses[i].naccesses;
    }
    SnosAccessPlan *keys = NULL;
    if (plan && snos_access_plan(c,&keys)) return "cannot derive plan";
    format(o,"{\"format\":\"snos-capture-v1\",\"height\":%u,\"block_hash\":",p->input.height);
    word(o,p->input.block_hash);
    LITERAL(o,",\"parent_hash\":"); word(o,p->input.parent_hash);
    LITERAL(o,",\"old_root\":"); word(o,p->input.old_root);
    LITERAL(o,",\"new_root\":"); word(o,p->input.new_root);
    format(o,",\"transactions\":%zu,\"calls\":%zu,\"accesses\":%zu,\"reads\":%zu,\"writes\":%zu",
           c->count,calls,accesses,c->nos,c->nwrites);
    if (keys) { prefetch(o,keys); snos_access_free(keys); }
    if (details) {
        LITERAL(o,",\"receipts\":[");
        for (size_t i = 0; i < c->count; ++i) {
            if (i) character(o,',');
            transaction(o,&c->transactions[i].receipt,c->witnesses+i);
        }
        LITERAL(o,"],\"os_reads\":[");
        for (size_t i = 0; i < c->nos && !o->failed; ++i) {
            const SnosRead *r = c->os_reads+i;
            format(o,"%s{\"space\":%d,\"address\":",i ? "," : "",r->space);
            word(o,r->address);
            LITERAL(o,",\"key\":"); word(o,r->key);
            LITERAL(o,",\"value\":"); word(o,r->value);
            character(o,'}');
        }
        LITERAL(o,"],\"journal\":[");
        for (size_t i = 0; i < c->nwrites && !o->failed; ++i) {
            const SnosWrite *w = c->writes+i;
            format(o,"%s{\"space\":%d,\"address\":",i ? "," : "",w->space);
            word(o,w->address);
            LITERAL(o,",\"key\":"); word(o,w->key);
            LITERAL(o,",\"before\":"); word(o,w->before);
            LITERAL(o,",\"after\":"); word(o,w->after);
            LITERAL(o,",\"compressed_address\":"); word(o,w->compressed_address);
            LITERAL(o,",\"compressed_key\":"); word(o,w->compressed_key);
            character(o,'}');
        }
        character(o,']');
    }
    LITERAL(o,",\"verified\":true,\"pie\":false}\n");
    flush(o,1);
    if (o->failed) return "cannot write capture";
    if (stats) *stats = o->stats;
    return NULL;
}
