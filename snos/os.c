#define _POSIX_C_SOURCE 200809L
#include "os.h"
#include "contract_internal.h"
#include "runner.h"
#include "cell.h"
#include "pack.h"
#include "publish_internal.h"
#include <errno.h>
#include "../src/internal.h"
#include <minizip/zip.h>
#include <isa-l/igzip_lib.h>
#include <isa-l/crc.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <unistd.h>
#include <sys/stat.h>

enum { BUILTINS = 11, FIRST_EXTRA = 15, WINDOW = 1024, LIMIT = 32000000 };
static const CvmBuiltin kinds[BUILTINS] = {
    CVM_OUTPUT, CVM_PEDERSEN, CVM_RANGE128, CVM_ECDSA, CVM_BITWISE, CVM_EC_OP,
    CVM_KECCAK, CVM_POSEIDON, CVM_RANGE96, CVM_ADD_MOD, CVM_MUL_MOD
};
static const char *const names[BUILTINS] = {
    "output", "pedersen", "range_check", "ecdsa", "bitwise", "ec_op",
    "keccak", "poseidon", "range_check96", "add_mod", "mul_mod"
};
static const size_t widths[BUILTINS] = {1,3,1,2,5,7,16,6,1,7,7};
typedef struct { size_t base, touched, size; } Extent;
struct SnosRun {
    const CvmProgram *program;
    CvmProgram *owned;
    Cvm *vm;
    CvmPedersenTable *table;
    SnosStats stats;
    CvmRunner layout;
    size_t entry, page;
    unsigned char *seen;
    int writable, indexing, contract;
    uint16_t *spans;
    Extent seg[];
};

void snos_free(SnosRun *r) {
    if (!r) return;
    cvm_free(r->vm);
    cvm_pedersen_table_free(r->table);
    cvm_program_free(r->owned);
    free(r->seen);
    free(r->spans);
    free(r);
}

enum { HOOK = 1 << 15 };
CvmError snos_index_hints(SnosRun *r, const uint32_t *bounds, size_t words) {
    if (!r || !r->indexing || !bounds || r->spans || words != r->program->count || *bounds)
        return CVM_OPERAND;
    uint16_t *spans = malloc(words*sizeof *spans);
    if (!spans) return CVM_LIMIT;
    /* A span executes the current word and subsequent fallthroughs up to
     * but excluding the next hook. A control transfer, invalid instruction
     * or exit from the image ends the span. Immediate data is never visited
     * on fallthrough, but can still be targeted by a dynamic jump. */
    for (size_t i = words; i--;) {
        if (bounds[i] > bounds[i+1]) { free(spans); return CVM_OPERAND; }
        const Plan *p = r->program->plan+i;
        size_t n = 1;
        if (p->valid && !p->insn.pc) {
            size_t next = i+1+(p->insn.source == 1);
            if (next < words && !(spans[next] & HOOK))
                n = spans[next] < WINDOW ? 1+spans[next] : WINDOW;
        }
        spans[i] = n | (bounds[i] != bounds[i+1] ? HOOK : 0);
    }
    r->spans = spans;
    return CVM_OK;
}

CvmValue snos_read(const SnosRun *r, CvmAddr a) {
    if (!r) return (CvmValue){0};
    return cvm_read(r->vm, a);
}

CvmError snos_assign(SnosRun *r, CvmAddr a, CvmValue x) {
    if (!r || !r->writable || (size_t)a.seg >= r->vm->count || !a.seg ||
        (a.seg == 1 && a.off < 13) || a.seg == 2 || a.seg == 13 || a.seg == 14 ||
        (a.seg == 15 && a.off < 4))
        return CVM_ADDRESS;
    if (x.kind == CVM_PTR && ((size_t)x.as.p.seg >= r->vm->count ||
        x.as.p.off > r->vm->segments[x.as.p.seg].cap)) return CVM_ADDRESS;
    return cvm_write_ref(r->vm, a, &x);
}

CvmError snos_contract_mode(SnosRun *r, int active) {
    if (!r || !r->writable || r->contract == active || r->vm->r.pc.seg)
        return CVM_HINT;
    r->contract = active;
    return CVM_OK;
}

/* Class hints were validated at compilation. Use a register view with
 * a class-relative PC for the VM's typed operand resolver. Only stateless
 * hints may use this view. Writes go to the original write-once segments. */
CvmError snos_contract_hint(SnosRun *r, const CvmHint *h, CvmHost *host) {
    if (!r || !r->writable || !r->contract || !h || !host ||
        r->vm->r.pc.seg < 16 || r->vm->r.pc.off != h->pc) return CVM_HINT;
    switch (h->kind) {
    case CVM_ALLOC: case CVM_LT: case CVM_LE: case CVM_LE_ADDR:
    case CVM_SPLIT: case CVM_DIVMOD: case CVM_WIDE: case CVM_DIV256:
    case CVM_DIV512: case CVM_SQRT: case CVM_SQRT256: case CVM_FIELD_SQRT:
    case CVM_U256_INV: case CVM_SYSCALL: break;
    default: return CVM_HINT;
    }
    Cvm view = *r->vm;
    view.r.pc.seg = 0;
    return cvm_hint_run(&view,h,host);
}

static CvmError access_cell(SnosRun *r, CvmAddr a) {
    if (!a.seg || (a.seg >= 3 && a.seg <= 12) || a.seg == 15) return CVM_OK;
    if ((size_t)a.seg >= r->vm->count || a.off >= r->vm->segments[a.seg].cap)
        return CVM_ADDRESS;
    Extent *s = r->seg + a.seg;
    size_t index = s->base + a.off;
    unsigned char *b = r->seen + index/8, mask = 1u << (index%8);
    if (!(*b & mask)) {
        *b |= mask;
        ++s->touched;
    }
    return CVM_OK;
}

/* Count distinct accesses in a bounded trace window, while operands are
 * still in VM memory. Write-once values do not change across the window. */
static CvmError observe(SnosRun *r, CvmRegs before) {
    CvmInsn d;
    CvmAddr a[3];
    if (before.pc.seg == 0 && before.pc.off < r->program->count) {
        const Plan *plan = r->program->plan + before.pc.off;
        if (!plan->valid) return CVM_INSTRUCTION;
        d = plan->insn;
    } else {
        CvmValue code = cvm_read(r->vm, before.pc);
        if (code.kind != CVM_FELT || !cvm_decode(&d, code.as.f.limb[0], code.as.f.limb[1]))
            return CVM_INSTRUCTION;
    }
    /* The successful CPU step already checked these two stack offsets.
     * On a fallthrough or jump in the immutable program we need no PC
     * mark. Indirect, extended and out-of-image operands retain the full
     * address resolver. Unsigned offsets model the checked signed sums. */
#ifndef SNOS_REFERENCE_OBSERVER
    if (!before.pc.seg && !d.ext && d.source) {
        size_t op = (d.op0_fp ? before.fp : before.ap) + (size_t)d.op0;
        size_t dst = (d.dst_fp ? before.fp : before.ap) + (size_t)d.dst;
        TRY(access_cell(r,(CvmAddr){1,op}));
        TRY(access_cell(r,(CvmAddr){1,dst}));
        if (d.source == 1) return CVM_OK;
        size_t rhs = (d.source == 2 ? before.fp : before.ap) + (size_t)d.op1;
        return access_cell(r,(CvmAddr){1,rhs});
    }
#endif
    TRY(cvm_operands_at(r->vm, &before, &d, a));
    TRY(access_cell(r, before.pc));
    for (int i = 0; i < 3; ++i) TRY(access_cell(r, a[i]));
    if (d.ext == 1 || d.ext == 2) {
        CvmValue x = cvm_read(r->vm,(CvmAddr){1,before.ap});
        if (x.kind != CVM_PTR || x.as.p.off > ULONG_MAX-7) return CVM_ADDRESS;
        for (int i = 0; i < 8; ++i)
            TRY(access_cell(r,(CvmAddr){x.as.p.seg,x.as.p.off+i}));
    }
    return CVM_OK;
}

static CvmError execute(SnosRun *r, const SnosPlan *p, const SnosHints *h) {
    CvmConfig cfg = {"all_cairo", kinds, BUILTINS, 0, 1, 0, p->main_pc, 0};
    TRY(cvm_prepare_runner(&r->layout, &cfg));
    if (r->layout.zero != 15 || r->layout.target.seg != 14) return CVM_BUILTIN;
    for (size_t i = 0; i < p->segments; ++i) {
        r->seg[i].base = r->stats.reserved_cells;
        r->stats.reserved_cells += p->capacity[i];
    }
    r->entry = p->main_pc;
    if (!p->compiled) r->owned = cvm_program(p->code, p->words);
    r->program = p->compiled ? p->compiled : r->owned;
    if (!r->program || r->program->count != p->words) return CVM_OPERAND;
    r->vm = cvm_new(r->program, p->capacity, p->segments,
                    CVM_BLAKE | CVM_BLAKE_FINAL | CVM_QM31);
    r->seen = calloc((r->stats.reserved_cells+7)/8, 1);
    if (!r->seen || !r->vm) return CVM_LIMIT;
    TRY(cvm_initialize(r->vm, &r->layout));
    /* Rust cairo-vm 3.2.0 get_memory_holes treats this segment as the
     * four-word modular zero area even if the PIE coalesced its extras.
     * A fresh unmerged host allocates other segments at 16 and above. */
    r->seg[15].touched = 4;
    if (p->table) cvm_use_table(r->vm,p->table);
    else if (p->capacity[3] >= 3072) {
        r->table = cvm_pedersen_table_new();
        if (r->table) cvm_use_table(r->vm, r->table);
    }
    r->writable = 1;
    if (h && h->seed) {
        r->indexing = h->step != NULL;
        TRY(h->seed(h->context, r, cvm_regs(r->vm)));
        r->indexing = 0;
    }
    CvmRegs rows[WINDOW];
    while (!SAME(r->vm->r.pc, r->layout.target)) {
        size_t left = p->max_steps-r->stats.steps, done = 0;
        if (!left) return CVM_LIMIT;
        if (left > WINDOW) left = WINDOW;
        if (h && h->step) {
            CvmRegs before = r->vm->r;
            unsigned span = HOOK | 1;
            if (r->spans && !r->contract && !before.pc.seg && before.pc.off < p->words)
                span = r->spans[before.pc.off];
            if (span & HOOK) TRY(h->step(h->context, r, before));
            if (left > (span & ~HOOK)) left = span & ~HOOK;
        }
        CvmError e = cvm_run(r->vm, left, &r->layout.target, rows, &done, 1);
        r->stats.steps += done;
        if (e) return e;
        if (!done) return CVM_INSTRUCTION;
        for (size_t i = 0; i < done; ++i) TRY(observe(r, rows[i]));
    }
    if (r->contract) return CVM_HINT;
    r->writable = 0;
    free(r->spans);
    r->spans = NULL;
    size_t ret;
    TRY(cvm_finish(r->vm, &r->layout, &ret));
    if (ret < 13 || r->vm->r.ap != cvm_size(r->vm, 1)) return CVM_ASSERT;
    for (size_t i = 0; i < p->segments; ++i) {
        Extent *s = r->seg+i;
        s->size = cvm_size(r->vm, i);
        if (i >= 2 && i <= 12) {
            CvmValue x = cvm_read(r->vm, (CvmAddr){1,ret+i-2});
            s->size = x.as.p.off;
            if (s->size > p->capacity[i] || s->size % widths[i-2]) return CVM_BUILTIN;
        }
        if (s->touched > s->size) return CVM_ADDRESS;
        if (s->touched) r->stats.holes += s->size-s->touched;
    }
    r->stats.output_words = r->seg[2].size;
    if (r->stats.output_words < 10) return CVM_ASSERT;
    for (size_t i = 0; i < r->stats.output_words; ++i) {
        CvmValue x = cvm_read(r->vm, (CvmAddr){2,i});
        if (x.kind != CVM_FELT) return CVM_MISSING;
        if (i < 6 && memcmp(&x.as.f, &p->expected[i], sizeof(Felt))) return CVM_IDENTITY;
        if ((i == 8 || i == 9) && (!FITS_WORD(x.as.f) || x.as.f.limb[0] != i-8))
            return CVM_ASSERT;
    }
    r->page = 10;
    for (int i = 0; i < 2; ++i) {
        if (r->page >= r->stats.output_words) return CVM_ASSERT;
        CvmValue len = snos_read(r,(CvmAddr){2,r->page});
        if (!FITS_WORD(len.as.f) || len.as.f.limb[0] >= r->stats.output_words-r->page)
            return CVM_ASSERT;
        r->page += 1+len.as.f.limb[0];
    }
    if (r->page >= r->stats.output_words) return CVM_ASSERT;
    /* Reservations are upper bounds only. Validate targets against
     * final extents, including pointers produced by the CPU. */
    for (size_t i = 1; i < p->segments; ++i) {
        const Segment *s = &r->vm->segments[i];
        for (size_t k = 0; k < s->used; ++k) {
            const CvmValue *cell = s->data+k;
            if (cell->kind == CVM_PTR) {
                CvmAddr a = cell->as.p;
                if ((size_t)a.seg >= p->segments || a.off > r->seg[a.seg].size)
                    return CVM_ADDRESS;
            }
        }
    }
    free(r->seen);
    r->seen = NULL;
    return CVM_OK;
}

CvmError snos_preflight(const SnosPlan *p, SnosFootprint *out) {
    if (!out) return CVM_OPERAND;
    *out = (SnosFootprint){0};
    if (!p || (!!p->code == !!p->compiled) || !p->capacity || !p->words || p->words > 1048576 ||
        p->main_pc >= p->words || p->segments < 16 || p->segments > 65536 ||
        !p->max_steps || p->max_steps > 100000000 || p->capacity[0] != p->words ||
        p->capacity[5] || p->capacity[13] || p->capacity[14] || p->capacity[15] < 4 ||
        (p->segments > 16 && p->capacity[15] != 4))
        return CVM_OPERAND;
    if (!FITS_WORD(p->expected[2]) || !FITS_WORD(p->expected[3]) ||
        p->expected[3].limb[0] <= p->expected[2].limb[0] ||
        p->expected[3].limb[0] > 0xffffffffUL) return CVM_OPERAND;
    if (p->compiled && p->compiled->count != p->words) return CVM_OPERAND;
    size_t n = 0;
    for (size_t i = 0; i < p->segments; ++i) {
        if (p->capacity[i] > LIMIT-n) return CVM_LIMIT;
        n += p->capacity[i];
    }
    *out = (SnosFootprint){n,n*sizeof(CvmValue),(n+7)/8,
                           p->words*sizeof(uint16_t),40*n};
    return CVM_OK;
}

CvmError snos_execute(const SnosPlan *p, const SnosHints *h, SnosRun **result, SnosStats *stats) {
    if (stats) memset(stats, 0, sizeof *stats);
    if (!result) return CVM_OPERAND;
    *result = NULL;
    SnosFootprint need;
    TRY(snos_preflight(p,&need));
    SnosRun *r = calloc(1, sizeof *r + sizeof(Extent)*p->segments);
    if (!r) return CVM_LIMIT;
    CvmError e = execute(r,p,h);
    if (r->vm) r->stats.registers = cvm_regs(r->vm);
    if (stats) *stats = r->stats;
    if (e) snos_free(r);
    else *result = r;
    return e;
}

/* Serialize in bounded chunks. A consumer can hand the uncompressed
 * members directly to an adapter, or use the file sink below. */
typedef struct {
    SnosSink sink;
    void *ctx;
    const char *name;
    size_t used, total;
    unsigned char buf[16384];
} Output;

static CvmError flush(Output *o) {
    if (o->used > (32UL<<20)-o->total) return CVM_LIMIT;
    o->total += o->used;
    if (o->used) TRY(o->sink(o->ctx,o->name,o->buf,o->used));
    o->used = 0;
    return CVM_OK;
}

static CvmError finish(Output *o) {
    TRY(flush(o));
    o->total = 0;
    return o->sink(o->ctx,o->name,NULL,0);
}

static CvmError add(Output *o, const char *fmt, ...) {
    if (sizeof o->buf-o->used < 512) TRY(flush(o));
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf((char *)o->buf+o->used,sizeof o->buf-o->used,fmt,ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof o->buf-o->used) return CVM_LIMIT;
    o->used += (size_t)n;
    return CVM_OK;
}

/* Convert the canonical 252-bit program words without narrowing via JSON. */
static size_t decimal(unsigned char out[80], Felt f) {
    /* Most instructions fit in a word. For larger values use base 10^19
     * so each long division yields nineteen digits, including zeroes. */
    const unsigned long base = 10000000000000000000UL;
    unsigned char digits[80];
    size_t n = 0;
    int top = 3;
    while (top && !f.limb[top]) --top;
    while (top) {
        unsigned long rem = 0;
        for (int i = top; i >= 0; --i) {
            __uint128_t v = ((__uint128_t)rem<<64) | f.limb[i];
            f.limb[i] = (unsigned long)(v/base);
            rem = (unsigned long)(v%base);
        }
        for (int i = 0; i < 19; ++i) {
            digits[n++] = (unsigned char)('0'+rem%10);
            rem /= 10;
        }
        while (top && !f.limb[top]) --top;
    }
    do {
        digits[n++] = (unsigned char)('0'+f.limb[0]%10);
        f.limb[0] /= 10;
    } while (f.limb[0]);
    for (size_t i = 0; i < n; ++i) out[i] = digits[n-1-i];
    return n;
}

static CvmError segment(Output *o, const SnosRun *r, size_t i) {
    return add(o,"{\"index\":%zu,\"size\":%zu}",i,r->seg[i].size);
}

static const unsigned order[] = {0,2,1,3,6,4,5,7,8,9,10};

static CvmError metadata(Output *o, const SnosRun *r) {
    o->name = "metadata.json";
    TRY(add(o,"{\"program\":{\"data\":["));
    for (size_t i = 0; i < r->program->count; ++i) {
        if (sizeof o->buf-o->used < 81) TRY(flush(o));
        if (i) o->buf[o->used++] = ',';
        o->used += decimal(o->buf+o->used,r->program->image[i].as.f);
    }
    TRY(add(o,"],\"builtins\":["));
    for (unsigned i = 0; i < BUILTINS; ++i)
        TRY(add(o,"%s\"%s\"",i ? "," : "",names[i]));
    TRY(add(o,"],\"main\":%zu,\"prime\":3618502788666131213697322783095070105623107215331596699973092056135872020481},"
              "\"program_segment\":",r->entry));
    TRY(segment(o,r,0));
    TRY(add(o,",\"execution_segment\":"));
    TRY(segment(o,r,1));
    TRY(add(o,",\"ret_fp_segment\":"));
    TRY(segment(o,r,13));
    TRY(add(o,",\"ret_pc_segment\":"));
    TRY(segment(o,r,14));
    TRY(add(o,",\"builtin_segments\":{"));
    for (unsigned i = 0; i < BUILTINS; ++i) {
        unsigned k = order[i];
        TRY(add(o,"%s\"%s\":",i ? "," : "",names[k]));
        TRY(segment(o,r,k+2));
    }
    TRY(add(o,"},\"extra_segments\":["));
    for (size_t i = FIRST_EXTRA; i < r->vm->count; ++i) {
        if (i != FIRST_EXTRA) TRY(add(o,","));
        TRY(segment(o,r,i));
    }
    TRY(add(o,"]}"));
    return finish(o);
}

/* Encode into the next free compression slab when available. The sink
 * still owns framing, byte limits, CRCs and finalization. */
static CvmError memory(Output *o, Cvm *vm, size_t *released) {
    if (vm->temp_count || vm->program->count != vm->segments[0].used)
        return CVM_ADDRESS;
    unsigned char *buf = o->buf;
    size_t used = 0, capacity = sizeof o->buf;
    SnosPack *pack = o->sink == snos_pack_bytes ? o->ctx : NULL;
    if (pack) TRY(snos_pack_window(pack,&buf,&capacity));
    for (size_t seg = 0; seg < vm->count; ++seg) {
        const Segment *s = vm->segments+seg;
        const CvmValue *data = seg ? s->data : vm->program->image;
        CvmWord base = (1UL<<63) | (seg<<47);
        for (size_t i = 0; i < s->used;) {
            size_t end = s->used-i > 65536 ? i+65536 : s->used;
            for (; i < end; ++i) {
                if (data[i].kind == CVM_EMPTY) continue;
                if (capacity-used < 40) {
                    TRY(o->sink(o->ctx,o->name,buf,used));
                    used = 0;
                    if (pack) TRY(snos_pack_window(pack,&buf,&capacity));
                }
                TRY(snos_put_cell(buf+used,base | i,data+i,vm->count));
                used += 40;
            }
            /* No worker reads the VM. Discard only completely encoded
             * pages, including those at the tail of the last segment. */
            if (released && seg)
                *released = cvm_discard_before(vm,seg,i,*released);
        }
    }
    if (used) TRY(o->sink(o->ctx,o->name,buf,used));
    return o->sink(o->ctx,o->name,NULL,0);
}

static CvmError members(const SnosRun *r, SnosSink sink, void *ctx, size_t *released) {
    if (!r || !sink || r->writable || !r->stats.output_words) return CVM_OPERAND;
    Output o = {sink,ctx,"version.json",0,0,{0}};
    TRY(add(&o,"{\"cairo_pie\":\"1.1\"}"));
    TRY(finish(&o));
    TRY(metadata(&o,r));
    o.name = "additional_data.json";
    TRY(add(&o,"{"));
    for (unsigned i = 0; i < BUILTINS; ++i) {
        unsigned k = order[i];
        TRY(add(&o,"%s\"%s_builtin\":",i ? "," : "",names[k]));
        if (k == 0) {
            /* Full-output DA pages use consecutive 3,800-felt ranges.
             * The GPS topology groups the header and those pages. */
            size_t cursor = r->page, pages = 0;
            TRY(add(&o,"{\"pages\":{"));
            while (cursor < r->stats.output_words) {
                size_t n = r->stats.output_words-cursor;
                if (n > 3800) n = 3800;
                TRY(add(&o,"%s\"%zu\":[%zu,%zu]", pages ? "," : "",pages+1,cursor,n));
                ++pages;
                cursor += n;
            }
            TRY(add(&o,"},\"attributes\":{\"gps_fact_topology\":[%zu,%zu,0,2]}}",
                    pages+1,pages));
        } else if (k == 1) {
            TRY(add(&o,"["));
            for (size_t j = 2; j < r->seg[3].size; j += 3)
                TRY(add(&o,"%s[3,%zu]", j == 2 ? "" : ",",j));
            TRY(add(&o,"]"));
        } else TRY(add(&o,k == 3 ? "[]" : "null"));
    }
    TRY(add(&o,"}"));
    TRY(finish(&o));
    o.name = "execution_resources.json";
    TRY(add(&o,"{\"n_steps\":%zu,\"n_memory_holes\":%zu,\"builtin_instance_counter\":{",
            r->stats.steps,r->stats.holes));
    for (unsigned i = 0; i < BUILTINS; ++i) {
        unsigned k = order[i];
        TRY(add(&o,"%s\"%s_builtin\":%zu",i ? "," : "",names[k],r->seg[k+2].size/widths[k]));
    }
    TRY(add(&o,"}}"));
    TRY(finish(&o));
    o.name = "memory.bin";
    return memory(&o,r->vm,released);
}

CvmError snos_members(const SnosRun *r, SnosSink sink, void *ctx) {
    return members(r,sink,ctx,NULL);
}

typedef struct {
    zipFile file;
    struct isal_zstream z;
    unsigned char buffer[256<<10];
    unsigned char *scratch;
    unsigned crc, size;
    int opened;
} Archive;

static CvmError compress_bytes(void *ctx, const char *name, const unsigned char *data, size_t n) {
    Archive *a = ctx;
    if (!a->opened) {
        if (zipOpenNewFileInZip2(a->file,name,NULL,NULL,0,NULL,0,NULL,Z_DEFLATED,1,1) != ZIP_OK)
            return CVM_LIMIT;
        a->opened = 1;
        a->crc = a->size = 0;
        isal_deflate_init(&a->z);
        if (a->scratch) {
            a->z.level = 1;
            a->z.level_buf = a->scratch;
            a->z.level_buf_size = ISAL_DEF_LVL1_DEFAULT;
        }
    }
    if (n > (1UL<<30)-a->size) return CVM_LIMIT;
    if (n) a->crc = crc32_gzip_refl(a->crc,data,n);
    a->size += (unsigned)n;
    struct isal_zstream *z = &a->z;
    /* ISA-L does not mutate its input. */
    z->next_in = n ? (unsigned char *)data : a->buffer;
    z->avail_in = (unsigned)n;
    z->end_of_stream = !n;
    do {
        unsigned left = z->avail_in;
        z->next_out = a->buffer;
        z->avail_out = sizeof a->buffer;
        if (isal_deflate(z) != COMP_OK) return CVM_LIMIT;
        unsigned used = sizeof a->buffer-z->avail_out;
        if (used && zipWriteInFileInZip(a->file,a->buffer,used) != ZIP_OK) return CVM_LIMIT;
        if (!used && left == z->avail_in && (n || z->internal_state.state != ZSTATE_END))
            return CVM_LIMIT;
    } while (z->avail_in || (!n && z->internal_state.state != ZSTATE_END));
    if (!n) {
        if (z->total_in != a->size ||
            zipCloseFileInZipRaw(a->file,a->size,a->crc) != ZIP_OK) return CVM_LIMIT;
        a->opened = 0;
    }
    return CVM_OK;
}

static CvmError pack_run(const SnosRun *r, int fd, int store, unsigned workers, size_t *released) {
    SnosPack *p = snos_pack_start(fd,store,workers);
    if (!p) return CVM_LIMIT;
    CvmError e = members(r,snos_pack_bytes,p,released);
    CvmError end = snos_pack_end(p);
    return e ? e : end;
}

static CvmError seal(const SnosRun *r, unsigned workers, int *out, size_t *released) {
    if (!out) return CVM_OPERAND;
    *out = -1;
    if (!r || workers > 6) return CVM_OPERAND;
    int fd = snos_pack_fd();
    if (fd < 0) return CVM_LIMIT;
    /* Even four maximum-size JSON members and all ZIP headers fit when
     * the memory reservation is below the STORE threshold. */
    CvmError e = pack_run(r,fd,r->stats.reserved_cells <= (96UL<<20)/40,workers,released);
    if (e || !snos_pack_seal(fd)) {
        close(fd);
        return e ? e : CVM_LIMIT;
    }
    *out = fd;
    return CVM_OK;
}

CvmError snos_seal(const SnosRun *r, unsigned workers, int *out) {
    return seal(r,workers,out,NULL);
}

CvmError snos_seal_take(SnosRun **run, unsigned workers, int *out, size_t *released) {
    size_t bytes = 0;
    if (released) *released = 0;
    if (!out) return CVM_OPERAND;
    *out = -1;
    if (!run || !*run || workers > 6 || (*run)->writable) return CVM_OPERAND;
    SnosRun *r = *run;
    *run = NULL;
    CvmError e = seal(r,workers,out,&bytes);
    snos_free(r);
    if (released) *released = bytes;
    return e;
}

CvmError snos_save_as(const SnosRun *r, const char *dest, SnosCompression mode) {
    if (!r || !dest || !*dest || strlen(dest) > 4096) return CVM_OPERAND;
    if (mode != SNOS_FAST && mode != SNOS_COMPACT && mode != SNOS_PARALLEL) return CVM_OPERAND;
    /* Early check saves encoding an already-published large job.
     * The final link still enforces no replacement under concurrent writes. */
    struct stat previous;
    if (!lstat(dest,&previous) || errno != ENOENT) return CVM_LIMIT;
    char tmp[4128], proc[64];
    snprintf(tmp,sizeof tmp,"%s.tmp.XXXXXX",dest);
    int fd = mkstemp(tmp);
    if (fd < 0) return CVM_LIMIT;
    CvmError e = CVM_LIMIT;
    Archive *a = NULL;
    if (mode == SNOS_PARALLEL) e = pack_run(r,fd,0,0,NULL);
    else a = calloc(1,sizeof *a);
    if (a && mode == SNOS_COMPACT) {
        a->scratch = malloc(ISAL_DEF_LVL1_DEFAULT);
        if (!a->scratch) { free(a); a = NULL; }
    }
    if (a) {
        snprintf(proc,sizeof proc,"/proc/self/fd/%d",fd);
        a->file = zipOpen64(proc,APPEND_STATUS_CREATE);
        if (a->file) {
            e = snos_members(r,compress_bytes,a);
            if (zipClose(a->file,NULL) != ZIP_OK) e = CVM_LIMIT;
        }
        free(a->scratch);
        free(a);
    }
    struct stat st;
    if (!e && (fstat(fd,&st) || st.st_size <= 0 || st.st_size > (256L<<20) || fsync(fd)))
        e = CVM_LIMIT;
    if (close(fd)) e = CVM_LIMIT;
    if (e) unlink(tmp);
    else if (!snos_publish_synced(tmp,dest)) e = CVM_LIMIT;
    return e;
}

CvmError snos_save(const SnosRun *r, const char *dest) {
    return snos_save_as(r,dest,SNOS_FAST);
}
