/* See shown.h. */
#include <string.h>
#include "shown.h"

/* Name, cells between the gas and the answer, cells after gas and flag. A
 * failed syscall answers with two cells instead. */
static const struct { const char *name; int in, out; } syscalls[] = {
    {"CallContract",4,2}, {"Deploy",5,3}, {"EmitEvent",4,0}, {"GetBlockHash",1,1},
    {"GetClassHashAt",1,1}, {"GetExecutionInfo",0,1}, {"Keccak",2,2}, {"LibraryCall",4,2},
    {"MetaTxV0",6,2}, {"ReplaceClass",1,0}, {"Secp256k1Add",2,1},
    {"Secp256k1GetPointFromX",3,2}, {"Secp256k1GetXy",1,4}, {"Secp256k1Mul",3,1},
    {"Secp256k1New",4,2}, {"Secp256r1Add",2,1}, {"Secp256r1GetPointFromX",3,2},
    {"Secp256r1GetXy",1,4}, {"Secp256r1Mul",3,1}, {"Secp256r1New",4,2},
    {"SendMessageToL1",3,0}, {"Sha256ProcessBlock",2,1}, {"Sha512ProcessBlock",2,1},
    {"StorageRead",2,1}, {"StorageWrite",3,0}
};

static CvmValue at(const CvmWitness *w, CvmAddr a)
{
    return cvm_read(w->memory,a);
}

static CvmAddr plus(CvmAddr a, size_t n) { a.off += n; return a; }

static int felt(const CvmWitness *w, CvmAddr a, const Felt *x)
{
    CvmValue v;
    v = at(w,a);
    return v.kind == CVM_FELT && !memcmp(&v.as.f,x,sizeof *x);
}

static int word(const CvmWitness *w, CvmAddr a, CvmWord n)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = n;
    return felt(w,a,&x);
}

static int pointer(const CvmWitness *w, CvmAddr a, CvmAddr *to)
{
    CvmValue v;
    v = at(w,a);
    *to = v.as.p;
    return v.kind == CVM_PTR;
}

/* A span of felts, also of n/3 bounds with three felts each. */
static int span(const CvmWitness *w, CvmAddr a, const Felt *x, size_t n)
{
    CvmAddr from, to;
    size_t i;
    if (!pointer(w,a,&from) || !pointer(w,plus(a,1),&to) || from.seg != to.seg ||
        to.off != from.off+n) return 0;
    for (i = 0; i < n; ++i) if (!felt(w,plus(from,i),x+i)) return 0;
    return 1;
}

#define WANT(name,test) if (!(test)) return name;

static const char *info(const CvmWitness *w, CvmAddr p, const CvmBlockInfo *block,
                        const CvmTxInfo *tx, const CvmCall *call)
{
    CvmAddr b, t;
    Felt bounds[64*3];
    size_t i;
    WANT("block",pointer(w,p,&b))
    WANT("block number",word(w,b,block->number))
    WANT("block timestamp",word(w,plus(b,1),block->timestamp))
    WANT("sequencer",felt(w,plus(b,2),&block->sequencer))
    WANT("transaction",pointer(w,plus(p,1),&t))
    WANT("version",felt(w,t,&tx->version))
    WANT("account",felt(w,plus(t,1),&tx->account))
    WANT("max fee",felt(w,plus(t,2),&tx->max_fee))
    WANT("signature",span(w,plus(t,3),tx->signature,tx->signature_count))
    WANT("hash",felt(w,plus(t,5),&tx->hash))
    WANT("chain id",felt(w,plus(t,6),&tx->chain_id))
    WANT("nonce",felt(w,plus(t,7),&tx->nonce))
    if (tx->bounds) {
        WANT("fewer bounds",tx->bound_count <= 64)
        for (i = 0; i < tx->bound_count; ++i) {
            bounds[3*i] = tx->bounds[i].resource;
            bounds[3*i+1] = tx->bounds[i].max_amount;
            bounds[3*i+2] = tx->bounds[i].max_price;
        }
        WANT("bounds",span(w,plus(t,8),bounds,3*tx->bound_count))
        WANT("tip",felt(w,plus(t,10),&tx->tip))
        WANT("paymaster",span(w,plus(t,11),tx->paymaster,tx->paymaster_count))
        WANT("nonce mode",felt(w,plus(t,13),&tx->nonce_da_mode))
        WANT("fee mode",felt(w,plus(t,14),&tx->fee_da_mode))
        WANT("deployment",span(w,plus(t,15),tx->deployment,tx->deployment_count))
        WANT("proof facts",span(w,plus(t,17),tx->proof_facts,tx->proof_fact_count))
    } else for (i = 8; i < 19; ++i) WANT("zeros of an old transaction",word(w,plus(t,i),0))
    WANT("caller",felt(w,plus(p,2),&call->caller))
    WANT("contract",felt(w,plus(p,3),&call->contract))
    WANT("selector",felt(w,plus(p,4),&call->selector))
    return NULL;
}

/* The syscall a packet asks for, or -1. */
static int which(const CvmWitness *w, CvmAddr a)
{
    unsigned char text[32];
    CvmValue v;
    size_t i, k, n;
    v = at(w,a);
    if (v.kind != CVM_FELT) return -1;
    for (i = 0; i < 32; ++i) text[31-i] = (unsigned char)(v.as.f.limb[i/8] >> i%8*8);
    for (k = 0; k < sizeof syscalls/sizeof *syscalls; ++k) {
        n = strlen(syscalls[k].name);
        for (i = 0; i < 32-n && !text[i]; ++i) {}
        if (i == 32-n && !memcmp(text+i,syscalls[k].name,n)) return (int)k;
    }
    return -1;
}

const char *shown(const CvmWitness *seen, const CvmBlockInfo *block, const CvmTxInfo *tx,
                  const CvmCall *call, size_t *asked)
{
    CvmAddr a, p;
    const char *wrong;
    int k;
    /* The first cells of the stack: builtins, gas, syscalls. */
    a.seg = 1;
    a.off = 0;
    while (pointer(seen,a,&p)) ++a.off;
    if (!pointer(seen,plus(a,1),&p)) return NULL;
    while ((k = which(seen,p)) >= 0) {
        p.off += 2+(size_t)syscalls[k].in;
        if (!at(seen,p).kind) return NULL;          /* the call stopped here */
        if (word(seen,plus(p,1),1)) {
            p.off += 4;
            continue;
        }
        if (!strcmp(syscalls[k].name,"GetExecutionInfo")) {
            ++*asked;
            if (!block || !tx) return "an answer without a block or a transaction";
            if (!pointer(seen,plus(p,2),&a)) return "answer";
            wrong = info(seen,a,block,tx,call);
            if (wrong) return wrong;
        }
        p.off += 2+(size_t)syscalls[k].out;
    }
    return NULL;
}
