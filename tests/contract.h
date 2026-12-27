#ifndef TEST_CONTRACT_H
#define TEST_CONTRACT_H
/* Small contracts written in C for the tests of the embedding interface, and
 * a host with a little world to run them in. The programs subtract no gas for
 * their own steps, so every gas number in a test is prices only. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "engine.h"

typedef struct {
    Felt code[4096];
    size_t n;
    CvmHint hints[256];
    size_t hint_count;
    CvmEntry entries[96];
    size_t entry_count;
    size_t cursor;              /* next free cell of the syscall segment */
    size_t gas;                 /* cell with the counter, 0 before a syscall */
    CvmWord spent;              /* what the counter will be lowered by */
    int ports;                  /* builtins of the entry point */
    int lowered;                /* the counter lies right before them */
    size_t trailers[96];        /* words that place() fills in */
    size_t trailer_count;
} Script;

Felt num(CvmWord n);
Felt hex(const char *s);
Felt text(const char *s);       /* a short string as Cairo packs it */
int same(const Felt *a, Felt b);

/* Begin an entry point. */
void entry(Script *s, CvmWord kind, Felt selector);

/* Single instructions: add a word, assert that a cell of the syscall segment
 * is [ap-1], load such a cell, load a constant, load the gas counter. */
void op(Script *s, CvmWord word);
void store_at(Script *s, size_t i);
void load_from(Script *s, size_t i);
void push(Script *s, Felt x);
void counter(Script *s);
/* Lower the counter by n, as compiled code does for its own steps. */
void spend(Script *s, CvmWord n);
/* [ap-1] = pointer to the builtin prices, found as compiled code finds it: a
 * call gives the pc, and the pointer lies behind the return that Starknet adds
 * after the last instruction. Then load the price at off through it. */
void price_pointer(Script *s);
void load_price(Script *s, CvmWord off);

/* Begin the packet of a syscall. */
void ask(Script *s, const char *name);
/* Its next cell: a felt, a pointer into the call's arguments, two of them, or a
 * copy of an earlier cell of the syscall segment. */
void put(Script *s, Felt x);
void word(Script *s, CvmWord x);
void arg(Script *s, CvmWord i);
void args(Script *s, CvmWord a, CvmWord b);
void copy(Script *s, size_t i);
/* Make the syscall. Its packet has size cells and n cells follow gas and flag
 * in its answer. Returns the cell with the gas. */
size_t answer(Script *s, size_t size, size_t n);

/* Hand back a builtin pointer moved by n cells, for all builtins in order,
 * right before leave. */
void hand(Script *s, CvmWord n);

/* End the entry point. Its result is a span of its arguments, a span of the
 * syscall segment, or the span whose two pointers lie there at a. */
enum { ARGS, SYSTEM, SPAN };
void leave(Script *s, int flag, int from, CvmWord a, CvmWord b);

/* ---- The world --------------------------------------------------------- */

#define PLACES 8
typedef struct {
    CvmEngine *engine;
    CvmWorker *worker;
    CvmClass *classes[PLACES];  /* class i has hash 100+i */
    CvmWord metering[PLACES];
    CvmWord shown[PLACES];      /* CVM_SHOW_ flags of the class */
    int placed[PLACES];         /* class of the contract at address 1+i, or -1 */
    CvmCallbacks host;
    CvmBlockInfo block;         /* the call has these two, tests change them */
    CvmTxInfo info;
    CvmRequest call;
    CvmReceipt r;
    int code;                   /* what every callback answers */
    size_t asked[8];            /* questions, in the order of CvmCallbacks */
    Felt pool[16];              /* arguments 0 to 15 */
    size_t witnesses;
    size_t infos;               /* answers to GetExecutionInfo, all checked */
    CvmTxInfo meta[8];          /* what each MetaTxV0 should show, in order */
    Felt signatures[8][16];
    size_t metas;
    int (*look)(void *world, const CvmWitness *seen);
} World;

void open_world(World *w, const CvmLimits *limits);
void close_world(World *w);
/* Compile s as class 100+i and put contract 1+i there. */
void place(World *w, int i, Script *s);
/* Call contract 1+i. */
CvmStatus run(World *w, int i, Felt selector);
/* Print what is needed to understand a failed expectation. */
int is(const World *w, CvmStatus status, CvmReason reason);
#endif
