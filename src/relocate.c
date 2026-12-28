#include "internal.h"
#include "runner.h"

CVM_COLD
CvmError cvm_ranges(const Cvm *v, const size_t *sizes, CvmRange *out, size_t count)
{
    CvmWord base, width;
    size_t i;
    if (v->temp_count || count != v->count || !out) return CVM_ADDRESS;
    base = 1;
    for (i = 0; i < count; ++i) {
        width = sizes ? sizes[i] : v->segments[i].used;
        if (width < v->segments[i].used || width > ULONG_MAX-base) return CVM_ADDRESS;
        out[i].base = base;
        out[i].width = width;
        base += width;
    }
    return CVM_OK;
}

CvmError cvm_relocate_pointer(const CvmRange *r, size_t n, CvmAddr a, CvmWord *key)
{
    if ((size_t)a.seg >= n || a.off > ULONG_MAX-r[a.seg].base) return CVM_ADDRESS;
    *key = r[a.seg].base+a.off;
    return CVM_OK;
}

CvmError cvm_relocate_cell(const CvmRange *r, size_t n, CvmAddr a, CvmWord *key)
{
    if ((size_t)a.seg >= n || a.off >= r[a.seg].width) return CVM_ADDRESS;
    return cvm_relocate_pointer(r,n,a,key);
}

CvmError cvm_relocate_regs(const CvmRange *r, size_t n, CvmRegs regs,
                           CvmAbsolute *out)
{
    CvmAbsolute row;
    CvmAddr a;
    TRY(cvm_relocate_pointer(r,n,regs.pc,&row.pc));
    a.seg = 1;
    a.off = regs.ap;
    TRY(cvm_relocate_pointer(r,n,a,&row.ap));
    a.off = regs.fp;
    TRY(cvm_relocate_pointer(r,n,a,&row.fp));
    *out = row;
    return CVM_OK;
}

/* Visit a borrowed, contiguous run without calling cvm_read or copying
 * holes. The sink sees only scratch values, never mutable VM storage. */
static CvmError emit_cells(const CvmValue *data, size_t len, CvmWord base,
                           const CvmRange *r, size_t n, CvmSink write, void *ctx)
{
    Felt x;
    size_t i;
    for (i = 0; i < len; ++i) {
        if (!data[i].kind) continue;
        if (data[i].kind == CVM_PTR) {
            x.limb[1] = x.limb[2] = x.limb[3] = 0;
            TRY(cvm_relocate_pointer(r,n,data[i].as.p,x.limb));
        } else x = data[i].as.f;
        TRY(write(ctx,base+i,&x));
    }
    return CVM_OK;
}

CvmError cvm_relocate_memory(const Cvm *v, const CvmRange *r, size_t n,
                             CvmSink write, void *ctx)
{
    CvmWord base;
    size_t i, image;
    if (v->temp_count || n != v->count || !r || !write) return CVM_ADDRESS;
    base = 1;
    for (i = 0; i < n; ++i) {
        if (r[i].base != base || r[i].width > ULONG_MAX-base ||
            r[i].width < v->segments[i].used) return CVM_ADDRESS;
        image = i ? 0 : v->program->count;
        if (image) TRY(emit_cells(v->program->image,image,base,r,n,write,ctx));
        TRY(emit_cells(v->segments[i].data,v->segments[i].used-image,
                       base+image,r,n,write,ctx));
        base += r[i].width;
    }
    return CVM_OK;
}
