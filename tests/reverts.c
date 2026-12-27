/* Boundary vectors for Cairo1RevertSummary inside ErrorStack. Provide
 * just the call records to exercise very deep and ambiguous trees
 * independently of the engine's limits on segments, gas and steps. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "revert_text.h"

struct CvmWorker { CvmCall frames[128]; size_t n; };
static CvmWorker tree;
static CvmRequest request;
static CvmReceipt receipt;
static Felt words[1024];
static char text[16384];

const CvmCall *cvm_call_at(const CvmWorker *w, size_t i)
{
    return i < w->n ? w->frames+i : NULL;
}

const CvmFault *cvm_worker_fault(const CvmWorker *w)
{
    (void)w;
    return NULL;
}

/* Each parent appends ENTRYPOINT_FAILED to its child's panic. */
static void chain(size_t depth, size_t count)
{
    static const Felt failed = {{0x545f4641494c4544UL, 0x4e545259504f494eUL, 0x45, 0}};
    size_t i;
    tree.n = depth;
    receipt.calls = depth;
    for (i = 0; i < depth; ++i) {
        CvmCall *c = tree.frames+i;
        c->parent = i ? i-1 : CVM_NO_CALL;
        c->depth = i+1;
        c->selector.limb[0] = i+1;
        c->kind = CVM_EXTERNAL;
        c->result = words;
        c->result_count = count+depth-i-1;
        c->status = CVM_PANICKED;
        words[count+i] = failed;
    }
}

/* ByteArray of n copies of 'a'. */
static size_t string(size_t n)
{
    static const Felt mark = {{0xd6438b1c57c879a3UL, 0x45e93d7110e81aa2UL,
                               0x5916b2a2ca68501aUL, 0x46a6158a16a947eUL}};
    size_t i;
    memset(words,0,sizeof words);
    words[0] = mark;
    words[1].limb[0] = n/31;
    for (i = 0; i < n; ++i)
        words[2+i/31].limb[i%31/8] |= 0x61UL << (i%31%8*8);
    words[3+n/31].limb[0] = n%31;
    return 4+n/31;
}

/* The lengths and Adler-32 checksums are from blockifier 0.21.0-rc.1,
 * ErrorStack::to_string with a CallContract entry point and its execution
 * summary. Each selector is the depth starting at 1. All hashes and
 * addresses are zero. Check every byte, including the final newline. */
static void verify(size_t depth, size_t count, size_t length, unsigned long expected)
{
    unsigned long a = 1, b = 0;
    size_t i;
    chain(depth,count);
    assert(revert_text(text,sizeof text,&tree,&request,&receipt,1) == length);
    assert(strlen(text) == length);
    for (i = 0; i < length; ++i) {
        a = (a+(unsigned char)text[i])%65521;
        b = (b+a)%65521;
    }
    assert((b<<16 | a) == expected);
}

int main(void)
{
    static const Felt beef = {{0xbeefbeefbeefbeefUL, 0xbeefbeefbeefbeefUL, 0, 0}};
    size_t i, count;
    request.kind = CVM_EXTERNAL;
    request.mode = CVM_EXECUTE;
    receipt.status = CVM_PANICKED;
    words[0] = beef;
    verify(1,1,646,0x5ec7a39fUL);
    verify(56,1,15041,0x7332897cUL);
    verify(57,1,15041,0xc8b488a7UL);
    verify(124,1,15041,0xcfe888d5UL);
    for (i = 0; i < 500; ++i) words[i] = beef;
    verify(1,500,15041,0x54ade54aUL);
    verify(28,375,15041,0xe697233cUL);

    /* Exact separator boundary, outer cap plus slack, frame omission,
     * then clipping the failure reason itself. */
    verify(60,string(174),15041,0x5d449be5UL);
    verify(2,string(14256),15134,0xcaa0ee09UL);
    verify(2,string(14257),15041,0xf7a6c8d7UL);
    verify(2,string(14427),15041,0xf7a6c8d7UL);
    verify(2,string(14428),14779,0x5b1db65aUL);
    verify(2,string(14961),15041,0xcd7917baUL);
    verify(2,string(14962),15041,0xcda917eaUL);
    count = string(19000);
    verify(2,count,15041,0xcda917eaUL);
    words[count-1].limb[0] = 32; /* Malformed after the clipping point. */
    verify(2,count,15041,0xa1a4ef02UL);
    count = string(19000);
    words[count].limb[0] = 3; /* Parenthesize even if the next item is clipped. */
    verify(2,count+1,15041,0x054517b1UL);

    /* Two children returned identical failure words. No unique cause. */
    words[0] = beef;
    chain(2,1);
    tree.frames[2] = tree.frames[1];
    tree.n = receipt.calls = 3;
    assert(revert_text(text,sizeof text,&tree,&request,&receipt,1));
    assert(!strstr(text,"Error in contract") && strstr(text,"ENTRYPOINT_FAILED"));
    text[8] = 'x';
    assert(!revert_text(text,8,&tree,&request,&receipt,1) && text[8] == 'x');
    /* Validation errors display raw words for invalid retdata and for a
     * failed Cairo 0 call. Only a Cairo 1 panic includes a frame. */
    words[0].limb[0] = 1;
    words[0].limb[1] = 0;
    memset(words+1,0,2*sizeof *words);
    words[2].limb[0] = 255;
    chain(1,3);
    assert(validation_text(text,sizeof text,&tree,1));
    assert(!strcmp(text,"Cairo0 validate error with retdata: Retdata([0x1, 0x0, 0xff])"));
    assert(validation_text(text,sizeof text,&tree,0));
    assert(strstr(text,"(0x1, 0x0 (''), 0xff).\n"));
    tree.frames[0].status = CVM_RETURNED;
    assert(!validation_text(text,sizeof text,&tree,1));
    assert(validation_text(text,sizeof text,&tree,0));
    assert(!strcmp(text,"The `validate` entry point should return `VALID`. Got Retdata([0x1, 0x0, 0xff])."));
    puts("Panic data, ambiguous frames and both stack trace limits match Blockifier");
    return 0;
}
