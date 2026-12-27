/* Independent nested-call check. Runs the functions that src/state.c and
 * src/call.c use, with no substituted bodies. */
#include <assert.h>
#include <journal.h>
#include <gas.h>

extern unsigned long nondet_word(void);

static Felt symbolic(void)
{
    Felt x;
    x.limb[0] = nondet_word(); x.limb[1] = nondet_word();
    x.limb[2] = nondet_word(); x.limb[3] = nondet_word();
    return x;
}

static int same_felt(Felt a, Felt b)
{
    return a.limb[0] == b.limb[0] && a.limb[1] == b.limb[1] &&
           a.limb[2] == b.limb[2] && a.limb[3] == b.limb[3];
}

/* The prices are those of SendMessageToL1 and CallContract in Starknet 0.14.4. */
static void gas(void)
{
    unsigned long words = nondet_word();
    unsigned long req = nondet_word(), raw, left = nondet_word();
    __CPROVER_assume(words <= 96);
    assert(syscall_debit(12770,600,10000,words) == (127+6*words)*100+70-10000);
    raw = req;
    if (!charge(&raw,81360)) {
        assert(req < 81360 && raw == req);
        return;
    }
    assert(req >= 81360 && raw == req-81360);
    if (!charge(&raw,10000)) {
        assert(req < 91360 && raw == req-81360);
        return;
    }
    assert(req >= 91360 && raw == req-91360);
    assert(valid_counter(raw,10000,left) == (left <= req-81360));
}

static void scenario(size_t i, size_t j, int p, int q)
{
    Bucket cells[2] = {0};
    Undo undo[4] = {0};
    size_t n = 0, e = 0, s = 1, k = 0;
    Mark middle, inner;
    Felt first = symbolic(), second = symbolic(), third = symbolic();
    journal_store(cells,undo,&n,0,&first);
    assert(reserve_item(&e,4,&k) && k == 0);
    assert(reserve_item(&s,4,&k) && k == 1);
    middle = checkpoint(n,e,s);
    journal_store(cells,undo,&n,i,&second);
    assert(reserve_item(&e,4,&k) && k == 1);
    assert(reserve_item(&s,4,&k) && k == 2);
    inner = checkpoint(n,e,s);
    journal_store(cells,undo,&n,j,&third);
    assert(reserve_item(&e,4,&k) && k == 2);
    assert(reserve_item(&s,4,&k) && k == 3);
    assert(!reserve_item(&s,4,&k) && k == 3 && s == 4);
    assert(close_call(p,inner,cells,undo,&n,&e,&s) == p);
    assert(close_call(q,middle,cells,undo,&n,&e,&s) == q);
    assert(cells[0].used && same_felt(cells[0].slot.value,
           !p && !q && !j ? third : !q && !i ? second : first));
    assert(cells[1].used == (!q && (i || (!p && j))));
    if (cells[1].used) assert(same_felt(cells[1].slot.value,(!p && j) ? third : second));
    assert(n == (q ? 1 : p ? 2 : 3));
    assert(e == n && s == n+1);
}

/* Split all four alias cases and all four combinations of exits before
 * symbolic execution. The full payloads, gas words and length remain
 * symbolic on each path. */
void nested(void)
{
    gas();
    scenario(0,0,0,0);
    scenario(0,0,0,1);
    scenario(0,0,1,0);
    scenario(0,0,1,1);
    scenario(0,1,0,0);
    scenario(0,1,0,1);
    scenario(0,1,1,0);
    scenario(0,1,1,1);
    scenario(1,0,0,0);
    scenario(1,0,0,1);
    scenario(1,0,1,0);
    scenario(1,0,1,1);
    scenario(1,1,0,0);
    scenario(1,1,0,1);
    scenario(1,1,1,0);
    scenario(1,1,1,1);
}
