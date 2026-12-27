/* CairoSteps resource accounting, adapted from bench/contracts/window_meter.c.
 * Replay each CPU transition on the just-completed immutable assignment.
 * The pre-step operands (including aliases) are exactly the addresses
 * marked by cairo-vm. Program, entry args and read-only segments are
 * pre-marked by Blockifier. Untouched segments and builtins cost no holes.
 */
#include <stdlib.h>
#include "internal.h"
#include "execute_internal.h"

typedef struct {
    unsigned char *seen;
    size_t used, accessed;
} Usage;

static CvmError measure(Cvm *copy, size_t steps, Usage *usage)
{
    CvmAddr operands[3];
    const Plan *plan;
    Usage *u;
    size_t i, j;
    for (i = 0; i < steps; ++i) {
        if (copy->r.pc.seg || copy->r.pc.off >= copy->program->count)
            return CVM_ADDRESS;
        plan = copy->program->plan + copy->r.pc.off;
        /* No extended opcodes in this profile. With assigned_only and
         * ordinary opcodes cvm_execute never stores or invokes a hint. */
        if (!plan->valid || plan->insn.ext) return CVM_INSTRUCTION;
        TRY(cvm_operands_at(copy, &copy->r, &plan->insn, operands));
        TRY(cvm_execute(copy, &plan->insn));
        for (j = 0; j < 3; ++j) {
            if ((unsigned long)operands[j].seg >= copy->count) return CVM_ADDRESS;
            u = &usage[operands[j].seg];
            if (operands[j].off >= u->used) return CVM_ADDRESS;
            if (u->seen && !u->seen[operands[j].off]) {
                u->seen[operands[j].off] = 1;
                ++u->accessed;
            }
        }
    }
    return CVM_OK;
}

CvmError bf_measure(const Cvm *vm, CvmRegs initial, size_t steps,
                    const size_t *sizes, BfVmUsage *meter)
{
    static const size_t width[] = {1,1,1,1,5,3,6,7,16,3,2,7,7};
    size_t instances;
    CvmBuiltin b;
    Cvm copy;
    CvmError status;
    Usage *usage;
    size_t i, total, args;
    unsigned char *seen, *p;
    if (!vm || !meter || vm->count < 2 ||
        initial.ap < 2 || initial.fp != initial.ap) return CVM_OPERAND;
    args = initial.ap - 2;
    if (args > cvm_size(vm,1)) return CVM_ADDRESS;
    usage = (Usage *)calloc(vm->count, sizeof(*usage));
    if (!usage) return CVM_LIMIT;
    total = 0;
    for (i = 0; i < vm->count; ++i) {
        usage[i].used = cvm_size(vm,(long)i);
        if (i && !vm->segments[i].builtin) {
            if (usage[i].used > (size_t)-1 - total) {
                free(usage);
                return CVM_LIMIT;
            }
            total += usage[i].used;
        }
    }
    p = seen = (unsigned char *)calloc(total ? total : 1,1);
    if (!seen) {
        free(usage);
        return CVM_LIMIT;
    }
    for (i = 1; i < vm->count; ++i) {
        if (vm->segments[i].builtin) continue;
        usage[i].seen = p;
        p += usage[i].used;
    }
    for (i = 1; i < vm->count; ++i) {
        if (sizes[i]) usage[i].seen = NULL;
        b = vm->segments[i].builtin;
        if (!b) continue;
        instances = usage[i].used / width[b];
        if (b == CVM_ARENA) meter->steps += 10*(instances-1);
        else meter->builtins[b] += instances;
    }
    for (i = 0; i < args; ++i) usage[1].seen[i] = 1;
    usage[1].accessed = args;
    copy = *vm;
    copy.assigned_only = 1;
    copy.r = initial;
    status = measure(&copy, steps, usage);
    if (status != CVM_OK) goto done;
    if (!SAME(copy.r.pc, vm->r.pc) || copy.r.ap != vm->r.ap || copy.r.fp != vm->r.fp) {
        status = CVM_ASSERT;
        goto done;
    }
    meter->steps += steps;
    for (i = 1; i < vm->count; ++i)
        if (usage[i].accessed) meter->holes += usage[i].used - usage[i].accessed;
done:
    free(seen);
    free(usage);
    return status;
}
