/* Compare the table paths with cvm_ec_op and felt_sqrt, which other
 * tests check against Lean parameters and independent arithmetic. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ec.h"
#include "curve.h"
#include "extra.h"
#include "../src/xyzz.h"
#include "../src/curve_constants.h"
#include "../src/stark_scalar.h"

#define CHECK(c) do { if (!(c)) { \
    printf("ec: line %d failed: %s\n", __LINE__, #c); exit(1); } } while (0)

static const Felt zero = {{0,0,0,0}}, one = {{1,0,0,0}};
static const Felt last = {{0,0,0,HIGH}};
static const Felt generator[2] = {
    {{0x3d723d8bc943cfcaUL,0xdeacfd9b0d1819e0UL,0x7beced415a40f0c7UL,0x01ef15c18599971bUL}},
    {{0x2873000c36e8dc1fUL,0xde53ecd11abe43a3UL,0xb7be4801df46ec62UL,0x005668060aa49730UL}}
};
static Word seed = 0x686218UL;

static Word word(void)
{
    Word z;
    z = seed += 0x9e3779b97f4a7c15UL;
    z = (z ^ (z >> 30))*0xbf58476d1ce4e5b9UL;
    z = (z ^ (z >> 27))*0x94d049bb133111ebUL;
    return z ^ (z >> 31);
}

static Felt felt(void)
{
    Felt a;
    int i;
    do {
        for (i = 0; i < 4; ++i) a.limb[i] = word();
        a.limb[3] >>= 4;
    } while (!felt_valid(&a));
    return a;
}

static int equal(const Felt *a, const Felt *b, int n)
{
    return !memcmp(a,b,(size_t)n*sizeof *a);
}

/* Affine sum with slope of a tangent when both points coincide. */
static void sum(Felt out[2], const Felt a[2], const Felt b[2])
{
    Felt s, t, x;
    if (equal(a,b,2)) {
        felt_mul(&t,a,a);
        felt_add(&s,&t,&t);
        felt_add(&s,&s,&t);
        felt_add(&s,&s,&one);
        felt_add(&t,a+1,a+1);
    } else {
        felt_sub(&s,b+1,a+1);
        felt_sub(&t,b,a);
    }
    CHECK(felt_div(&s,&s,&t));
    felt_mul(&x,&s,&s);
    felt_sub(&x,&x,a);
    felt_sub(&x,&x,b);
    felt_sub(&t,a,&x);
    felt_mul(&t,&t,&s);
    felt_sub(&t,&t,a+1);
    out[0] = x;
    out[1] = t;
}

/* Compare both XYZZ numerators and denominators to an independent
 * affine walk. Include a same-x refusal after every successful join.
 * A refusal must leave the prior point and saved denominator intact. */
static void mixed_walk(void)
{
    Xyzz chain, copy;
    Affine a;
    Felt expected[2], q[2], x, y, zz, zzz, u, v;
    Fe h, previous;
    int i;

    expected[0] = bases[0][0];
    expected[1] = bases[0][1];
    fe_in(&a.x, expected);
    fe_in(&a.y, expected+1);
    xyzz_start(&chain, &a);
    for (i = 0; i < 1024; ++i) {
        q[0] = bases[1+i%4][0];
        q[1] = bases[1+i%4][1];
        if ((i%17) < 5) felt_neg(q+1, q+1);
        fe_in(&a.x, q);
        fe_in(&a.y, q+1);
        copy = chain;
        CHECK(xyzz_add(&chain, &a, &h));
        CHECK(!fe_zero(&h));
        sum(expected, expected, q);
        fe_out(&x, &chain.x);
        fe_out(&y, &chain.y);
        fe_out(&zz, &chain.zz);
        fe_out(&zzz, &chain.zzz);
        felt_mul(&u, expected, &zz);
        felt_mul(&v, expected+1, &zzz);
        CHECK(equal(&u, &x, 1) && equal(&v, &y, 1));
        felt_mul(&u, &zz, &zz);
        felt_mul(&u, &u, &zz);
        felt_mul(&v, &zzz, &zzz);
        CHECK(equal(&u, &v, 1));
        fe_sqr(&previous, &h);
        fe_mul(&previous, &previous, &copy.zz);
        fe_out(&u, &previous);
        CHECK(equal(&u, &zz, 1));
        copy = chain;
        previous = h;
        fe_in(&a.x, expected);
        y = expected[1];
        if (i&1) felt_neg(&y, &y);
        fe_in(&a.y, &y);
        CHECK(!xyzz_add(&chain, &a, &h));
        CHECK(!memcmp(&copy, &chain, sizeof chain) && equal(&h, &previous, 1));
    }
}

/* In a run of clear bits P does not move on the affine curve.
 * Q doubles at every bit and both points share Q's new Z. Rebuild
 * the fourth power from canonical Z, independently of the update.
 * Poison the unused zz slots so neither can conceal a missed update. */
static void shared_doubling(void)
{
    Jacobian q, p;
    Fe fourth;
    Felt expected[2], x, y, z, zz, zzz;
    int i;

    expected[0] = bases[1][0];
    expected[1] = bases[1][1];
    fe_in(&q.x, expected);
    fe_in(&q.y, expected+1);
    fe_in(&p.x, &bases[0][0]);
    fe_in(&p.y, &bases[0][1]);
    q.z = fourth = fe_one;
    p.z = p.zz = q.zz = zero;
    for (i = 0; i < 512; ++i) {
        jacobian_scale(&q, &p, &fourth);
        sum(expected, expected, expected);
        fe_out(&z, &q.z);
        CHECK(!equal(&z, &zero, 1));
        felt_mul(&zz, &z, &z);
        felt_mul(&zzz, &zz, &z);
        fe_out(&x, &fourth);
        felt_mul(&y, &zz, &zz);
        CHECK(equal(&x, &y, 1));
        fe_out(&x, &p.x);
        felt_mul(&y, &bases[0][0], &zz);
        CHECK(equal(&x, &y, 1));
        fe_out(&x, &p.y);
        felt_mul(&y, &bases[0][1], &zzz);
        CHECK(equal(&x, &y, 1));
        fe_out(&x, &q.x);
        felt_mul(&y, expected, &zz);
        CHECK(equal(&x, &y, 1));
        fe_out(&x, &q.y);
        felt_mul(&y, expected+1, &zzz);
        CHECK(equal(&x, &y, 1));
    }
}

static void step(Felt p[2])
{
    Felt q[2];
    sum(q,p,generator);
    p[0] = q[0];
    p[1] = q[1];
}

static int bit(const Felt *m, int i)
{
    return (int)((m->limb[i/64] >> (i%64)) & 1);
}

/* Independent binary addition and multiplication, formerly the verifier's
 * implementation. Keep public verification scalars separate from felts. */
static void scalar_add(Felt *a, const Felt *b)
{
    unsigned long c, d, s;
    int i;

    c = 0;
    for (i = 0; i < 4; ++i) {
        s = a->limb[i] + b->limb[i];
        d = (s < a->limb[i]) | (s + c < s);
        a->limb[i] = s + c;
        c = d;
    }
    if (cmp(a, &order) >= 0) {
        /* The unreduced sum can exceed the field modulus. */
        c = 0;
        for (i = 0; i < 4; ++i) {
            s = a->limb[i] - order.limb[i];
            d = (a->limb[i] < order.limb[i]) | (s < c);
            a->limb[i] = s - c;
            c = d;
        }
    }
}

static void scalar_reference(Felt *res, const Felt *a, const Felt *b)
{
    int i;

    *res = zero;
    for (i = 251; i >= 0; --i) {
        scalar_add(res, res);
        if (bit(b, i))
            scalar_add(res, a);
    }
}

#ifdef CVM_USE_INT128
/* Check recoding as an exact integer equality. A partial sum after
 * consuming bits down to i is floor(k/2^i) or that value plus one.
 * Even the last doubling stays below order+8, hence below p. */
static void recode(const Felt *k)
{
    signed char digits[253] = {0};
    Felt got, v;
    int top, i, d, previous;

    top = scalar_digits(digits, k);
    if (equal(k, &zero, 1)) {
        CHECK(top == -1);
        return;
    }
    CHECK(top >= 0 && top <= 252 && digits[top] > 0);
    got = v = zero;
    previous = 257;
    for (i = top; i >= 0; --i) {
        felt_add(&got, &got, &got);
        d = digits[i];
        if (!d) continue;
        CHECK(previous-i >= 4 && (abs(d)&1) && abs(d) <= 7);
        previous = i;
        v.limb[0] = (Word)abs(d);
        if (d < 0) felt_sub(&got, &got, &v);
        else felt_add(&got, &got, &v);
    }
    CHECK(equal(k, &got, 1));
}
#endif

static void scalar_products(void)
{
    Felt edge[8], a, b, want, got;
    Word saved;
    int i, j;

    saved = seed;
    edge[0] = zero;
    edge[1] = one;
    felt_sub(edge+2, &order, &one);
    felt_sub(edge+3, edge+2, &one);
    for (i = 0; i < 4; ++i) {
        edge[4+i] = zero;
        edge[4+i].limb[i] = i == 3 ? 1UL << 59 : ~0UL;
    }
    for (i = 0; i < 8192; ++i) {
        if (i < 64) {
            a = edge[i%8];
            b = edge[i/8];
        } else if (i < 512) {
            a = b = zero;
            j = i%251;
            a.limb[j/64] = 1UL << (j%64);
            felt_sub(&b, &order, &a);
        } else {
            do { a = felt(); } while (cmp(&a, &order) >= 0);
            do { b = felt(); } while (cmp(&b, &order) >= 0);
        }
        scalar_reference(&want, &a, &b);
        got = a;
        scalar_mul(&got, &got, &b);
        CHECK(equal(&want, &got, 1));
        got = b;
        scalar_mul(&got, &a, &got);
        CHECK(equal(&want, &got, 1));
        CHECK(cmp(&got, &order) < 0);
#ifdef CVM_USE_INT128
        recode(&a);
        recode(&b);
        if (!equal(&b, &zero, 1)) {
            scalar_inverse(&got, &b);
            CHECK(cmp(&got, &order) < 0);
            scalar_reference(&want, &got, &b);
            CHECK(equal(&want, &one, 1));
        }
#endif
    }
    seed = saved;
}

/* P = sign*2^i Q - (m mod 2^i) Q meets 2^i Q at step i. */
static int collide(Felt in[5], int i, int sign)
{
    Felt pow[2], low[2], t[2];
    int j, have;
    pow[0] = in[2];
    pow[1] = in[3];
    have = 0;
    for (j = 0; j < i; ++j) {
        if (bit(in+4,j)) {
            if (have) sum(low,low,pow);
            else {
                low[0] = pow[0];
                low[1] = pow[1];
            }
            have = 1;
        }
        t[0] = pow[0];
        t[1] = pow[1];
        sum(pow,t,t);
    }
    if (sign) felt_neg(pow+1,pow+1);
    if (have) {
        felt_neg(low+1,low+1);
        if (equal(low,pow,1)) return 0;
        sum(pow,pow,low);
    }
    in[0] = pow[0];
    in[1] = pow[1];
    return 1;
}

static int compare(const Felt in[5], const CvmCurveTable *t, CvmBases *b)
{
    Felt want[2], got[2];
    int ok;
    want[0] = want[1] = got[0] = got[1] = last;
    ok = cvm_ec_op(want,in);
    CHECK(cvm_ec_op_fast(got,in,t,b) == ok);
    CHECK(equal(want,got,2));
    return ok;
}

#ifdef CVM_USE_INT128
/* Compare the exact raw output on native and C kernels, including
 * aliasing and carries across all limbs. High-word stress patterns
 * intentionally extend beyond the field formulas' normal range. */
static void raw_kernel(void)
{
    static const Word edge[] = {0,1,2,HIGH-1,HIGH,~0UL,1UL<<63,(1UL<<63)-1};
    Fe a, b, ref, t;
    Word saved;
    int i, j;

    saved = seed;
    for (i = 0; i < 32768; ++i) {
        for (j = 0; j < 4; ++j) {
            a.limb[j] = i < 64 ? edge[i&7] : i < 16384 ? edge[word()&7] : word();
            b.limb[j] = i < 64 ? edge[i>>3] : i < 16384 ? edge[word()&7] : word();
        }
        fe_mul_c(&ref,&a,&b);
        t = a;
        fe_mul(&t,&t,&b);
        CHECK(equal(&ref,&t,1));
        t = b;
        fe_mul(&t,&a,&t);
        CHECK(equal(&ref,&t,1));
        fe_mul_c(&ref,&a,&a);
        t = a;
        fe_sqr(&t,&t);
        CHECK(equal(&ref,&t,1));
        t = a;
        fe_mul(&t,&t,&t);
        CHECK(equal(&ref,&t,1));
    }
    seed = saved;
}
#endif

static void kernel(void)
{
    static const Word edge[] = {0,1,2,HIGH-1,HIGH,~0UL,1UL<<63,(1UL<<63)-1};
    Felt a, b, x, y, z;
    Fe u, v, w;
    int i, j, k;
    for (i = 0; i < 40000; ++i) {
        a = felt();
        b = i < 4 ? last : felt();
        if (i < 2) a = last;
        if (i > 20000) for (j = 0; j < 4; ++j) {
            a.limb[j] = edge[word()&7];
            b.limb[j] = edge[word()&7];
        }
        if (!felt_valid(&a) || !felt_valid(&b)) continue;
        fe_in(&u,&a);
        fe_in(&v,&b);
        w = u;
        /* Unreduced operands: u <9, v <10. */
        for (k = 0; k < 3; ++k) {
            fe_add(&u,&u,&u);
            felt_add(&a,&a,&a);
        }
        fe_scale(&z,&w,2);
        fe_add(&z,&z,&z);
        CHECK(equal(&z,&u,1));
        fe_scale(&w,&w,3);
        CHECK(equal(&w,&u,1));
        fe_sub(&v,&v,&u,9);
        felt_sub(&b,&b,&a);
        fe_mul(&w,&u,&v); fe_tidy(&w); fe_out(&x,&w);
        felt_mul(&y,&a,&b);
        CHECK(equal(&x,&y,1));
        fe_sqr(&w,&v); fe_tidy(&w); fe_out(&x,&w);
        felt_mul(&y,&b,&b);
        CHECK(equal(&x,&y,1));
        fe_tidy(&v); fe_out(&x,&v);
        CHECK(equal(&x,&b,1));
        fe_in(&w,&b);
        fe_unique(&v); fe_unique(&w);
        CHECK(equal(&v,&w,1));
        fe_sub(&w,&w,&v,2);
        CHECK(fe_zero(&w));
        fe_add(&w,&w,&fe_one);
        CHECK(!fe_zero(&w));
        fe_out(&z,&w);
        CHECK(equal(&z,&one,1));
    }
#ifdef CVM_USE_INT128
    /* Raw limbs at the top of the range. a*2^-256 via fe_out. */
    for (i = 0; i < 20000; ++i) {
        for (j = 0; j < 4; ++j) {
            u.limb[j] = edge[word()&7];
            v.limb[j] = i&1 ? word() : edge[word()&7];
        }
        u.limb[3] >>= 3;                /* <4.1 */
        v.limb[3] >>= 2;                /* <8.1 */
        fe_mul(&w,&u,&v); fe_out(&x,&w);
        fe_out(&a,&u); fe_out(&b,&v);
        felt_mul(&y,&a,&b);
        CHECK(equal(&x,&y,1));
        fe_sqr(&w,&v); fe_out(&x,&w);
        felt_mul(&y,&b,&b);
        CHECK(equal(&x,&y,1));
        w = v;
        w.limb[3] = v.limb[3] | (word() << 60);
        u = w;
        fe_tidy(&u);
        CHECK((u.limb[3] >> 60) <= 1);  /* below 2p */
        fe_out(&x,&u); fe_out(&y,&w);
        CHECK(equal(&x,&y,1));
    }
#endif
}

/* Nonconsecutive generator digits exercise the backwards propagation
 * of the inverse through runs of unchanged Z. Include a collision on
 * a clear bit between additions, after an entire empty limb. */
static void separated_windows(const CvmCurveTable *t)
{
    static const int target[] = {0, 7, 8, 63, 64, 130, 247, 250};
    Felt in[5], want[2], copy[5];
    int i, sign;

    in[0] = in[2] = generator[0];
    in[1] = in[3] = generator[1];
    for (i = 0; i < 9; ++i) step(in);
    in[4] = zero;
    in[4].limb[0] = 0xa5;
    in[4].limb[3] = 1UL << 58;
    CHECK(cvm_ec_op(want, in));
    memcpy(copy, in, sizeof copy);
    CHECK(cvm_ec_op_fast(copy+3, copy, t, NULL));
    CHECK(equal(want, copy+3, 2));
    for (i = 0; i < (int)(sizeof target / sizeof *target); ++i)
        for (sign = 0; sign < 2; ++sign) {
            if (!collide(in, target[i], sign)) continue;
            CHECK(!cvm_ec_op(want, in));
            memcpy(copy, in, sizeof copy);
            CHECK(!cvm_ec_op_fast(copy+1, copy, t, NULL));
            CHECK(equal(in, copy, 5));
        }
}

/* A fresh non-generator Q, with runs of set bits alternating with
 * clear bits. Cross the sparse-walk threshold and each word boundary.
 * The outputs may overwrite either point or the input scalar. */
static void common_denominator(const CvmCurveTable *t)
{
    static const Word words[] = {~0UL, 0x5555555555555555UL,
        0xaaaaaaaaaaaaaaaaUL, 0x8000000000000001UL};
    Felt in[5], want[2], copy[5];
    int i, j, offset, ok;

    in[0] = in[2] = generator[0];
    in[1] = in[3] = generator[1];
    step(in+2);
    for (i = 0; i < 9; ++i) step(in);
    for (i = 0; i < 12; ++i) {
        for (j = 0; j < 4; ++j) in[4].limb[j] = words[(i+j)%4];
        in[4].limb[3] >>= 5;
        if (i >= 4) {
            in[4] = zero;
            for (j = 0; j < 21+i; ++j)
                in[4].limb[(j*7)/64] |= 1UL << (j*7%64);
            in[4].limb[3] |= 1UL << 58;
        }
        ok = cvm_ec_op(want, in);
        for (offset = 0; offset <= 3; ++offset) {
            memcpy(copy, in, sizeof copy);
            CHECK(cvm_ec_op_fast(copy+offset, copy, t, NULL) == ok);
            if (ok) CHECK(equal(want, copy+offset, 2));
            else CHECK(equal(in, copy, 5));
        }
    }
}

/* Reuse one VM and one owner slot. Force scratch reuse after
 * partial and full promotion, including a new base with the same x.
 * A VM reset keeps its bindings and drops its computed coordinates. */
static void rotating(const CvmCurveTable *t)
{
    size_t caps[3] = {1,0,7}, hits, built;
    CvmAddr a = {2,0}, stop;
    CvmValue x;
    CvmProgram *program;
    Cvm *v;
    CvmBases *b;
    Felt in[5], expected[2], bad[5];
    int group, i, j, count;

    program = cvm_program(&one, 1);
    b = cvm_bases_new(1);
    CHECK(program && b);
    v = cvm_new(program, caps, 3, 0);
    CHECK(v && !cvm_bind(v, 2, CVM_EC_OP));
    cvm_use_curve(v, t, b);
    in[0] = bases[0][0];
    in[1] = bases[0][1];
    for (group = 0; group < 6; ++group) {
        in[2] = bases[1+group/2][0];
        in[3] = bases[1+group/2][1];
        if (group&1) felt_neg(in+3, in+3);
        count = group%3 ? 40 : 9;
        for (i = 0; i < count; ++i) {
            in[4] = beta;
            in[4].limb[0] ^= 0x9e3779b97f4a7c15UL*(unsigned long)i;
            in[4].limb[1] ^= (unsigned long)i << 60;
            if (i >= 32) in[4].limb[3] >>= i-31;
            CHECK(cvm_ec_op(expected, in));
            cvm_reset(v);
            x.kind = CVM_FELT;
            for (j = 0; j < 5; ++j) {
                a.off = (CvmWord)j;
                x.as.f = in[j];
                CHECK(!cvm_write(v, a, x));
            }
            for (j = 0; j < 2; ++j) {
                a.off = 5+(CvmWord)j;
                CHECK(!cvm_deduce(v, a, &x));
                CHECK(x.kind == CVM_FELT && equal(&x.as.f, expected+j, 1));
                CHECK(!cvm_write(v, a, x));
            }
            CHECK(!cvm_validate(v, 2, &stop) && stop.off == 7);
        }
        cvm_bases_stats(b, &hits, &built);
        CHECK(built == (size_t)(group+1) && hits > 0);
        memcpy(bad, in, sizeof bad);
        bad[4] = beta;
        for (i = 62; i <= 127; i += 16)
            if (collide(bad, i, group&1)) CHECK(!compare(bad, t, b));
    }
    cvm_free(v);
    cvm_bases_free(b);
    cvm_program_free(program);
}

static void walks(const CvmCurveTable *t)
{
    static const Word low[] = {0,1,2,3,15,16,17,0xffffUL,~0UL};
    CvmBases *b;
    Felt in[5], p[2], key[2], q[2], out[2], want[2];
    size_t hits, built;
    int i, j, path, sign, rejected, sizes;
    b = cvm_bases_new(4);
    CHECK(b);
    /* Small multiples of G would collide with it. Start far away. */
    q[0] = generator[0];
    q[1] = generator[1];
    for (i = 0; i < 9; ++i) step(q);
    in[0] = q[0];
    in[1] = q[1];
    in[2] = generator[0];
    in[3] = generator[1];
    in[4] = felt();
    CHECK(cvm_ec_op(p,in));
    in[4] = felt();
    CHECK(cvm_ec_op(key,in));
    for (path = 0; path < 3; ++path) {
        /* 0 fresh, 1 tabled, 2 generator */
        in[2] = path == 2 ? generator[0] : key[0];
        in[3] = path == 2 ? generator[1] : key[1];
        for (i = 0; i < 700; ++i) {
            step(p);
            in[0] = p[0];
            in[1] = p[1];
            if (i&1) felt_neg(in+1,in+1);
            in[4] = felt();
            if (i < 9) {
                in[4] = zero;
                in[4].limb[0] = low[i];
            } else if (i < 9+252) {
                in[4] = zero;
                in[4].limb[(i-9)/64] = 1UL << ((i-9)%64);
                if (!felt_valid(in+4)) in[4] = last;
            } else if (i < 300) in[4] = last;
            CHECK(compare(in,t,path == 1 ? b : NULL));
        }
        rejected = 0;
        for (i = 0; i < 251; ++i) for (sign = 0; sign < 2; ++sign)
            for (sizes = 0; sizes < 2; ++sizes) {
                in[4] = felt();
                in[4].limb[3] |= 0x0400000000000000UL;
                /* The colliding bit itself set, then clear. */
                j = i/64;
                if (sizes) in[4].limb[j] |= 1UL << (i%64);
                else if (i < 250) in[4].limb[j] &= ~(1UL << (i%64));
                if (!felt_valid(in+4) || !collide(in,i,sign)) continue;
                CHECK(!compare(in,t,path == 1 ? b : NULL));
                ++rejected;
            }
        CHECK(rejected > 950);
        /* Not on the curve, either point. Not a field element. */
        for (i = 0; i < 5; ++i) {
            in[0] = p[0];
            in[1] = p[1];
            in[4] = felt();
            q[0] = in[i];
            if (i < 4) felt_add(in+i,in+i,&one);
            else in[4].limb[3] = HIGH+1;
            CHECK(!compare(in,t,path == 1 ? b : NULL));
            in[i] = q[0];
        }
    }
    cvm_bases_stats(b,&hits,&built);
    CHECK(built == 1 && hits > 1600);
    /* A table on the third use exactly, and output over input. */
    cvm_bases_free(b);
    CHECK((b = cvm_bases_new(4)));
    in[0] = p[0];
    in[1] = p[1];
    for (i = 0; i < 5; ++i) {
        in[4] = felt();
        in[2] = key[0];
        in[3] = key[1];
        CHECK(compare(in,t,b));
        cvm_bases_stats(b,&hits,&built);
        CHECK(built == (size_t)(i >= 2) && hits == (size_t)(i > 2 ? i-2 : 0));
    }
    CHECK(cvm_ec_op(want,in));
    CHECK(cvm_ec_op_fast(in+2,in,t,b) && equal(want,in+2,2));
    /* -Q has the x of a cached Q and needs its own table. */
    for (i = 0; i < 6; ++i) {
        in[2] = key[0];
        felt_neg(in+3,key+1);
        in[4] = felt();
        CHECK(compare(in,t,b));
    }
    cvm_bases_stats(b,&hits,&built);
    CHECK(built == 2 && hits == 3+3);
    /* Many more keys than tables, repeats, and one hot key. */
    q[0] = key[0];
    q[1] = key[1];
    for (i = 0; i < 40; ++i) {
        step(q);
        for (j = 0; j < 5; ++j) {
            in[2] = q[0];
            in[3] = q[1];
            in[4] = felt();
            CHECK(compare(in,t,b));
            in[2] = key[0];
            in[3] = key[1];
            CHECK(compare(in,t,b));
        }
    }
    cvm_bases_stats(b,&hits,&built);
    /* When all entries are recent, second chance may drop the hot key.
       It then returns on its third use. */
    CHECK(built >= 42 && built <= 42+40 && hits >= 40*2+100);
    /* Collisions must also survive replacement. */
    for (i = 0; i < 60; ++i) {
        in[2] = q[0];
        in[3] = q[1];
        in[4] = felt();
        if (collide(in,i,i&1)) CHECK(!compare(in,t,b));
    }
    CHECK(cvm_ec_op_fast(out,in,NULL,NULL) == cvm_ec_op(want,in));
    cvm_bases_free(b);
    cvm_bases_free(NULL);
    CHECK(!cvm_bases_new(0) && !cvm_bases_new((size_t)-1));
}

static void root(const Felt *x, const CvmCurveTable *t, int *none)
{
    Felt a, b;
    int ok;
    a = b = last;
    ok = felt_sqrt(&a,x);
    CHECK(cvm_sqrt_fast(&b,x,t) == ok && equal(&a,&b,1));
    *none += !ok;
    a = b = last;
    ok = cvm_field_sqrt(&a,x);
    CHECK(ok && cvm_field_sqrt_fast(&b,x,t) && equal(&a,&b,1));
}

/* (3^d)^ODD has low two bytes d, so this visits every slot key,
 * every collision chain and both signs. Check the returned field
 * root directly, including the required smaller-root convention. */
static void paired_digits(const CvmCurveTable *t)
{
    Felt x, next, y, z, other;
    int i;

    x = one;
    for (i = 0; i < 65536; ++i) {
        felt_add(&next, &x, &x);
        felt_add(&next, &next, &x);
        CHECK(cvm_field_sqrt_fast(&y, &x, t));
        felt_mul(&z, &y, &y);
        CHECK(equal(&z, i & 1 ? &next : &x, 1));
        felt_neg(&other, &y);
        CHECK(cmp(&y, &other) <= 0);
        x = next;
    }
}

/* Let y = 3^e for two widely separated nonzero bytes in e.
 * Then y^2 and 3*y^2 force exponents 2e and 2e+1 in the digit walk.
 * The requested roots are respectively +/-y and +/-3y. */
static void scattered_digits(const CvmCurveTable *t)
{
    static const Felt three = {{3,0,0,0}};
    Felt x, y, want, other, got;
    int start, i, digit, odd;

    for (start = 0; start < 24; ++start) {
        y = one;
        for (i = 190; i >= 0; --i) {
            digit = i/8 == start ? 255 : i/8 == (start+13)%24 ? 65 : 0;
            felt_mul(&y, &y, &y);
            if ((digit >> (i%8)) & 1) felt_mul(&y, &y, &three);
        }
        felt_mul(&x, &y, &y);
        for (odd = 0; odd < 2; ++odd) {
            want = y;
            if (odd) {
                felt_mul(&x, &x, &three);
                felt_mul(&want, &want, &three);
            }
            felt_neg(&other, &want);
            if (cmp(&other, &want) < 0) want = other;
            CHECK(cvm_sqrt_fast(&got, &x, t) == !odd);
            if (!odd) CHECK(equal(&got, &want, 1));
            got = x;
            CHECK(cvm_field_sqrt_fast(&got, &got, t));
            CHECK(equal(&got, &want, 1));
        }
    }
}

static void roots(const CvmCurveTable *t)
{
    Felt x, y, g;
    int i, none;
    none = 0;
    for (i = 0; i < 3000; ++i) {
        x = felt();
        root(&x,t,&none);
        felt_mul(&y,&x,&x);
        root(&y,t,&none);
        x = zero;
        x.limb[(i/64)%4] = 1UL << (i%64);
        if (i < 252 && felt_valid(&x)) {
            root(&x,t,&none);
            felt_sub(&x,&x,&one);
            root(&x,t,&none);
            felt_neg(&x,&x);
            root(&x,t,&none);
        }
    }
    /* The whole tower of 2-power roots of one and its neighbours. */
    g.limb[0] = 3;
    g.limb[1] = g.limb[2] = g.limb[3] = 0;
    x = one;
    for (i = 59; i >= 0; --i) {
        felt_mul(&x,&x,&x);
        if ((((1UL << 59)+17) >> i) & 1) felt_mul(&x,&x,&g);
    }
    for (i = 0; i <= 192; ++i) {
        root(&x,t,&none);
        y = felt();
        felt_mul(&y,&y,&y);
        felt_mul(&y,&y,&x);
        root(&y,t,&none);
        felt_mul(&x,&x,&x);
    }
    CHECK(equal(&x,&one,1));
    CHECK(none > 1300 && none < 2000);
    x.limb[3] = ~0UL;
    CHECK(!cvm_field_sqrt_fast(&y,&x,t));
}

int main(void)
{
    CvmCurveTable *t;
#ifdef CVM_USE_INT128
    raw_kernel();
#endif
    kernel();
    scalar_products();
    mixed_walk();
    shared_doubling();
    t = cvm_curve_table_new();
    CHECK(t);
    separated_windows(t);
    common_denominator(t);
    rotating(t);
    walks(t);
    roots(t);
    paired_digits(t);
    scattered_digits(t);
    cvm_curve_table_free(t);
    cvm_curve_table_free(NULL);
    puts("ec: kernel bounds, fresh, tabled and generator walks, 3 x 250 collision bits, replacement and roots passed");
    return 0;
}
