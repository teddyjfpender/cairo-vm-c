/* Public execution witnesses matching cairo-lang-runner 2.19.0
 * casm_run::{execute_core_hint, circuit::eval_circuit}. The final
 * memory checks in modulo.c remain independent of witness generation. */
#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "circuit.h"

typedef struct { CvmWord d[6]; } Big;

static const Big zero = {{0}};
static const Big one = {{1}};

static int is_zero(const Big *a)
{
    return !(a->d[0] | a->d[1] | a->d[2] | a->d[3] | a->d[4] | a->d[5]);
}

static int is_one(const Big *a)
{
    return a->d[0] == 1 && !(a->d[1] | a->d[2] | a->d[3] | a->d[4] | a->d[5]);
}

/* Write six low words, returning the carry or borrow separately. */
static CvmWord add(CvmWord *r, const CvmWord *a, const CvmWord *b)
{
    CvmWord carry, next, s;
    int i;

    carry = 0;
    for (i = 0; i < 6; ++i) {
        s = a[i] + b[i];
        next = (s < a[i]) | (s + carry < s);
        r[i] = s + carry;
        carry = next;
    }
    return carry;
}

static CvmWord subtract(CvmWord *r, const CvmWord *a, const CvmWord *b)
{
    CvmWord borrow, next, s;
    int i;

    borrow = 0;
    for (i = 0; i < 6; ++i) {
        s = a[i] - b[i];
        next = (a[i] < b[i]) | (s < borrow);
        r[i] = s - borrow;
        borrow = next;
    }
    return borrow;
}

#ifdef CVM_USE_INT128
/* Most circuit divisions have a one-word quotient. Let A and B be
 * the top words of u and v, with common weight Z. For B > 0 the
 * estimate d = floor(A/B) bounds the quotient from above. For
 * 0 < d <= B we have u >= d*B*Z >= (d-1)*(B+1)*Z >= (d-1)*v,
 * so at most one add-back restores the nonnegative remainder.
 * See tools/lean_natural.lean. */
static int small_divrem(CvmWord *q, Big *r, const Big *u, const Big *v,
                        int words)
{
    CvmWord top, d, carry;
    __uint128_t sum;
    int i;

    top = v->d[words-1];
    if (!top) return 0;
    d = u->d[words-1]/top;
    if (words == 1) {
        *q = d;
        *r = zero;
        r->d[0] = u->d[0]%top;
        return 1;
    }
    if (d > top) return 0;
    carry = 0;
    for (i = 0; i < 6; ++i) {
        sum = (__uint128_t)d*v->d[i] + carry;
        r->d[i] = u->d[i] - (CvmWord)sum;
        carry = (CvmWord)(sum >> 64) + (u->d[i] < (CvmWord)sum);
    }
    if (carry) {
        --d;
        add(r->d, r->d, v->d);
    }
    *q = d;
    return 1;
}
#endif

/* Ordinary extended Euclidean algorithm. Consecutive coefficients of b
 * have alternating signs, so store their magnitudes x and y only.
 * u*y + v*x = n bounds each coefficient by n while v is positive.
 * For gcd 1 the signed coefficient gives the canonical inverse. */
static int extended(const Big *b, const Big *n, Big *gcd, Big *inverse)
{
    Big u, v, x, y, q, r;
    CvmWord product[12];
    int negative;
#ifdef CVM_USE_INT128
    __uint128_t sum;
    CvmWord d, carry;
    int i, words = 6;
#endif

    u = *n;
    v = *b;
    x = zero;
    y = one;
    negative = 1;
    while (!is_zero(&v)) {
#ifdef CVM_USE_INT128
        /* The new u is v and the new v is < v. */
        while (!(u.d[words-1] | v.d[words-1])) --words;
        if (small_divrem(&d, &r, &u, &v, words)) {
            /* A single row suffices for x + d*y. Since u >= d*v
             * and v >= 1 the invariant bounds this sum by n. */
            carry = 0;
            for (i = 0; i < 6; ++i) {
                sum = (__uint128_t)d*y.d[i] + x.d[i] + carry;
                product[i] = (CvmWord)sum;
                carry = (CvmWord)(sum >> 64);
            }
        } else
#endif
        {
            if (!cvm_divrem_n(q.d, r.d, u.d, 6, v.d, 6)) return 0;
            cvm_nat_mul(product, q.d, y.d, 6);
            add(product, product, x.d);
        }
        u = v;
        v = r;
        x = y;
        memcpy(y.d, product, sizeof y.d);
        negative = !negative;
    }
    *gcd = u;
    if (negative) subtract(inverse->d, n->d, x.d);
    else *inverse = x;
    return 1;
}

static Felt limb128(const Big *a, int i)
{
    Felt result = {{0}};

    result.limb[0] = a->d[2*i];
    result.limb[1] = a->d[2*i+1];
    return result;
}

int cvm_invmod256(Felt out[6], const Felt in[4])
{
    Big b, n, g, s, t, rem;
    CvmWord product[12], quotient[12];
    int i, mask;

    b = n = zero;
    for (i = 0; i < 4; ++i) {
        if (in[i].limb[2] | in[i].limb[3]) return 0;
        memcpy((i < 2 ? b.d : n.d) + 2*(i%2), in[i].limb, 2*sizeof(CvmWord));
    }
    if (is_zero(&n)) return 0;
    mask = 63;
    if (is_one(&n)) {
        g = one;
        s = b;
        t = one;
    } else {
        if (!extended(&b, &n, &g, &s)) return 0;
        if (is_one(&g)) {
            /* s*b = 1 + t*n. Both s and t fit the original width. */
            cvm_nat_mul(product, s.d, b.d, 6);
            for (i = 0; i < 12 && product[i]-- == 0; ++i) {}
            if (i == 12) return 0;
            if (!cvm_divrem_n(quotient, rem.d, product, 12, n.d, 6) ||
                !is_zero(&rem)) return 0;
            memcpy(t.d, quotient, sizeof t.d);
            g = zero;
            mask = 61;
        } else {
            /* The noninverse witness uses 2 for an even common divisor. */
            if (!(g.d[0] & 1)) {
                g = zero;
                g.d[0] = 2;
            }
            if (!cvm_divrem_n(s.d, rem.d, b.d, 6, g.d, 6) ||
                !cvm_divrem_n(t.d, rem.d, n.d, 6, g.d, 6)) return 0;
        }
    }
    out[0] = limb128(&g, 0);
    if (mask & 2) out[1] = limb128(&g, 1);
    out[2] = limb128(&s, 0);
    out[3] = limb128(&s, 1);
    out[4] = limb128(&t, 0);
    out[5] = limb128(&t, 1);
    return mask;
}

/* Each gate can create four value cells and seven instance cells. */
#define CELLS_PER_GATE 11

typedef struct {
    Cvm *vm;
    CvmAddr values, offsets[2];
    Big modulus;
    size_t changes;
} Circuit;

size_t cvm_circuit_bytes(size_t gates)
{
    return gates*CELLS_PER_GATE*sizeof(CvmUndo);
}

CvmError cvm_circuit_reserve(Cvm *v, size_t gates)
{
    if (!v || v->undo) return CVM_HINT;
    if (!gates || gates > (size_t)-1 / CELLS_PER_GATE / sizeof *v->undo)
        return CVM_LIMIT;
    v->undo = malloc(gates * CELLS_PER_GATE * sizeof *v->undo);
    if (!v->undo) return CVM_LIMIT;
    v->circuit_cap = gates;
    return CVM_OK;
}

/* Pending values must be visible to later gates. Only empty cells can
 * change in a write-once store. Save each such cell and its old extent
 * for rollback in reverse order if any check fails. */
static CvmError write_cell(Circuit *c, CvmAddr addr, CvmValue x)
{
    Cvm *v;
    CvmUndo *u;

    v = c->vm;
    TRY(cvm_check(v, addr, &x));
    if (cvm_read(v, addr).kind) return CVM_OK;
    if (c->changes >= CELLS_PER_GATE * v->circuit_cap) return FULL(v,CVM_FULL_GATES);
    u = v->undo + c->changes++;
    u->addr = addr;
    u->used = cvm_size(v,addr.seg);
    cvm_put(v, addr, x);
    return CVM_OK;
}

static void rollback(Circuit *c)
{
    CvmUndo *u;
    Segment *s;
    size_t off;

    while (c->changes) {
        u = c->vm->undo + --c->changes;
        s = u->addr.seg < 0 ? cvm_temp_segment(c->vm,u->addr.seg) :
            c->vm->segments + u->addr.seg;
        off = u->addr.off;
        /* A cell in the program image is never empty. */
        if (!u->addr.seg) off -= c->vm->program->count;
        memset(s->data + off, 0, sizeof *s->data);
        s->used = u->used;
    }
}

static void unpack(Felt words[4], const Big *x)
{
    int i;

    for (i = 0; i < 4; ++i) memset(&words[i], 0, sizeof words[i]);
    for (i = 0; i < 2; ++i) {
        words[2*i].limb[0] = x->d[3*i];
        words[2*i].limb[1] = x->d[3*i+1] & 0xffffffffUL;
        words[2*i+1].limb[0] = (x->d[3*i+1] >> 32) | (x->d[3*i+2] << 32);
        words[2*i+1].limb[1] = x->d[3*i+2] >> 32;
    }
}

static CvmError read_value(Circuit *c, CvmAddr addr, Big *x, int *known)
{
    CvmValue v;
    Felt words[4];
    int i;

    if (addr.off > ULONG_MAX-3 || (size_t)addr.seg >= c->vm->count)
        return CVM_ADDRESS;
    *known = 1;
    memset(words, 0, sizeof words);
    for (i = 0; i < 4; ++i) {
        if (i) ++addr.off;
        v = cvm_read(c->vm, addr);
        if (!v.kind) *known = 0;
        else if (v.kind == CVM_FELT) words[i] = v.as.f;
        else return CVM_HINT;
    }
    return cvm_pack96(x->d, words) ? CVM_OK : CVM_HINT;
}

static CvmError write_value(Circuit *c, CvmAddr addr, const Big *x)
{
    CvmValue v;
    Felt words[4];
    int i;

    if (addr.off > ULONG_MAX-3) return CVM_ADDRESS;
    unpack(words, x);
    v.kind = CVM_FELT;
    for (i = 0; i < 4; ++i) {
        if (i) ++addr.off;
        v.as.f = words[i];
        TRY(write_cell(c, addr, v));
    }
    return CVM_OK;
}

static CvmError argument(Circuit *c, int mul, CvmWord index, CvmAddr *addr)
{
    CvmAddr at;
    CvmValue offset;

    at = c->offsets[mul];
    if (index > ULONG_MAX-at.off) return CVM_ADDRESS;
    at.off += index;
    offset = cvm_read(c->vm, at);
    if (offset.kind != CVM_FELT || !FITS_WORD(offset.as.f)) return CVM_HINT;
    *addr = c->values;
    if (offset.as.f.limb[0] > ULONG_MAX-addr->off) return CVM_ADDRESS;
    addr->off += offset.as.f.limb[0];
    return CVM_OK;
}

/* A blocked add waits for the next multiplication. A noninvertible
 * right operand yields the nullifier p/gcd and shortens the checked
 * multiplication prefix. The remaining gates still produce witnesses. */
enum { BLOCKED, FILLED, NULLIFIED };

static CvmError gate(Circuit *c, int mul, CvmWord i, int *status)
{
    CvmAddr lhs, rhs, dest;
    Big x, y, z, g;
    CvmWord t[7], borrow;
    int left, right, result;

    *status = BLOCKED;
    TRY(argument(c, mul, 3*i, &lhs));
    TRY(argument(c, mul, 3*i+1, &rhs));
    TRY(read_value(c, lhs, &x, &left));
    TRY(read_value(c, rhs, &y, &right));
    if (!right) return mul ? CVM_MISSING : CVM_OK;
    if (left) {
        TRY(argument(c, mul, 3*i+2, &dest));
        if (!cvm_mod_eval(mul, z.d, c->modulus.d, x.d, y.d)) return CVM_MATH;
        TRY(write_value(c, dest, &z));
    } else if (mul) {
        if (!extended(&y, &c->modulus, &g, &x)) return CVM_MATH;
        if (!is_one(&g)) {
            if (!cvm_divrem_n(x.d, z.d, c->modulus.d, 6, g.d, 6))
                return CVM_MATH;
            *status = NULLIFIED;
            return write_value(c, lhs, &x);
        }
        TRY(write_value(c, lhs, &x));
    } else {
        TRY(argument(c, mul, 3*i+2, &dest));
        TRY(read_value(c, dest, &z, &result));
        if (!result) return CVM_OK;
        /* Recover the left operand as (result + modulus - rhs) % modulus. */
        t[6] = add(t, z.d, c->modulus.d);
        borrow = subtract(t, t, y.d);
        if (borrow > t[6]) return CVM_MATH;
        t[6] -= borrow;
        if (!cvm_divrem_n(NULL, x.d, t, 7, c->modulus.d, 6)) return CVM_MATH;
        TRY(write_value(c, lhs, &x));
    }
    *status = FILLED;
    return CVM_OK;
}

static CvmError pointer(Circuit *c, CvmAddr addr, int column, CvmAddr *out)
{
    CvmValue v;

    if (addr.off > ULONG_MAX-(CvmWord)column) return CVM_ADDRESS;
    addr.off += column;
    v = cvm_read(c->vm, addr);
    if (v.kind != CVM_PTR || (size_t)v.as.p.seg >= c->vm->count)
        return CVM_HINT;
    *out = v.as.p;
    return CVM_OK;
}

static CvmError headers(Circuit *c, CvmAddr addr, int mul, CvmWord count)
{
    CvmValue v;
    CvmAddr offset;

    offset = c->offsets[mul];
    while (count) {
        if (addr.off > ULONG_MAX-6) return CVM_ADDRESS;
        TRY(write_value(c, addr, &c->modulus));
        addr.off += 4;
        v.kind = CVM_PTR;
        v.as.p = c->values;
        TRY(write_cell(c, addr, v));
        ++addr.off;
        v.as.p = offset;
        TRY(write_cell(c, addr, v));
        ++addr.off;
        v.kind = CVM_FELT;
        memset(&v.as.f, 0, sizeof v.as.f);
        v.as.f.limb[0] = count;
        TRY(write_cell(c, addr, v));
        if (--count) {
            if (offset.off > ULONG_MAX-3 || addr.off == ULONG_MAX)
                return CVM_ADDRESS;
            offset.off += 3;
            ++addr.off;
        }
    }
    return CVM_OK;
}

static CvmError evaluate(Circuit *c, CvmAddr add_base, CvmWord adds,
                         CvmAddr mul_base, CvmWord muls)
{
    CvmWord i, j, first_failure;
    int status, known;

    TRY(read_value(c, mul_base, &c->modulus, &known));
    if (!known) return CVM_MISSING;
    if (is_zero(&c->modulus) || is_one(&c->modulus)) return CVM_MATH;
    TRY(pointer(c, mul_base, 4, &c->values));
    TRY(pointer(c, mul_base, 5, &c->offsets[1]));
    if (adds) TRY(pointer(c, add_base, 5, &c->offsets[0]));
    else c->offsets[0] = c->offsets[1];
    i = j = 0;
    first_failure = muls;
    for (;;) {
        while (i < adds) {
            TRY(gate(c, 0, i, &status));
            if (status == BLOCKED) break;
            ++i;
        }
        if (j == muls) break;
        TRY(gate(c, 1, j, &status));
        if (status == NULLIFIED && first_failure == muls) first_failure = j;
        ++j;
    }
    if (i < adds) return CVM_MISSING;
    TRY(headers(c, add_base, 0, adds));
    return headers(c, mul_base, 1, first_failure);
}

CvmError cvm_eval_circuit(Cvm *v, CvmAddr add_base, CvmWord adds,
                          CvmAddr mul_base, CvmWord muls)
{
    Circuit c;
    CvmError status;

    if (!v || !v->undo || v->assigned_only) return CVM_HINT;
    if (adds > v->circuit_cap || muls > v->circuit_cap-adds)
        return FULL(v,CVM_FULL_GATES);
    c.vm = v;
    c.changes = 0;
    status = evaluate(&c, add_base, adds, mul_base, muls);
    if (status) rollback(&c);
    return status;
}
