/* Independent nested-call check. Runs the same production state transition
 * kernels as bench/contracts/routes.c with no substituted function bodies. */
#include <assert.h>
#include <route_journal.h>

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

static void gas(void)
{
    size_t words = nondet_word();
    unsigned long req = nondet_word(), raw = 0, left = nondet_word();
    int stage;
    __CPROVER_assume(words <= 96);
    assert(message_debit(words) == (127+6*words)*100+70-10000);
    stage = route_budget(req,&raw);
    if (req < 91360) {
        if (req < 81360) assert(!stage && raw == req);
        else assert(stage == 1 && raw == req-81360);
        return;
    }
    assert(stage == 2 && raw == req-91360);
    assert(valid_counter(raw,left) == (left <= req-81360));
}

static void scenario(size_t i, size_t j, int p, int q)
{
    Bucket cells[2] = {0};
    Undo undo[4] = {0};
    size_t n = 0, e = 0, s = 1, r = 2, w = 8, k = 0, count = 0;
    Mark middle, inner;
    Felt first = symbolic(), second = symbolic(), third = symbolic();
    int panic;
    journal_store(cells,undo,&n,0,&first);
    assert(reserve_item(&e,4,&k) && k == 0);
    assert(reserve_item(&s,4,&k) && k == 1);
    assert(reserve_item(&r,5,&k) && k == 2);
    w += 2;
    middle = checkpoint(n,e,r,w,s);
    journal_store(cells,undo,&n,i,&second);
    assert(reserve_item(&e,4,&k) && k == 1);
    assert(reserve_item(&s,4,&k) && k == 2);
    assert(reserve_item(&r,5,&k) && k == 3);
    w += 2;
    inner = checkpoint(n,e,r,w,s);
    journal_store(cells,undo,&n,j,&third);
    assert(reserve_item(&e,4,&k) && k == 2);
    assert(reserve_item(&s,4,&k) && k == 3);
    assert(reserve_item(&r,5,&k) && k == 4);
    w += 2;
    panic = p;
    count = p;
    assert(catch_child(p,&panic,&count,inner,cells,undo,&n,&e,&r,&w,&s)==p);
    assert(!panic && !count);
    panic = q;
    count = q;
    assert(catch_child(q,&panic,&count,middle,cells,undo,&n,&e,&r,&w,&s)==q);
    assert(!panic && !count);
    assert(cells[0].used && same_felt(cells[0].slot.value,
           !p && !q && !j ? third : !q && !i ? second : first));
    assert(cells[1].used == (!q && (i || (!p && j))));
    if (cells[1].used) assert(same_felt(cells[1].slot.value,(!p && j) ? third : second));
    assert(n == (q ? 1 : p ? 2 : 3));
    assert(e == n && s == n+1 && r == n+2 && w == 8+2*n);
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
