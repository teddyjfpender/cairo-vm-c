/* Bounded reader for CairoZero compiler output. Uninterpreted metadata
 * is parsed for JSON syntax and discarded. Fields used by the VM must
 * be unescaped ASCII and unambiguous. Source hints are never executed. */
#include <stdlib.h>
#include <string.h>
#include "compiler.h"

#define LIMIT 16777216UL
#define WORDS 1000000UL
#define PRIME "0x800000000000011000000000000000000000000000000000000000000000001"

typedef struct { const char *p; size_t n; } String;
typedef struct { const char *p, *end; } Input;

static int peek(Input *in)
{
    return in->p == in->end ? -1 : (unsigned char)*in->p;
}

static int take(Input *in, int c)
{
    if (peek(in) != c) return 0;
    ++in->p;
    return 1;
}

static int space(Input *in)
{
    while (take(in,' ') || take(in,'\n') || take(in,'\t') || take(in,'\r')) {}
    return peek(in);
}

static int punct(Input *in, int c)
{
    space(in);
    return take(in,c);
}

static int equal(String s, const char *lit)
{
    return strlen(lit) == s.n && !memcmp(s.p,lit,s.n);
}

/* An uninterpreted string can include JSON escapes. Never decode an
 * escaped spelling into a second copy of a recognized field name. */
static int string(Input *in, String *s)
{
    const char *begin;
    int c, i;
    if (!punct(in,'"')) return 0;
    begin = in->p;
    while ((c = peek(in)) != '"') {
        if (c < 32 || c > 126) return 0;
        ++in->p;
        if (c == '\\') {
            if (s) return 0;
            if (take(in,'u')) {
                for (i = 0; i < 4; ++i) {
                    c = peek(in);
                    if (c <= 0 || !strchr("0123456789abcdefABCDEF",c)) return 0;
                    ++in->p;
                }
            } else {
                c = peek(in);
                if (c <= 0 || !strchr("\"\\/bfnrt",c)) return 0;
                ++in->p;
            }
        }
    }
    if (s) {
        s->p = begin;
        s->n = (size_t)(in->p-begin);
    }
    ++in->p;
    return 1;
}

static int digits(Input *in)
{
    const char *start;
    start = in->p;
    while (peek(in) >= '0' && peek(in) <= '9') ++in->p;
    return in->p != start;
}

static int skip(Input *in, int depth)
{
    int c, close;
    const char *lit;
    if (depth > 64) return 0;
    c = space(in);
    if (c == '"') return string(in,NULL);
    if (c == '{' || c == '[') {
        close = c == '{' ? '}' : ']';
        ++in->p;
        if (punct(in,close)) return 1;
        do {
            if (c == '{' && (!string(in,NULL) || !punct(in,':'))) return 0;
            if (!skip(in,depth+1)) return 0;
        } while (punct(in,','));
        return punct(in,close);
    }
    if (c == 'n' || c == 'f' || c == 't') {
        lit = c == 'n' ? "null" : c == 't' ? "true" : "false";
        while (*lit) if (!take(in,*lit++)) return 0;
        return 1;
    }
    take(in,'-');
    if (!take(in,'0') && !digits(in)) return 0;
    if (take(in,'.') && !digits(in)) return 0;
    if (take(in,'e') || take(in,'E')) {
        if (!take(in,'+')) take(in,'-');
        if (!digits(in)) return 0;
    }
    return 1;
}

static int field(Input *in, String *key)
{
    return string(in,key) && punct(in,':');
}

static int label(Input *in, size_t *pc)
{
    String key;
    size_t x;
    int found;
    found = 0;
    if (!punct(in,'{')) return 0;
    do {
        if (!field(in,&key)) return 0;
        if (equal(key,"pc")) {
            if (found || space(in) < '0' || peek(in) > '9') return 0;
            x = 0;
            if (!take(in,'0')) {
                while (peek(in) >= '0' && peek(in) <= '9') {
                    x = 10*x + (size_t)(*in->p++ - '0');
                    if (x >= WORDS) return 0;
                }
            }
            *pc = x;
            found = 1;
        } else if (!skip(in,0)) return 0;
    } while (punct(in,','));
    return found && punct(in,'}');
}

static int identifiers(Input *in, CvmConfig *cfg)
{
    String key;
    int entry, finish;
    entry = finish = 0;
    if (!punct(in,'{')) return 0;
    do {
        if (!field(in,&key)) return 0;
        if (equal(key,cfg->proof ? "__main__.__start__" : "__main__.main")) {
            if (entry || !label(in,&cfg->entry)) return 0;
            entry = 1;
        } else if (cfg->proof && equal(key,"__main__.__end__")) {
            if (finish || !label(in,&cfg->finish)) return 0;
            finish = 1;
        } else if (!skip(in,0)) return 0;
    } while (punct(in,','));
    return entry && (!cfg->proof || finish) && punct(in,'}');
}

static int builtins(Input *in, Image *out)
{
    static const struct { const char *name; CvmBuiltin kind; } list[] = {
        {"output",CVM_OUTPUT}, {"pedersen",CVM_PEDERSEN}, {"range_check",CVM_RANGE128},
        {"ecdsa",CVM_ECDSA}, {"bitwise",CVM_BITWISE}, {"ec_op",CVM_EC_OP},
        {"keccak",CVM_KECCAK}, {"poseidon",CVM_POSEIDON}, {"range_check96",CVM_RANGE96},
        {"add_mod",CVM_ADD_MOD}, {"mul_mod",CVM_MUL_MOD}
    };
    String name;
    size_t i;
    if (!punct(in,'[')) return 0;
    if (punct(in,']')) return 1;
    do {
        if (out->cfg.count == CVM_DECLARATIONS || !string(in,&name)) return 0;
        for (i = 0; i < sizeof list/sizeof *list; ++i)
            if (equal(name,list[i].name)) break;
        if (i == sizeof list/sizeof *list) return 0;
        out->names[out->cfg.count++] = list[i].kind;
    } while (punct(in,','));
    return punct(in,']');
}

static int words(Input *in, Image *out)
{
    String s;
    char buf[FELT_HEX_SIZE+1];
    size_t cap;
    Felt *next;
    cap = 0;
    if (!punct(in,'[')) return 0;
    do {
        if (out->words == WORDS || !string(in,&s) || s.n < 3 ||
            s.n >= sizeof buf || s.p[0] != '0' || s.p[1] != 'x') return 0;
        if (cap == out->words) {
            cap = cap ? cap*2 : 256;
            if (cap > WORDS) cap = WORDS;
            next = realloc(out->code,cap*sizeof *next);
            if (!next) return 0;
            out->code = next;
        }
        memcpy(buf,s.p,s.n);
        buf[s.n] = 0;
        if (!felt_parse(out->code+out->words,buf)) return 0;
        ++out->words;
    } while (punct(in,','));
    return punct(in,']');
}

static int decode(Input *in, Image *out)
{
    String key, prime;
    unsigned seen, bit;
    seen = 0;
    if (!punct(in,'{')) return 0;
    do {
        if (!field(in,&key)) return 0;
        bit = equal(key,"data") ? 1 : equal(key,"prime") ? 2 :
              equal(key,"hints") ? 4 : equal(key,"identifiers") ? 8 :
              equal(key,"builtins") ? 16 : 0;
        if (seen & bit) return 0;
        seen |= bit;
        switch (bit) {
        case 1: if (!words(in,out)) return 0; break;
        case 2: if (!string(in,&prime) || !equal(prime,PRIME)) return 0; break;
        case 4: if (!punct(in,'{') || !punct(in,'}')) return 0; break;
        case 8: if (!identifiers(in,&out->cfg)) return 0; break;
        case 16: if (!builtins(in,out)) return 0; break;
        default: if (!skip(in,0)) return 0;
        }
    } while (punct(in,','));
    return seen == 31 && punct(in,'}') && space(in) < 0 &&
           out->cfg.entry < out->words && out->cfg.finish < out->words;
}

int read_image(FILE *file, Image *out, int proof)
{
    Input in;
    char *buf;
    size_t n;
    int ok;
    memset(out,0,sizeof *out);
    out->cfg.proof = proof;
    out->cfg.modular = 1;
    out->cfg.declared = out->names;
    buf = malloc(LIMIT+1);
    if (!buf) return 0;
    n = fread(buf,1,LIMIT+1,file);
    in.p = buf;
    in.end = buf+n;
    ok = n <= LIMIT && !ferror(file) && decode(&in,out);
    free(buf);
    if (!ok) {
        free(out->code);
        out->code = NULL;
    }
    return ok;
}
