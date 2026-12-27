/* See revert_text.h. The words are those of Starknet's stack_trace.rs. */
#include "revert_text.h"
#include <string.h>

#define MOST 15000              /* characters. Longer texts lose their middle */

typedef struct {
    char *out;
    size_t size, n;
    int bad;                    /* does not fit, or cannot be said */
} Text;

static void put_n(Text *t, const char *s, size_t n)
{
    if (t->bad) return;
    if (n >= t->size-t->n) {
        /* A clipped panic reason still needs its exact prefix. */
        n = t->size-t->n-1;
        t->bad = 1;
    }
    memcpy(t->out+t->n,s,n);
    t->n += n;
    t->out[t->n] = 0;
}

static void put(Text *t, const char *s) { put_n(t,s,strlen(s)); }

/* The last n hexadecimal digits of x. */
static void put_digits(Text *t, CvmWord x, int n)
{
    char c;
    while (n--) {
        c = "0123456789abcdef"[x >> 4*n & 15];
        put_n(t,&c,1);
    }
}

/* All 64 digits. */
static void put_hash(Text *t, const Felt *x)
{
    int i;
    put(t,"0x");
    for (i = 3; i >= 0; --i) put_digits(t,x->limb[i],16);
}

static void put_decimal(Text *t, Felt x)
{
    char s[80];
    CvmWord part, rest;
    size_t at;
    int i;
    at = sizeof s;
    do {                                /* divide by 10, 32 bits at a time */
        rest = 0;
        for (i = 7; i >= 0; --i) {
            part = rest << 32 | (x.limb[i/2] >> i%2*32 & 0xffffffffUL);
            x.limb[i/2] &= ~(0xffffffffUL << i%2*32);
            x.limb[i/2] |= part/10 << i%2*32;
            rest = part%10;
        }
        s[--at] = (char)('0'+rest);
    } while (x.limb[0] | x.limb[1] | x.limb[2] | x.limb[3]);
    put_n(t,s+at,sizeof s-at);
}

static void put_word(Text *t, CvmWord x)
{
    Felt wide;
    memset(&wide,0,sizeof wide);
    wide.limb[0] = x;
    put_decimal(t,wide);
}

static int same(const Felt *a, const Felt *b) { return !memcmp(a,b,sizeof *a); }

/* Byte i of a felt, the last one is number 0. */
static unsigned byte(const Felt *x, size_t i) { return (unsigned)(x->limb[i/8] >> i%8*8 & 255); }

static size_t bytes(const Felt *x)
{
    size_t n;
    for (n = 32; n && !byte(x,n-1); --n) {}
    return n;
}

static int printable(unsigned c) { return (c > 32 && c < 127) || (c && strchr(" \t\n\f\r",(int)c)); }

/* A felt in hexadecimal, and as text if it is one: letters, then only zeros. */
static void put_felt(Text *t, const Felt *x)
{
    char s[FELT_HEX_SIZE], letters[33];
    size_t i, n;
    felt_hex(s,x);
    put(t,s);
    n = 0;
    for (i = bytes(x); i && byte(x,i-1); --i) {
        if (!printable(byte(x,i-1))) return;
        letters[n++] = (char)byte(x,i-1);
    }
    while (i) if (byte(x,--i)) return;
    put(t," ('");
    put_n(t,letters,n);
    put(t,"')");
}

/* The next n letters of a byte array. */
static int put_letters(Text *t, const Felt *x, size_t n)
{
    char letter;
    unsigned c;
    if (n > 31 || bytes(x) > n) return 0;
    if (t->bad) return 1; /* Validate the rest of a clipped array without formatting it. */
    while (n--) {
        c = byte(x,n);
        letter = (char)c;
        if (printable(c)) put_n(t,&letter,1);
        else if (!c) put(t,"\\0");
        else {
            put(t,"\\x");
            put_digits(t,c,2);
        }
    }
    return 1;
}

/* A string that Cairo wrote as a byte array: a mark, the number of words of 31
 * letters, these words, the rest and its length. Returns the felts that it
 * takes, or 0 if it is none. */
static size_t put_string(Text *t, const Felt *x, size_t n)
{
    static const Felt mark = {{0xd6438b1c57c879a3UL, 0x45e93d7110e81aa2UL,
                               0x5916b2a2ca68501aUL, 0x46a6158a16a947eUL}};
    size_t i, words, start;
    if (n < 4 || !same(x,&mark) || bytes(x+1) > 8 || x[1].limb[0] > n-4) return 0;
    words = x[1].limb[0];
    if (bytes(x+words+3) > 1) return 0;
    start = t->n;
    put(t,"\"");
    for (i = 0; i <= words; ++i)
        if (!put_letters(t,x+2+i,i < words ? 31 : x[words+3].limb[0])) {
            /* A malformed array is a sequence of ordinary felts, even
             * when the invalid word comes after the clipping point. */
            t->n = start;
            t->bad = 0;
            return 0;
        }
    put(t,"\"");
    return words+4;
}

/* The words of a panic. One item stands alone, several are a list. */
static void put_words(Text *t, const Felt *x, size_t n)
{
    size_t start, items, used;
    start = t->n;
    put(t,"(");
    for (items = 0; n && !t->bad; ++items, x += used, n -= used) {
        if (items) put(t,", ");
        if (t->bad) break;
        used = put_string(t,x,n);
        if (!used) {
            put_felt(t,x);
            used = 1;
        }
    }
    if (items == 1 && !n) {
        --t->n;
        memmove(t->out+start,t->out+start+1,t->n-start);
        t->out[t->n] = 0;
    } else put(t,")");
}

/* What was called. selector is NULL for one that nobody could find. */
static void put_place(Text *t, const Felt *contract, const Felt *class_hash,
                      const Felt *selector)
{
    put(t," (contract address: ");
    put_hash(t,contract);
    put(t,", class hash: ");
    put_hash(t,class_hash);
    put(t,", selector: ");
    if (selector) put_hash(t,selector);
    else put(t,"UNKNOWN");
    put(t,"):");
}

static void put_call(Text *t, CvmWord number, const CvmRefused *c)
{
    static const Felt none = {{0,0,0,0}};
    put_word(t,number);
    put(t,c->kind == CVM_CONSTRUCTOR ? ": Error in the contract class constructor" :
        c->via == CVM_SYS_LIBRARY_CALL || c->via == CVM_SYS_LIBRARY_CALL_L1_HANDLER ||
        c->via == CVM_SYS_DELEGATE_CALL || c->via == CVM_SYS_DELEGATE_L1_HANDLER ? ": Error in a library call" :
        ": Error in the called contract");
    put_place(t,&c->contract,&c->class_hash,
              c->kind == CVM_CONSTRUCTOR && same(&c->selector,&none) ? NULL : &c->selector);
}

static CvmRefused name_of(const CvmCall *c)
{
    CvmRefused x;
    x.kind = c->kind;
    x.via = c->via;
    x.contract = c->contract;
    x.class_hash = c->class_hash;
    x.selector = c->selector;
    return x;
}

/* The call below call i that failed with the words that i passed on, if it is
 * the only one. Otherwise CVM_NO_CALL. */
static size_t cause(const CvmWorker *w, size_t i)
{
    const CvmCall *up, *c;
    size_t k, found;
    found = CVM_NO_CALL;
    up = cvm_call_at(w,i);
    for (k = i+1; (c = cvm_call_at(w,k)) != NULL; ++k)
        if (c->parent == i && c->status == CVM_PANICKED && c->result_count+1 == up->result_count &&
            (!c->result_count || !memcmp(c->result,up->result,c->result_count*sizeof(Felt)))) {
            if (found != CVM_NO_CALL) return CVM_NO_CALL;
            found = k;
        }
    return found;
}

/* Each frame has three fixed-width hashes and ends in a newline. */
#define FRAME_SIZE (sizeof("Error in contract (contract address: , class hash: , selector: ):\n")-1+3*66)

static void put_frame(Text *t, const CvmCall *c)
{
    put(t,"Error in contract");
    put_place(t,&c->contract,&c->class_hash,&c->selector);
    put(t,"\n");
}

/* Cairo1RevertSummary first prioritizes the words, then removes frames
 * immediately above the last one. The outer ErrorStack has a different
 * truncation rule. Bound all scratch space independently of call depth
 * and retdata length. All letters emitted by put_words are ASCII. */
static void put_panic(Text *t, const CvmWorker *w, size_t first, int validate)
{
    static const Felt failed = {{0x545f4641494c4544UL, 0x4e545259504f494eUL, 0x45, 0}};
    static const char gap[] = "\n...";
    const CvmCall *c, *frames[MOST/FRAME_SIZE];
    char reason[MOST+2]; /* Allow for a tentative opening parenthesis. */
    Text words;
    size_t i, n, begin, length, keep;
    if (t->bad) return;
    n = 0;
    for (i = first;; i = cause(w,i)) {
        if (i == CVM_NO_CALL) {         /* nobody knows whose words these are */
            c = cvm_call_at(w,first);
            n = 0;
            break;
        }
        c = cvm_call_at(w,i);
        if (n < MOST/FRAME_SIZE) frames[n] = c;
        ++n;
        if (!c->result_count || !same(c->result+c->result_count-1,&failed)) break;
    }
    words.out = reason;
    words.size = sizeof reason;
    words.n = 0;
    words.bad = 0;
    put_words(&words,c->result,c->result_count);
    begin = t->n;
    put(t,validate ? "The `validate` entry point panicked with:\n" :
        "Execution failed. Failure reason:\n");
    if (t->bad) return;
    length = t->n-begin+words.n+2; /* The normal tail is ".\n". */
    if (length+1 >= MOST-2*FRAME_SIZE-sizeof gap) {
        /* Without frames the tail occupies its own line. */
        if (length+1 > MOST) {
            put_n(t,reason,MOST-(t->n-begin)-(sizeof gap-1));
            put(t,gap);
            return;
        }
        put_n(t,reason,words.n);
        put(t,"\n.\n");
        return;
    }
    if (n <= (MOST-length)/FRAME_SIZE) {
        for (i = 0; i < n; ++i) put_frame(t,frames[i]);
    } else {
        keep = (MOST-length-(sizeof gap-1))/FRAME_SIZE;
        for (i = 0; i+1 < keep; ++i) put_frame(t,frames[i]);
        put(t,gap);
        put(t,"\n");
        put_frame(t,c);
    }
    put_n(t,reason,words.n);
    put(t,".\n");
    /* Joining the separator and the last frame adds a newline that the
     * frame-count calculation does not include. */
    if (!t->bad && t->n-begin > MOST) {
        t->n = begin+MOST-(sizeof gap-1);
        put(t,gap);
    }
}

/* Account validation checks the returned CallInfo directly. A panic and
 * invalid retdata bypass the transaction execution error stack. */
size_t validation_text(char *out, size_t size, const CvmWorker *w, int legacy)
{
    const CvmCall *c;
    char hex[FELT_HEX_SIZE];
    size_t i;
    Text t;
    if (!size || !(c = cvm_call_at(w,0))) return 0;
    t.out = out;
    t.size = size;
    t.n = 0;
    t.bad = 0;
    if (!legacy && c->status == CVM_PANICKED) put_panic(&t,w,0,1);
    else {
        if (legacy ? c->status != CVM_PANICKED : c->status != CVM_RETURNED) return 0;
        put(&t,legacy ? "Cairo0 validate error with retdata: Retdata([" :
            "The `validate` entry point should return `VALID`. Got Retdata([");
        for (i = 0; i < c->result_count && !t.bad; ++i) {
            if (i) put(&t,", ");
            felt_hex(hex,c->result+i);
            put(&t,hex);
        }
        put(&t,legacy ? "])" : "]).");
    }
    return t.bad ? 0 : t.n;
}

/* What one of the three limits of events has to say. */
static void put_event(Text *t, const CvmFailure *f, const CvmRules *rules)
{
    static const struct { const char *rule, *name, *what; } limits[] = {
        {"rules.max_event_keys", "keys length", "keys length"},
        {"rules.max_event_data", "data length", "data length"},
        {"rules.max_events", "number of events", "number events"}};
    CvmWord most[3];
    int i;
    most[0] = rules->max_event_keys;
    most[1] = rules->max_event_data;
    most[2] = rules->max_events;
    for (i = 0; strcmp(f->field,limits[i].rule); ++i) {}
    put(t,"Exceeded the maximum ");
    put(t,limits[i].name);
    put(t,", ");
    put(t,limits[i].what);
    put(t,": ");
    put_word(t,f->value.limb[0]);
    put(t,", max ");
    put(t,limits[i].what);
    put(t,": ");
    put_word(t,most[i]);
    put(t,".");
}

/* The syscalls that validation forbids, as Starknet calls them here. */
static void put_forbidden(Text *t, const Felt *syscall)
{
    static const struct { const char *selector, *name; } names[] = {
        {"0x43616c6c436f6e7472616374", "call_contract"},
        {"0x4465706c6f79", "deploy"},
        {"0x476574426c6f636b48617368", "get_block_hash on recent blocks"},
        {"0x476574436c617373486173684174", "get_class_hash_at"},
        {"0x4d65746154785630", "meta_tx_v0"}};
    char s[FELT_HEX_SIZE];
    size_t i;
    felt_hex(s,syscall);
    for (i = 0; i < sizeof names/sizeof *names; ++i) if (!strcmp(s,names[i].selector)) {
        put(t,"Unauthorized syscall ");
        put(t,names[i].name);
        put(t," in execution mode Validate.");
        return;
    }
    t->bad = 1;
}

static void put_operand(Text *t, const CvmFault *d, size_t i)
{
    if (d->segment[i] >= 0) {
        put_word(t,(CvmWord)d->segment[i]);
        put(t,":");
    }
    put_decimal(t,d->value[i]);
}

static void put_instruction(Text *t, const CvmFault *d)
{
    switch (d->kind) {
    case CVM_FAULT_ASSERT: put(t,"An ASSERT_EQ instruction failed: "); break;
    case CVM_FAULT_RETURN_PC: put(t,"Call failed to write return-pc (inconsistent op0): "); break;
    case CVM_FAULT_RETURN_FP: put(t,"Call failed to write return-fp (inconsistent dst): "); break;
    case CVM_FAULT_MUL:
        put(t,"Failed to compute Res.MUL: Could not complete computation of non pure values ");
        put_operand(t,d,0);
        put(t," * ");
        put_operand(t,d,1);
        put(t,"\n");
        return;
    case CVM_FAULT_OP0: case CVM_FAULT_OP1:
        put(t,"Couldn't compute operand ");
        put(t,d->kind == CVM_FAULT_OP0 ? "op0" : "op1");
        put(t,". Unknown value for memory cell ");
        put_operand(t,d,0);
        put(t,"\n");
        return;
    case CVM_FAULT_DST: put(t,"Couldn't get or load dst\n"); return;
    case CVM_FAULT_DEREF: put(t,"op0 must be known in double dereference\n"); return;
    case CVM_FAULT_NOT_PTR: put(t,"Memory addresses must be relocatable\n"); return;
    case CVM_FAULT_IMMEDIATE: put(t,"In immediate mode, off2 should be 1\n"); return;
    case CVM_FAULT_JUMP:
        put(t,"A relocatable value as Res cannot be used with PcUpdate.JUMP_REL\n");
        return;
    default: t->bad = 1; return;
    }
    put_operand(t,d,0);
    put(t," != ");
    put_operand(t,d,1);
    put(t,d->kind == CVM_FAULT_ASSERT ? ".\n" : ". Did you forget to increment ap?\n");
}

static void put_argument(Text *t, const CvmFault *d, const Felt *x)
{
    const char *info;
    char hex[FELT_HEX_SIZE];
    switch (d->kind) {
    case CVM_FAULT_DOMAIN:
        put(t,"Invalid address domain: ");
        put_decimal(t,*x);
        put(t,".");
        return;
    case CVM_FAULT_KEY:
        put(t,"Out of range [0x0, 0x800000000000000000000000000000000000000000000000000000000000000).");
        return;
    case CVM_FAULT_DEPLOY:
        info = "The deploy_from_zero field in the deploy system call must be 0 or 1.";
        break;
    case CVM_FAULT_PARITY: info = "Invalid y parity"; break;
    case CVM_FAULT_GAS: info = "Unexpected gas."; break;
    case CVM_FAULT_BLOCK: info = "Block number must fit within 64 bits."; break;
    default: t->bad = 1; return;
    }
    felt_hex(hex,x);
    put(t,"Invalid syscall input: ");
    put(t,hex);
    put(t,"; ");
    put(t,info);
}

/* What a protocol rule has to say. */
static void put_reason(Text *t, const CvmFailure *f, const CvmRules *rules,
                       const CvmFault *fault)
{
    static const Felt send_message = {{0x73616765546f4c31UL, 0x53656e644d6573UL, 0, 0}};
    switch (f->reason) {
    case CVM_WHY_VM:
        if (!fault) break;
        put_instruction(t,fault);
        return;
    case CVM_WHY_STEPS:
        put(t,"Could not reach the end of the program. RunResources has no remaining steps.\n");
        return;
    case CVM_WHY_DEPTH:
        put(t,"Execution failed due to recursion depth exceeded.\n");
        return;
    case CVM_WHY_NO_CONTRACT:
        put(t,"Requested contract address ");
        put_hash(t,&f->refused.contract);
        put(t," is not deployed.\n");
        return;
    case CVM_WHY_NO_CLASS:
        put(t,"Class with hash ");
        put_hash(t,&f->value);
        put(t,f->refused.kind ? " is not declared.\n" : " is not declared.");
        return;
    case CVM_WHY_ADDRESS_TAKEN:
        put(t,"Deployment failed: contract already deployed at address ");
        put_hash(t,&f->refused.contract);
        put(t,"\n");
        return;
    case CVM_WHY_CONSTRUCTOR:
        put(t,"Invalid input: constructor_calldata; "
            "Cannot pass calldata to a contract with no constructor.\n");
        return;
    case CVM_WHY_VALIDATE:
        put_forbidden(t,&f->syscall);
        return;
    case CVM_WHY_EVENT:
        put_event(t,f,rules);
        return;
    case CVM_WHY_ARGUMENT:
        if (fault) {
            put_argument(t,fault,&f->value);
            return;
        }
        if (!same(&f->syscall,&send_message) || f->cell != 2 ||
            !(f->value.limb[3] || (f->value.limb[2] >> 32))) break;
        put(t,"Out of range ");
        put_decimal(t,f->value);
        put(t,".");
        return;
    default: break;
    }
    t->bad = 1;
}

size_t revert_text(char *out, size_t size, const CvmWorker *w,
                   const CvmRequest *q, const CvmReceipt *r, int strip)
{
    const CvmCall *c;
    CvmRefused name;
    CvmWord number;
    Text t;
    size_t open, i, k, body;
    t.out = out;
    t.size = size;
    t.n = 0;
    t.bad = (r->status != CVM_PANICKED && r->status != CVM_ENDED) || !size;
    if (t.bad) return 0;
    put(&t,q->kind == CVM_CONSTRUCTOR ? "Contract constructor execution has failed:\n" :
        q->mode == CVM_VALIDATE ? "Transaction validation has failed:\n" :
        "Transaction execution has failed:\n");
    body = t.n;
    /* The outermost call failed by itself: the open calls are only this one. */
    i = r->status == CVM_PANICKED ? 0 : r->failure.call;
    for (open = 0, k = i; k != CVM_NO_CALL; k = c->parent) {
        c = cvm_call_at(w,k);
        ++open;
    }
    number = 0;
    while (open--) {
        for (k = i, c = cvm_call_at(w,k); c->depth > cvm_call_at(w,i)->depth-open;) {
            k = c->parent;
            c = cvm_call_at(w,k);
        }
        name = name_of(c);
        put_call(&t,number,&name);
        put(&t,"\n");
        /* Starknet does not count a constructor that Deploy runs. */
        number += c->kind != CVM_CONSTRUCTOR || c->parent == CVM_NO_CALL;
        if (r->status == CVM_PANICKED || (strip && c->metering == CVM_BY_GAS)) continue;
        /* Words of the class belong here, and the library does not have them. */
        if (c->message) t.bad = 1;
        put(&t,"Error at pc=0:");
        put_word(&t,c->pc);
        put(&t,":\n");
        if (c->frame_count) put(&t,"Cairo traceback (most recent call last):\n");
        for (k = c->frame_count; k--;) {
            put(&t,"Unknown location (pc=0:");
            put_word(&t,c->frames[k]);
            put(&t,")\n");
        }
        if (c->frame_count) put(&t,"\n");
    }
    if (r->status == CVM_PANICKED) put_panic(&t,w,0,0);
    else if (r->failure.reason == CVM_WHY_CONSTRUCTOR && !r->failure.refused.kind) {
        /* It ran and failed: the last call that the innermost open one made. */
        for (k = r->calls; (c = cvm_call_at(w,--k))->parent != i;) {}
        name = name_of(c);
        put_call(&t,number,&name);
        put(&t,"\n");
        put_panic(&t,w,k,0);
    } else {
        if (r->failure.refused.kind) {
            put_call(&t,number,&r->failure.refused);
            put(&t,"\n");
        }
        put_reason(&t,&r->failure,q->rules,cvm_worker_fault(w));
    }
    if (!t.bad && t.n-body > MOST+100) {
        static const char gap[] = "\n\n...\n\n";
        k = body+MOST/2;
        memcpy(out+k,gap,sizeof gap-1);
        k += sizeof gap-1;
        memmove(out+k,out+t.n-MOST/2,MOST/2+1);
        t.n = k+MOST/2;
    }
    return t.bad ? 0 : t.n;
}
