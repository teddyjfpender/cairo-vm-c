/* See read_class.h. */
#include "read_class.h"
#include <stdlib.h>
#include <string.h>

#define MOST 1000000UL

static int read_word(FILE *f, CvmWord *out) { return fscanf(f,"%lu",out) == 1; }

static int read_felt(FILE *f, Felt *out)
{
    char s[80];
    return fscanf(f,"%79s",s) == 1 && felt_parse(out,s);
}

/* A name and how many of these follow, with room for one more. */
static void *read_list(FILE *f, const char *name, size_t size, CvmWord *n)
{
    char s[16];
    if (fscanf(f,"%15s",s) != 1 || strcmp(s,name) || !read_word(f,n) || *n > MOST) return NULL;
    return calloc(*n+1,size);
}

static int read_ref(FILE *f, CvmRef *r) { return fscanf(f,"%d %d",&r->fp,&r->offset) == 2; }

static int read_hint(FILE *f, CvmHint *h)
{
    CvmExpr *x;
    int i, kind;
    if (fscanf(f,"%lu %d",&h->pc,&kind) != 2) return 0;
    h->kind = (CvmHintKind)kind;
    for (i = 0; i < CVM_HINT_OPERANDS; ++i) {
        x = h->args+i;
        if (fscanf(f,"%d",&kind) != 1 || !read_ref(f,&x->a) || !read_ref(f,&x->b) ||
            !read_felt(f,&x->imm)) return 0;
        x->kind = (CvmExprKind)kind;
    }
    for (i = 0; i < CVM_HINT_OPERANDS; ++i) if (!read_ref(f,h->out+i)) return 0;
    return 1;
}

static int read_entry(FILE *f, CvmEntry *e)
{
    size_t i;
    int kind;
    if (!read_word(f,&e->kind) || !read_felt(f,&e->selector) || !read_word(f,&e->pc) ||
        !read_word(f,&e->count) || e->count > CVM_ENTRY_BUILTINS) return 0;
    for (i = 0; i < e->count; ++i) {
        if (fscanf(f,"%d",&kind) != 1) return 0;
        e->builtins[i] = (CvmBuiltin)kind;
    }
    return 1;
}

CvmClass *read_class(FILE *f, const CvmEngine *engine, const char **why)
{
    Felt *code;
    CvmHint *hints;
    CvmEntry *entries;
    CvmClass *image;
    CvmClassError wrong;
    CvmWord words, hint_count, entry_count, i;
    int ok;
    hints = NULL;
    entries = NULL;
    image = NULL;
    *why = "this is no file of tools/casm_text.py";
    code = (Felt *)read_list(f,"code",sizeof *code,&words);
    ok = code != NULL;
    for (i = 0; ok && i < words; ++i) ok = read_felt(f,code+i);
    if (ok) hints = (CvmHint *)read_list(f,"hints",sizeof *hints,&hint_count);
    ok = hints != NULL;
    for (i = 0; ok && i < hint_count; ++i) ok = read_hint(f,hints+i);
    if (ok) entries = (CvmEntry *)read_list(f,"entries",sizeof *entries,&entry_count);
    ok = entries != NULL;
    for (i = 0; ok && i < entry_count; ++i) ok = read_entry(f,entries+i);
    if (ok && cvm_class_compile(engine,code,words,hints,hint_count,entries,entry_count,
                                &image,&wrong))
        *why = wrong.reason ? wrong.reason : "there is no memory for the class";
    free(code);
    free(hints);
    free(entries);
    return image;
}
