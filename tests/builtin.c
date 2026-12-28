#include <string.h>
#include <assert.h>
#include "builtin.h"
#include "poseidon.h"

static CvmValue felt(unsigned long n)
{
    CvmValue x = { CVM_FELT, {{{0,0,0,0}}} };
    x.as.f.limb[0] = n;
    return x;
}

static CvmAddr at(long seg, size_t off)
{
    CvmAddr a;
    a.seg=seg;
    a.off=off;
    return a;
}

/* Run past the multi-output cache capacity. The final scan must
 * verify both displaced entries and still-resident outputs. */
static void dense(CvmProgram *p)
{
    const size_t capacity[] = {1,0,17*6,100};
    CvmValue value, expected;
    CvmAddr stop;
    Cvm *v;
    size_t i, key;
    v = cvm_new(p,capacity,4,0);
    assert(v && !cvm_bind(v,2,CVM_POSEIDON) && !cvm_bind(v,3,CVM_RANGE96));
    for (key = 0; key <= 16; key += 16) {
        cvm_reset(v);
        for (i = 0; i < 17; ++i) {
            assert(!cvm_write(v,at(2,6*i),felt(i)));
            assert(!cvm_write(v,at(2,6*i+1),felt(1)));
            assert(!cvm_write(v,at(2,6*i+2),felt(2)));
            assert(!cvm_deduce(v,at(2,6*i+3),&value));
            assert(!cvm_write(v,at(2,6*i+3),value));
            if (key == i) assert(!cvm_deduce(v,at(2,6*i+4),&expected));
        }
        assert(!cvm_validate(v,2,&stop) && stop.off == 17*6);
        expected.as.f.limb[0] ^= 1;
        assert(!cvm_write(v,at(2,6*key+4),expected));
        assert(cvm_validate(v,2,&stop) == CVM_BUILTIN);
    }
    for (i = 0; i < 100; ++i)
        if (i != 73) assert(!cvm_write(v,at(3,i),felt(i)));
    assert(cvm_validate(v,3,&stop) == CVM_MISSING);
    value = felt(0);
    value.as.f.limb[1] = 1UL << 32;
    assert(cvm_write(v,at(3,73),value) == CVM_BUILTIN);
    --value.as.f.limb[1];
    assert(!cvm_write(v,at(3,73),value));
    assert(!cvm_validate(v,3,&stop) && stop.off == 100);
    cvm_free(v);
}

/* Independent Poseidon rows at and around the eight-row boundary.
 * Populate the inputs first, so the first scan has no cached outputs. */
static void poseidon_rows(CvmProgram *p)
{
    static const size_t caps[] = {1,0,25*6};
    static const size_t counts[] = {1,2,3,4,5,6,7,8,9,11,12,13,14,15,16,17,25};
    Cvm *v;
    CvmAddr stop;
    CvmValue x;
    Felt state[3];
    size_t n, rows, i, j;

    v = cvm_new(p,caps,3,0);
    assert(v && !cvm_bind(v,2,CVM_POSEIDON));
    for (n = 0; n < sizeof counts / sizeof counts[0]; ++n) {
        rows = counts[n];
        cvm_reset(v);
        for (i = 0; i < rows; ++i)
            for (j = 0; j < 3; ++j)
                assert(!cvm_write(v,at(2,6*i+j),felt(3*i+j)));
        assert(!cvm_complete(v,2,&stop) && stop.off == rows*6);
        for (i = 0; i < rows; ++i) {
            for (j = 0; j < 3; ++j) state[j] = felt(3*i+j).as.f;
            assert(cvm_poseidon(state,state));
            for (j = 0; j < 3; ++j) {
                x = cvm_read(v,at(2,6*i+3+j));
                assert(x.kind == CVM_FELT && !memcmp(&x.as.f,state+j,sizeof(Felt)));
            }
        }
        assert(!cvm_validate(v,2,&stop) && stop.off == rows*6);
    }
    /* The last output is supplied and wrong. The scalar fallback must
     * fill each preceding hole, stop here and leave the next row alone. */
    for (n = 0; n < 8; ++n) {
        cvm_reset(v);
        for (i = 0; i < 9; ++i)
            for (j = 0; j < 3; ++j)
                assert(!cvm_write(v,at(2,6*i+j),felt(3*i+j)));
        for (j = 0; j < 3; ++j) state[j] = felt(3*n+j).as.f;
        assert(cvm_poseidon(state,state));
        x = felt(0);
        x.as.f = state[2];
        x.as.f.limb[0] ^= 1;
        assert(!cvm_write(v,at(2,6*n+5),x));
        assert(cvm_validate(v,2,&stop) == CVM_BUILTIN);
        assert(!cvm_read(v,at(2,3)).kind);
        assert(cvm_complete(v,2,&stop) == CVM_BUILTIN);
        assert(cvm_read(v,at(2,6*n+4)).kind == CVM_FELT);
        assert(!cvm_read(v,at(2,6*n+9)).kind);
    }
    cvm_free(v);
}

/* All inputs select the same set. Adjacent equal rows test repeated
 * inputs within a batch. Across resets a changed middle limb must
 * invalidate a candidate even when the set index has not changed. */
static void poseidon_sessions(CvmProgram *p)
{
    static const size_t caps[] = {1,0,17*6};
    Cvm *v;
    CvmCache *cache;
    CvmAddr stop;
    CvmValue x;
    Felt state[3];
    size_t n, pass, i, j;

    v = cvm_new(p,caps,3,0);
    assert(v && !cvm_bind(v,2,CVM_POSEIDON));
    for (n = 1; n <= 128; n *= 8) {
        cache = cvm_cache_new(n);
        assert(cache);
        cvm_use_cache(v,cache);
        for (pass = 0; pass < 4; ++pass) {
            cvm_reset(v);
            if (pass == 3) cvm_cache_clear(cache);
            for (i = 0; i < 17; ++i)
                for (j = 0; j < 3; ++j) {
                    x = felt(j);
                    x.as.f.limb[1] = i/2;
                    x.as.f.limb[2] = pass/2;
                    assert(!cvm_write(v,at(2,6*i+j),x));
                }
            assert(!cvm_complete(v,2,&stop) && stop.off == 17*6);
            for (i = 0; i < 17; ++i) {
                for (j = 0; j < 3; ++j) state[j] = cvm_read(v,at(2,6*i+j)).as.f;
                assert(cvm_poseidon(state,state));
                for (j = 0; j < 3; ++j) {
                    x = cvm_read(v,at(2,6*i+j+3));
                    assert(x.kind == CVM_FELT && !memcmp(&x.as.f,state+j,sizeof(Felt)));
                }
            }
            assert(!cvm_validate(v,2,&stop));
        }
        cvm_use_cache(v,NULL);
        cvm_cache_free(cache);
    }
    cvm_free(v);
}

/* Two consecutive indirect writes. A rejected second value leaves
 * exactly one committed step and no speculative range cell. */
static void indirect_range(void)
{
    static const Felt code[] = {
        {{0x400080007fff7ffdUL,0,0,0}}, /* [ap-3] = [[ap-1]+0] */
        {{0x400080017fff7ffeUL,0,0,0}}  /* [ap-2] = [[ap-1]+1] */
    };
    const size_t caps[] = {2,3,2};
    CvmRegs regs = {{0,0},3,3};
    CvmProgram *p = cvm_program(code,2);
    Cvm *v = cvm_new(p,caps,3,0);
    CvmValue ptr = felt(0), x;
    CvmError err;
    int fast, i;
    size_t n, limit;
    ptr.kind = CVM_PTR;
    ptr.as.p = at(2,0);
    assert(v && !cvm_bind(v,2,CVM_RANGE128));
    for (fast = 0; fast < 2; ++fast)
        for (i = 0; i < 4; ++i)
            for (limit = 0; limit <= 2; ++limit) {
                cvm_reset(v);
                cvm_start(v,regs);
                x = felt(~0UL);
                x.as.f.limb[1] = ~0UL;
                assert(!cvm_write(v,at(1,0),x));
                if (i == 1 || i == 2) {
                    x = felt(0);
                    x.as.f.limb[i+1] = 1;
                } else if (i == 3) x = ptr;
                assert(!cvm_write(v,at(1,1),x));
                assert(!cvm_write(v,at(1,2),ptr));
                err = cvm_run(v,limit,NULL,NULL,&n,fast);
                assert(err == (limit == 2 && i ? CVM_BUILTIN : CVM_OK));
                assert(n == (err ? 1 : limit) && cvm_regs(v).pc.off == n);
                assert(cvm_size(v,2) == n);
                assert((cvm_read(v,at(2,1)).kind != CVM_NONE) == (n == 2));
            }
    cvm_free(v);
    cvm_program_free(p);
}

/* Compare lazy single-cell results to the full instance, including
 * both high limbs and a bit just outside the 251-bit input range. */
static void bitwise_cells(const CvmProgram *p)
{
    static const size_t cap[] = {1,4,10};
    Cvm *v = cvm_new(p,cap,3,0);
    CvmValue left = felt(6), right = felt(11), got, full;
    CvmAddr stop;
    size_t i;
    assert(v && !cvm_bind(v,2,CVM_BITWISE));
    left.as.f.limb[1] = left.as.f.limb[2] = ~0UL;
    left.as.f.limb[3] = 1UL << 58;
    right.as.f.limb[2] = 19;
    right.as.f.limb[3] = (1UL << 58) | 1;
    assert(!cvm_write(v,at(2,0),left));
    assert(cvm_deduce(v,at(2,2),&got) == CVM_MISSING);
    assert(!cvm_write(v,at(2,1),right));
    assert(!cvm_complete(v,2,&stop) && stop.off == 5);
    for (i = 2; i < 5; ++i) {
        full = cvm_read(v,at(2,i));
        assert(!cvm_deduce(v,at(2,i),&got));
        assert(got.kind == CVM_FELT && !memcmp(&got.as.f,&full.as.f,sizeof(Felt)));
    }
    left.as.f.limb[3] = 1UL << 59;
    assert(!cvm_write(v,at(2,5),left));
    assert(!cvm_write(v,at(2,6),right));
    for (i = 7; i < 10; ++i)
        assert(cvm_deduce(v,at(2,i),&got) == CVM_BUILTIN);
    cvm_free(v);
}

int main(void)
{
    CvmProgram *p;
    Cvm *v;
    CvmValue x, y;
    CvmAddr stop;
    CvmSignature sig;
    CvmRegs regs = {{0,0},1,1};
    size_t caps[] = {1,20,10,10,10,10,10,10,10,20,4};
    size_t done, i, seg;
    /* [ap] = [[ap-1]+2], ap++ */
    Felt code = {{0x480080027fff8000UL,0,0,0}};
    p = cvm_program(&code,1);
    assert(p);
    bitwise_cells(p);
    indirect_range();
    dense(p);
    poseidon_rows(p);
    poseidon_sessions(p);
    v = cvm_new(p,caps,11,0);
    assert(v && cvm_bind(v,1,CVM_BITWISE) == CVM_ADDRESS);
    assert(!cvm_bind(v,2,CVM_BITWISE));
    assert(!cvm_bind(v,3,CVM_RANGE128));
    assert(!cvm_bind(v,4,CVM_RANGE96));
    assert(!cvm_bind(v,6,CVM_ARENA));
    assert(cvm_bind(v,5,CVM_OUTPUT) == CVM_BUILTIN);
    assert(!cvm_validate(v,6,&stop) && stop.off == 3);
    assert(!cvm_bind(v,7,CVM_POSEIDON));
    assert(!cvm_bind(v,8,CVM_PEDERSEN));
    assert(!cvm_bind(v,9,CVM_KECCAK));

    assert(!cvm_bind(v,10,CVM_ECDSA));
    x = felt(0);
    assert(felt_parse(&x.as.f,"0x1ef15c18599971b7beced415a40f0c7deacfd9b0d1819e03d723d8bc943cfca"));
    assert(felt_parse(&sig.r,"0x411494b501a98abd8262b0da1351e17899a0c4ef23dd2f96fec5ba847310b20"));
    assert(felt_parse(&sig.s,"0x405c3191ab3883ef2b763af35bc5f5d15b3b4e99461d70e84c654a351a7c81b"));
    assert(!cvm_write(v,at(10,0),x));
    assert(!cvm_write(v,at(10,1),felt(2)));
    assert(cvm_validate(v,10,&stop) == CVM_MISSING);
    assert(!cvm_signatures(v,10,&sig,1));
    assert(!cvm_validate(v,10,&stop) && stop.off == 2);
    sig.s = felt(0).as.f;
    assert(cvm_validate(v,10,&stop) == CVM_BUILTIN);

    x = felt(0);
    x.kind = CVM_PTR;
    x.as.p = at(2,0);
    assert(!cvm_write(v,at(1,0),x));
    assert(!cvm_write(v,at(2,0),felt(10)));
    assert(cvm_deduce(v,at(2,3),&y) == CVM_MISSING);
    assert(!cvm_write(v,at(2,1),felt(7)));
    cvm_start(v,regs);
    assert(!cvm_run(v,1,NULL,NULL,&done,1) && done == 1);
    y = cvm_read(v,at(1,1));
    assert(y.kind == CVM_FELT && y.as.f.limb[0] == 2);
    y = cvm_read(v,at(2,2));
    assert(y.kind == CVM_FELT && y.as.f.limb[0] == 2);
    assert(!cvm_validate(v,2,&stop) && stop.off == 5);
    assert(!cvm_deduce(v,at(2,3),&y) && y.as.f.limb[0] == 13);
    assert(!cvm_write(v,at(2,3),felt(1)));
    assert(cvm_validate(v,2,&stop) == CVM_BUILTIN);
    assert(cvm_write(v,at(3,0),x) == CVM_BUILTIN);
    x = felt(0);
    x.as.f.limb[1] = 1UL << 32;
    assert(cvm_write(v,at(4,0),x) == CVM_BUILTIN);
    assert(!cvm_write(v,at(3,1),x));
    assert(cvm_validate(v,3,&stop) == CVM_MISSING);
    assert(!cvm_write(v,at(3,0),felt(0)));
    assert(!cvm_validate(v,3,&stop) && stop.off == 2);
    for (seg = 7; seg <= 9; ++seg) {
        size_t n;
        n = seg == 7 ? 3 : (seg == 8 ? 2 : 8);
        for (i = 0; i < n; ++i) assert(!cvm_write(v,at((long)seg,i),felt(i)));
        assert(!cvm_deduce(v,at((long)seg,n),&y));
        assert(!cvm_write(v,at((long)seg,n),y));
        assert(!cvm_validate(v,(long)seg,&stop));
        assert(stop.off == (seg == 8 ? 3 : n*2));
        if (seg != 8) {
            /* A stored candidate may be cached, but a forged sibling
             * still fails final validation, even on a repeated lookup. */
            assert(!cvm_deduce(v,at((long)seg,n+1),&y));
            y.as.f.limb[0] ^= 1;
            assert(!cvm_write(v,at((long)seg,n+1),y));
            assert(cvm_validate(v,(long)seg,&stop) == CVM_BUILTIN);
            assert(cvm_validate(v,(long)seg,&stop) == CVM_BUILTIN);
        }
    }
    assert(cvm_validate_final(v,2,4,&stop) == CVM_BUILTIN);
    /* An assigned destination is a constraint on a deducible operand,
     * never permission to inject a different result. */
    for (i = 0; i <= 1; ++i) {
        cvm_reset(v);
        cvm_start(v,regs);
        x = felt(0);
        x.kind = CVM_PTR;
        x.as.p = at(2,0);
        assert(!cvm_write(v,at(1,0),x));
        assert(!cvm_write(v,at(2,0),felt(10)));
        assert(!cvm_write(v,at(2,1),felt(7)));
        assert(!cvm_write(v,at(1,1),felt(3)));
        assert(cvm_run(v,1,NULL,NULL,&done,(int)i) == CVM_ASSERT);
        assert(!done && !cvm_regs(v).pc.off && cvm_regs(v).ap == 1);
        assert(!cvm_read(v,at(2,2)).kind && cvm_size(v,2) == 2);
        cvm_reset(v);
        cvm_start(v,regs);
        assert(!cvm_write(v,at(1,0),x));
        assert(!cvm_write(v,at(2,0),felt(10)));
        assert(!cvm_write(v,at(2,1),felt(7)));
        assert(!cvm_write(v,at(1,1),felt(2)));
        cvm_assigned_only(v,1);
        assert(cvm_run(v,1,NULL,NULL,&done,(int)i) == CVM_MISSING);
        assert(!done && !cvm_read(v,at(2,2)).kind);
        cvm_assigned_only(v,0);
        assert(!cvm_run(v,1,NULL,NULL,&done,(int)i) && done == 1);
        y = cvm_read(v,at(2,2));
        assert(y.kind == CVM_FELT && y.as.f.limb[0] == 2);
    }
    cvm_reset(v);
    x = felt(0);
    x.kind = CVM_PTR;
    x.as.p = at(1,0);
    for (seg = 2; seg <= 8; seg += 6) {
        assert(!cvm_write(v,at((long)seg,0),x));
        assert(!cvm_write(v,at((long)seg,1),felt(1)));
        assert(cvm_deduce(v,at((long)seg,2),&y) == CVM_MISSING);
        /* The Rust VM says so: tests/edges, "and no output is read". */
        assert(cvm_validate(v,(long)seg,&stop) == CVM_OK);
    }
    cvm_free(v);
    v = cvm_new(p,caps,11,0);
    assert(v && !cvm_bind(v,2,CVM_OUTPUT));
    assert(!cvm_write(v,at(2,2),x));
    assert(!cvm_validate_final(v,2,3,&stop));
    assert(cvm_validate_final(v,2,2,&stop) == CVM_BUILTIN);
    assert(cvm_validate_final(v,2,4,&stop) == CVM_BUILTIN);
    cvm_free(v);
    cvm_program_free(p);
    return 0;
}
