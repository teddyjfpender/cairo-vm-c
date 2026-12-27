/* Field arithmetic and builtins on values near every limit. Promises: no
 * undefined arithmetic, results are canonical and equal to a slow
 * calculation written here, and each fast path equals its reference. */
#include "input.h"
#include "ec.h"
#include "curve.h"
#include "poseidon.h"
#include "keccak.h"
#include "blake.h"
#include "modulo.h"
#include "extra.h"
#include "qm31.h"
#include "circuit.h"
#include "internal.h"

static const CvmWord prime[4] = {1,0,0,0x0800000000000011UL};

#define HALF 0xffffffffUL

static int less(const CvmWord *a, const CvmWord *b, int n)
{
    while (n-- > 0) if (a[n] != b[n]) return a[n] < b[n];
    return 0;
}

/* r = a + b in halves of a word, so that the carry needs no trick. */
static CvmWord plus(CvmWord *r, const CvmWord *a, const CvmWord *b, int n)
{
    CvmWord low, high;
    int i;
    for (high = 0, i = 0; i < n; ++i) {
        low = (a[i] & HALF) + (b[i] & HALF) + (high >> 32);
        high = (a[i] >> 32) + (b[i] >> 32) + (low >> 32);
        r[i] = high << 32 | (low & HALF);
    }
    return high >> 32;
}

static void minus(CvmWord *r, const CvmWord *a, const CvmWord *b, int n)
{
    static const CvmWord one[8] = {1};
    CvmWord t[8];
    int i;
    for (i = 0; i < n; ++i) t[i] = ~b[i];
    plus(t,t,one,n);
    plus(r,a,t,n);
}

static Felt sum(const Felt *a, const Felt *b)
{
    Felt r;
    plus(r.limb,a->limb,b->limb,4);
    if (!less(r.limb,prime,4)) minus(r.limb,r.limb,prime,4);
    return r;
}

static Felt product(const Felt *a, const Felt *b)
{
    Felt r;
    int i;
    r = small(0);
    for (i = 251; i >= 0; --i) {
        r = sum(&r,&r);
        if (b->limb[i/64] >> (i%64) & 1) r = sum(&r,a);
    }
    return r;
}

static int same(const Felt *a, const Felt *b, int n)
{
    return !memcmp(a,b,(size_t)n*sizeof *a);
}

static void field(const Felt *a, const Felt *b)
{
    Felt r, s, t, three;
    felt_add(&r,a,b);
    s = sum(a,b);
    PROMISE(felt_valid(&r) && same(&r,&s,1),"addition");
    felt_sub(&t,&r,b);
    PROMISE(same(&t,a,1),"subtraction undoes addition");
    felt_neg(&t,a);
    s = sum(&t,a);
    PROMISE(felt_valid(&t) && !(s.limb[0] | s.limb[1] | s.limb[2] | s.limb[3]),"negation");
    felt_mul(&r,a,b);
    s = product(a,b);
    PROMISE(felt_valid(&r) && same(&r,&s,1),"multiplication");
    r = *a;
    felt_mul(&r,&r,&r);
    s = product(a,a);
    PROMISE(same(&r,&s,1),"squaring in place");
    if (felt_div(&r,a,b)) {
        s = product(&r,b);
        PROMISE(felt_valid(&r) && same(&s,a,1),"division");
    } else PROMISE(!(b->limb[0] | b->limb[1] | b->limb[2] | b->limb[3]),"only zero has no inverse");
    three = small(3);
    s = *a;
    if (!felt_sqrt(&r,a)) {
        s = product(a,&three);
        PROMISE(felt_sqrt(&r,&s),"a or 3a is a square");
    }
    t = product(&r,&r);
    PROMISE(felt_valid(&r) && same(&t,&s,1),"square root");
    felt_neg(&t,&r);
    PROMISE(!less(t.limb,r.limb,4) || !(r.limb[0] | r.limb[1] | r.limb[2] | r.limb[3]),
            "the smaller root");
    PROMISE(cvm_field_sqrt(&t,a) && same(&t,&r,1),"the root of the hint");
}

/* r = a*b with n + m words, by the school method on 32-bit digits. */
static void long_product(CvmWord *r, const CvmWord *a, int n, const CvmWord *b, int m)
{
    CvmWord digit[36], t;
    int i, j;
    memset(digit,0,sizeof digit);
    for (i = 0; i < 2*n; ++i)
        for (t = 0, j = 0; j <= 2*m; ++j) {
            t += digit[i+j];
            if (j < 2*m) t += (a[i/2] >> 32*(i%2) & HALF)*(b[j/2] >> 32*(j%2) & HALF);
            digit[i+j] = t & HALF;
            t >>= 32;
            if (i+j+1 >= 2*(n+m)) break;
        }
    for (i = 0; i < n+m; ++i) r[i] = digit[2*i] | digit[2*i+1] << 32;
}

static CvmWord limb(Input *in)
{
    unsigned k;
    k = byte(in);
    return k < 64 ? 0 : k < 128 ? ~0UL : k < 192 ? 1UL << k%64 : bytes(in,8);
}

static void integers(Input *in)
{
    CvmWord a[12], b[6], q[12], r[6], t[18], u[18];
    int i, n, width;
    memset(a,0,sizeof a);
    memset(b,0,sizeof b);
    memset(q,0,sizeof q);
    memset(r,0,sizeof r);
    memset(u,0,sizeof u);
    n = 1+(int)below(in,12);
    width = 1+(int)below(in,6);
    for (i = 0; i < n; ++i) a[i] = limb(in);
    for (i = 0; i < width; ++i) b[i] = limb(in);
    long_product(u,a,6,b,6);
    cvm_nat_mul(t,a,b,6);
    PROMISE(!memcmp(t,u,12*sizeof *t),"product of 384-bit integers");
    if (!cvm_divrem_n(q,r,a,n,b,width)) {
        for (i = 0; i < width; ++i) PROMISE(!b[i],"only zero cannot divide");
        return;
    }
    PROMISE(less(r,b,6),"the remainder is below the divisor");
    long_product(t,q,12,b,6);
    memset(u,0,sizeof u);
    memcpy(u,r,sizeof r);
    plus(t,t,u,18);
    memset(u,0,sizeof u);
    memcpy(u,a,sizeof a);
    PROMISE(!memcmp(t,u,sizeof t),"quotient times divisor plus remainder");
}

static void hints(const Felt *x)
{
    Felt in[4], out[6], arcs[4], third, half;
    CvmWord a[4], b[4], s[4], t[4], u[8], w[8], one[8];
    int i, mask;
    for (i = 0; i < 4; ++i) in[i] = narrow(x[i],128);
    for (i = 0; i < 2; ++i) {
        memcpy(a+2*i,in[i].limb,16);
        memcpy(b+2*i,in[2+i].limb,16);
    }
    memset(one,0,sizeof one);
    memset(out,0,sizeof out);
    /* n = r*r + rest and rest <= 2*r. */
    PROMISE(cvm_isqrt256(out,in),"a 256-bit integer has a root");
    s[0] = out[0].limb[0];
    s[1] = out[1].limb[0];
    s[2] = s[3] = 0;
    long_product(u,s,2,s,2);
    t[0] = out[2].limb[0];
    t[1] = out[2].limb[1];
    t[2] = out[3].limb[0];
    t[3] = 0;
    PROMISE(!plus(u,u,t,4) && !memcmp(u,a,sizeof a),"root squared plus remainder");
    plus(s,s,s,4);
    PROMISE(!less(s,t,4),"the root is the largest one");
    minus(s,s,t,4);
    PROMISE(out[4].limb[0] == (s[2] != 0),"the flag of the root");
    /* s*b = 1 + t*n, or a common divisor of both numbers. */
    memset(out,0,sizeof out);
    mask = cvm_invmod256(out,in);
    if (!mask) PROMISE(!(b[0] | b[1] | b[2] | b[3]),"only a zero modulus is refused");
    else {
        for (i = 0; i < 2; ++i) {
            memcpy(s+2*i,out[2+i].limb,16);
            memcpy(t+2*i,out[4+i].limb,16);
        }
        if (mask == 61) {
            PROMISE(less(s,b,4),"an inverse is reduced");
            long_product(u,s,4,a,4);
            long_product(w,t,4,b,4);
            one[0] = 1;
            plus(w,w,one,8);
            PROMISE(!memcmp(u,w,sizeof u),"a number times its inverse");
        } else {
            memcpy(one,out[0].limb,16);
            memcpy(one+2,out[1].limb,16);
            long_product(u,s,4,one,4);
            long_product(w,t,4,one,4);
            PROMISE(!memcmp(u,a,sizeof a) && !memcmp(w,b,sizeof b) &&
                    (one[0] > 1 || one[1] || one[2] || one[3] || (b[0] == 1 && !(b[1] | b[2] | b[3]))),
                    "a common divisor divides both numbers");
        }
    }
    /* Each arc is quotient*divisor + remainder, and one of x, y-x, p-1-y. */
    PROMISE(cvm_small_arcs(arcs,x,x+1),"arcs exist for all pairs");
    third = small(0x5555555555555556UL);
    third.limb[1] = 0x02aaaaaaaaaaaab0UL;
    half = small(0x8000000000000001UL);
    half.limb[1] = 0x0400000000000008UL;
    in[0] = product(arcs+1,&third);
    in[0] = sum(in,arcs);
    in[1] = product(arcs+3,&half);
    in[1] = sum(in+1,arcs+2);
    felt_sub(in+3,x+1,x);
    minus(t,prime,x[1].limb,4);
    memset(one,0,sizeof one);
    one[0] = 1;
    minus(in[2].limb,t,one,4);
    for (mask = 0, i = 0; i < 2; ++i)
        mask += same(in+i,x,1) || same(in+i,in+3,1) || same(in+i,in+2,1);
    PROMISE(mask == 2 && !less(in[1].limb,in[0].limb,4),"the two shorter arcs in order");
}

static void qm31(const Felt *x)
{
    Felt a[2], r, s;
    int i, ok;
    for (i = 0; i < 2; ++i) {
        a[i] = small((x[i].limb[0] & 0x7fffffff) | (x[i].limb[0] >> 32 & 0x7fffffff) << 36);
        a[i].limb[1] = (x[i].limb[0] >> 60 & 7) | (x[i].limb[1] & 0x7fffffff) << 8 |
                       (x[i].limb[2] & 0xfffff) << 44;
        a[i].limb[2] = x[i].limb[2] >> 20 & 0x7ff;
    }
    ok = cvm_qm(&r,a,a+1,CVM_QM_ADD);
    PROMISE(ok == cvm_qm(&s,a+1,a,CVM_QM_ADD) && (!ok || same(&r,&s,1)),"QM31 addition commutes");
    if (!ok) return;
    PROMISE(cvm_qm(&s,&r,a+1,CVM_QM_SUB) && same(&s,a,1),"QM31 subtraction undoes addition");
    PROMISE(cvm_qm(&r,a,a+1,CVM_QM_MUL),"QM31 values multiply");
    if (cvm_qm(&s,&r,a+1,CVM_QM_DIV)) PROMISE(same(&s,a,1),"QM31 division undoes multiplication");
    else PROMISE(!(a[1].limb[0] | a[1].limb[1] | a[1].limb[2]),"only zero has no QM31 inverse");
}

/* The batched hash against the plain one, which the other tests pin. */
static void blake(Input *in, const Felt *x)
{
    Felt data[40], out[20], expected;
    const Felt (*pairs)[2];
    CvmMessage messages[20];
    unsigned long seed;
    size_t i, k, n;
    seed = bytes(in,2);
    n = 1+below(in,20);
    for (i = 0; i < 40; ++i) data[i] = i < 4 ? x[i] : narrow(small(mix(&seed)),1+(unsigned)mix(&seed)%64);
    pairs = (const Felt (*)[2])data;
    cvm_blake_pairs(out,pairs,n);
    for (i = 0; i < n; ++i) {
        cvm_blake_felts(&expected,data+2*i,2);
        PROMISE(felt_valid(&expected) && same(&expected,out+i,1),"hash of a pair");
    }
    for (i = 0; i < n; ++i) {
        k = mix(&seed)%40;
        messages[i].data = data+k;
        messages[i].count = mix(&seed)%(41-k);
    }
    cvm_blake_many(out,messages,n);
    for (i = 0; i < n; ++i) {
        cvm_blake_felts(&expected,messages[i].data,messages[i].count);
        PROMISE(same(&expected,out+i,1),"hash of one of many messages");
    }
}

static void modulo(const Felt *x)
{
    Felt w[4][4];
    CvmWord p[6], a[6], b[6], r[6], q[12], t[18], u[18];
    int i, k, op;
    for (k = 0; k < 4; ++k)
        for (i = 0; i < 4; ++i) w[k][i] = narrow(x[(k+i)%4],i > k ? 1 : 96);
    PROMISE(cvm_pack96(p,w[0]) && cvm_pack96(a,w[1]) && cvm_pack96(b,w[2]),"96-bit words fit");
    for (op = 0; op < 2; ++op) {
        i = cvm_mod_eval(op,r,p,a,b);
        if (!i) {
            for (k = 0; k < 6; ++k) PROMISE(!p[k],"only a zero modulus is refused");
            continue;
        }
        PROMISE(less(r,p,6),"a gate gives a reduced value");
        if (op) long_product(t,a,6,b,6);
        else {
            memset(t,0,sizeof t);
            t[6] = plus(t,a,b,6);
        }
        PROMISE(cvm_divrem_n(q,u,t,12,p,6) && !memcmp(u,r,sizeof r),"a gate gives a op b mod p");
        for (k = 0; k < 4; ++k) {
            w[3][k] = small(r[3*(k/2)+k%2]);
            if (k%2) {
                w[3][k].limb[0] = r[3*(k/2)+1] >> 32 | r[3*(k/2)+2] << 32;
                w[3][k].limb[1] = r[3*(k/2)+2] >> 32;
            } else w[3][k].limb[1] = r[3*(k/2)+1] & HALF;
        }
        PROMISE(cvm_mod_check(op,w[0],w[1],w[2],w[3]),"the check accepts the result");
        w[3][0].limb[0] ^= 1;
        PROMISE(cvm_mod_check(op,w[0],w[1],w[2],w[3]) ==
                (p[0] == 1 && !(p[1] | p[2] | p[3] | p[4] | p[5])),
                "the check refuses another result");
    }
}

static void curve(Input *in, Felt *x)
{
    static CvmPedersenTable *pedersen;
    static CvmCurveTable *table;
    static CvmBases *bases;
    static const Felt start[4] = {
        {{0x3d723d8bc943cfcaUL,0xdeacfd9b0d1819e0UL,0x7beced415a40f0c7UL,0x01ef15c18599971bUL}},
        {{0x2873000c36e8dc1fUL,0xde53ecd11abe43a3UL,0xb7be4801df46ec62UL,0x005668060aa49730UL}},
        {{0x551fde4050ca6804UL,0x716b0b1022947733UL,0x00ee1b87eb599f16UL,0x049ee3eba8c16007UL}},
        {{0xd0405d266e10268aUL,0x4e621062c0e056c1UL,0xf346d49d06ea0ed3UL,0x03ca0cfe4b3bc6ddUL}}
    };
    Felt e[5], p[4], r[2], s[2], t[2];
    int ok, i;
    if (!table) {
        pedersen = cvm_pedersen_table_new();
        table = cvm_curve_table_new();
        bases = cvm_bases_new(2);
        PROMISE(pedersen && table && bases,"tables are built");
    }
    PROMISE(cvm_pedersen(r,x) && cvm_pedersen_fast(s,x,pedersen) && same(r,s,1),
            "Pedersen with and without the table");
    ok = felt_sqrt(r,x);
    PROMISE(ok == cvm_sqrt_fast(s,x,table) && (!ok || same(r,s,1)),"square root with the table");
    /* P and Q are m*G plus another point, or not on the curve. */
    for (i = 0; i < 2; ++i) {
        memcpy(t,start+2,sizeof t);
        memcpy(e,t,sizeof t);
        memcpy(e+2,start,2*sizeof *e);
        e[4] = small(below(in,8));
        PROMISE(cvm_ec_op(p+2*i,e),"small multiples exist");
    }
    memcpy(e,p,sizeof p);
    if (!(byte(in) & 15)) e[below(in,4)] = x[1];
    e[4] = x[0];
    memset(r,0,sizeof r);
    memset(s,0,sizeof s);
    for (i = 0; i < 4; ++i) { /* the third use of a base gets its own table */
        ok = cvm_ec_op(r,e);
        PROMISE(ok == cvm_ec_op_fast(s,e,table,bases) && same(r,s,2),"EC_OP with the tables");
    }
    PROMISE(!ok || cvm_on_curve(r),"EC_OP gives a point on the curve");
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    Input in;
    Felt x[4], r[8], s[8];
    int i;
    in.data = data;
    in.left = size;
    i = byte(&in) % 8;
    if (i == 1) {
        integers(&in);
        return 0;
    }
    x[0] = value(&in);
    x[1] = value(&in);
    x[2] = value(&in);
    x[3] = value(&in);
    switch (i) {
    case 0: field(x,x+1); field(x+1,x+2); break;
    case 2: case 3: curve(&in,x); break;
    case 4: hints(x); break;
    case 5: qm31(x); break;
    case 6: blake(&in,x); break;
    default:
        modulo(x);
        for (i = 0; i < 8; ++i) s[i] = narrow(x[i%4],i < 4 ? 200 : 64);
        PROMISE(cvm_poseidon(r,x) && felt_valid(r) && felt_valid(r+1) && felt_valid(r+2),
                "Poseidon gives felts");
        PROMISE(cvm_keccak(r,s),"200-bit words are hashed");
        for (i = 0; i < 8; ++i) {
            s[i] = narrow(r[i],200);
            PROMISE(same(r+i,s+i,1),"Keccak gives 200-bit words");
        }
    }
    return 0;
}
