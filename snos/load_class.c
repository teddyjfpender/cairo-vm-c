/* CASM to the VM's public, typed contract interface. Hint names and
 * argument order come from the linked VM, including old refused forms. */
#include "load_class.h"
#include "casm.h"
#include <json-c/json.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct json_object Json;
enum { MAX_WORDS = 1000000, MAX_HINTS = 100000, MAX_ENTRIES = 8192 };
static const char prime[] = "0x800000000000011000000000000000000000000000000000000000000000001";

static int object(Json *v, int fields)
{
    return json_object_is_type(v,json_type_object) && json_object_object_length(v) == fields;
}

static Json *get(Json *v, const char *key)
{
    Json *value;
    return json_object_object_get_ex(v,key,&value) ? value : NULL;
}

static Json *at(Json *a, size_t i)
{
    return json_object_array_get_idx(a,i);
}

static const char *string(Json *v)
{
    if (!json_object_is_type(v,json_type_string)) return NULL;
    const char *s = json_object_get_string(v);
    return s && strlen(s) == (size_t)json_object_get_string_len(v) ? s : NULL;
}

static int natural(Json *v, size_t limit, size_t *out)
{
    if (!json_object_is_type(v,json_type_int)) return 0;
    int64_t x = json_object_get_int64(v);
    if (x < 0 || (uint64_t)x > limit) return 0;
    *out = (size_t)x;
    return 1;
}

static int offset(Json *v, int *out)
{
    if (!json_object_is_type(v,json_type_int)) return 0;
    int64_t x = json_object_get_int64(v);
    if (x < -32768 || x > 32767) return 0;
    *out = (int)x;
    return 1;
}

static int reference(Json *v, CvmRef *out)
{
    if (!object(v,2)) return 0;
    const char *reg = NULL;
    json_object_object_foreach(v,key,arg) {
        if (!strcmp(key,"offset")) {
            if (!offset(arg,&out->offset)) return 0;
        } else if (!strcmp(key,"register")) reg = string(arg);
        else return 0;
    }
    if (!reg || (strcmp(reg,"AP") && strcmp(reg,"FP"))) return 0;
    out->fp = reg[0] == 'F';
    return 1;
}

/* Bytecode and selectors must already be canonical. Compiler immediates
 * are signed hexadecimal integers reduced modulo the Cairo field. */
static int immediate(Json *v, Felt *out)
{
    const char *s = string(v);
    if (!s) return 0;
    int negative = *s == '-';
    s += negative;
    if (s[0] != '0' || s[1] != 'x' || !s[2] || strlen(s+2) > 512) return 0;
    if (!felt_parse(out,s)) {
        *out = (Felt){{0}};
        for (s += 2; *s; ++s) {
            unsigned long digit;
            if (*s >= '0' && *s <= '9') digit = *s-'0';
            else if (*s >= 'a' && *s <= 'f') digit = *s-'a'+10;
            else if (*s >= 'A' && *s <= 'F') digit = *s-'A'+10;
            else return 0;
            for (int i = 0; i < 4; ++i) felt_add(out,out,out);
            felt_add(out,out,&(Felt){{digit}});
        }
    }
    if (negative) felt_neg(out,out);
    return 1;
}

static const char *variant(Json *v, Json **arg)
{
    if (!object(v,1)) return NULL;
    json_object_object_foreach(v,key,value) {
        *arg = value;
        return key;
    }
    return NULL;
}

static int expression(Json *v, CvmExpr *out)
{
    Json *arg;
    const char *tag = variant(v,&arg);
    if (!tag) return 0;
    if (!strcmp(tag,"Immediate")) {
        out->kind = CVM_IMM;
        return immediate(arg,&out->imm);
    }
    if (!strcmp(tag,"Deref")) {
        out->kind = CVM_DEREF;
        return reference(arg,&out->a);
    }
    if (!strcmp(tag,"DoubleDeref")) {
        out->kind = CVM_DOUBLE;
        return json_object_is_type(arg,json_type_array) && json_object_array_length(arg) == 2 &&
               reference(at(arg,0),&out->a) && offset(at(arg,1),&out->b.offset);
    }
    if (strcmp(tag,"BinOp") || !object(arg,3) || !reference(get(arg,"a"),&out->a)) return 0;
    const char *op = string(get(arg,"op"));
    if (!op || (strcmp(op,"Add") && strcmp(op,"Mul"))) return 0;
    Json *b;
    const char *rhs = variant(get(arg,"b"),&b);
    if (!rhs) return 0;
    if (!strcmp(rhs,"Immediate")) {
        out->kind = *op == 'A' ? CVM_ADD_IMM : CVM_MUL_IMM;
        return immediate(b,&out->imm);
    }
    out->kind = *op == 'A' ? CVM_ADD_REF : CVM_MUL_REF;
    return !strcmp(rhs,"Deref") && reference(b,&out->b);
}

/* Hint argument objects have at most twelve fields. Iterate the small
 * object directly to avoid copying and hashing each lookup key. Match the
 * complete name, preserving VM operand order regardless of JSON order. */
static int arguments(Json *arg, const char *names, Json **values, int *count)
{
    *count = 0;
    while (*names) {
        const char *end = strchr(names,' ');
        size_t length = end ? (size_t)(end-names) : strlen(names);
        if (!length || length >= 80 || *count == CVM_HINT_OPERANDS || !arg) return 0;
        values[*count] = NULL;
        json_object_object_foreach(arg,key,value) {
            if (!strncmp(names,key,length) && !key[length]) {
                values[*count] = value;
                break;
            }
        }
        if (!values[*count]) return 0;
        ++*count;
        if (!end) break;
        names = end+1;
    }
    return 1;
}

static const char *hint(Json *item, CvmHint *out)
{
    Json *arg = NULL;
    const char *name = string(item);
    if (!name) {
        name = variant(item,&arg);
        if (!name || !json_object_is_type(arg,json_type_object) ||
            json_object_object_length(arg) > 2*CVM_HINT_OPERANDS) return "invalid CASM hint tag";
    }
    for (size_t i = 0; ; ++i) {
        const CvmHintInfo *info = cvm_hint_info(i);
        if (!info) return "unrecognized CASM hint or argument list";
        if (strcmp(info->name,name)) continue;
        if (info->refused) return info->refused;
        Json *inputs[CVM_HINT_OPERANDS], *outputs[CVM_HINT_OPERANDS];
        int n, m;
        if (!arguments(arg,info->inputs,inputs,&n) ||
            !arguments(arg,info->outputs,outputs,&m) ||
            (arg && json_object_object_length(arg) != n+m)) continue;
        out->kind = info->kind;
        for (int j = 0; j < n; ++j)
            if (!expression(inputs[j],out->args+j)) return "invalid CASM hint input";
        for (int j = 0; j < m; ++j)
            if (!reference(outputs[j],out->out+j)) return "invalid CASM hint output";
        return cvm_hint_refused(out);
    }
}

static CvmBuiltin builtin(Json *v)
{
    static const struct { const char *name; CvmBuiltin id; } ports[] = {
        {"pedersen",CVM_PEDERSEN}, {"range_check",CVM_RANGE128},
        {"bitwise",CVM_BITWISE}, {"ec_op",CVM_EC_OP}, {"poseidon",CVM_POSEIDON},
        {"segment_arena",CVM_ARENA}, {"range_check96",CVM_RANGE96},
        {"add_mod",CVM_ADD_MOD}, {"mul_mod",CVM_MUL_MOD}
    };
    const char *name = string(v);
    if (name)
        for (size_t i = 0; i < sizeof ports/sizeof *ports; ++i)
            if (!strcmp(name,ports[i].name)) return ports[i].id;
    return CVM_NONE;
}

static int entry(Json *row, int kind, size_t words, CvmEntry *out)
{
    if (!object(row,3) || !natural(get(row,"offset"),words-1,&out->pc) ||
        !felt_parse(&out->selector,string(get(row,"selector")))) return 0;
    Json *ports = get(row,"builtins");
    if (!json_object_is_type(ports,json_type_array)) return 0;
    out->kind = kind;
    out->count = json_object_array_length(ports);
    if (out->count > CVM_ENTRY_BUILTINS) return 0;
    for (size_t i = 0; i < out->count; ++i) {
        out->builtins[i] = builtin(at(ports,i));
        if (out->builtins[i] == CVM_NONE) return 0;
    }
    return 1;
}

static CvmClass *compile(const CvmEngine *engine, Json *casm, int chained,
                         BfClass *dest, const char **why, int bind_v2)
{
    CvmClass *image = NULL;
    Felt *code = NULL;
    CvmHint *hints = NULL;
    CvmEntry *entries = NULL;
    size_t *segments = NULL;
    const char *err = "missing class arguments or unknown OS pricing";
    if (!engine || !dest || (chained != BF_PUBLIC_OS && chained != BF_CHAINED_OS) ||
        !json_object_is_type(casm,json_type_object)) goto done;
    err = "invalid CASM header";
    const char *field = string(get(casm,"prime"));
    Json *raw = get(casm,"bytecode"), *groups = get(casm,"hints");
    Json *types = get(casm,"entry_points_by_type");
    if (!field || strcmp(field,prime) || !json_object_is_type(raw,json_type_array) ||
        !json_object_is_type(groups,json_type_array) || !object(types,3)) goto done;
    json_object_object_foreach(casm,name,value) {
        if (!strcmp(name,"compiler_version") && string(value)) continue;
        if (strcmp(name,"prime") && strcmp(name,"bytecode") && strcmp(name,"hints") &&
            strcmp(name,"entry_points_by_type") && strcmp(name,"bytecode_segment_lengths"))
            goto done;
    }

    size_t words = json_object_array_length(raw), ngroups = json_object_array_length(groups);
    size_t nhints = 0, nentries = 0, nsegments = 0;
    err = "invalid CASM length or hint sites";
    if (!words || words > MAX_WORDS || ngroups > MAX_HINTS) goto done;

    static const char *const keys[] = {NULL,"EXTERNAL","CONSTRUCTOR","L1_HANDLER"};
    err = "invalid CASM entry groups";
    for (int i = CVM_EXTERNAL; i <= CVM_L1_HANDLER; ++i) {
        Json *a = get(types,keys[i]);
        if (!json_object_is_type(a,json_type_array) ||
            json_object_array_length(a) > MAX_ENTRIES-nentries) goto done;
        nentries += json_object_array_length(a);
    }
    if (!nentries) goto done;
    Json *shape = get(casm,"bytecode_segment_lengths");
    err = "unsupported CASM segment layout";
    if (json_object_is_type(shape,json_type_array)) {
        nsegments = json_object_array_length(shape);
        if (!nsegments || nsegments > MAX_WORDS) goto done;
    } else if (shape) {
        size_t length;
        if (!natural(shape,words,&length) || length != words) goto done;
    }
    err = "cannot allocate CASM working memory";
    code = malloc(words*sizeof *code);
    entries = calloc(nentries,sizeof *entries);
    if (nsegments) segments = malloc(nsegments*sizeof *segments);
    if (!code || !entries || (nsegments && !segments)) goto done;
    err = "invalid CASM segment length";
    size_t total = 0;
    for (size_t i = 0; i < nsegments; ++i) {
        if (!natural(at(shape,i),words-total,segments+i)) goto done;
        total += segments[i];
    }
    if (nsegments && total != words) goto done;
    Felt compiled;
    if (bind_v2) {
        err = "invalid CASM for V2 hashing";
        if (!snos_casm_decode_v2(casm,&compiled,code,words)) goto done;
    } else {
        err = "invalid CASM bytecode word";
        for (size_t i = 0; i < words; ++i)
            if (!felt_parse(code+i,string(at(raw,i)))) goto done;
    }
    err = "invalid CASM entry point";
    size_t k = 0;
    for (int i = CVM_EXTERNAL; i <= CVM_L1_HANDLER; ++i) {
        Json *a = get(types,keys[i]);
        for (size_t j = 0; j < json_object_array_length(a); ++j)
            if (!entry(at(a,j),i,words,entries+k++)) goto done;
    }

    BfVmUsage hash, migration;
    err = "cannot price CASM";
    if (!bf_casm_resources_for((BfPricing)chained,code,words,entries,nentries,
                               segments,nsegments,&hash,&migration)) goto done;
    /* Segment lengths are used only for pricing. Release them before
     * allocating the typed hints and compiling the immutable VM image. */
    free(segments);
    segments = NULL;

    /* Count and lower hint groups back to back while their JSON arrays
     * are still hot. Keep the exact group order and same-PC site order. */
    err = "invalid CASM length or hint sites";
    size_t previous = 0;
    for (size_t i = 0; i < ngroups; ++i) {
        Json *group = at(groups,i);
        size_t pc;
        if (!json_object_is_type(group,json_type_array) || json_object_array_length(group) != 2 ||
            !natural(at(group,0),words-1,&pc) || (i && pc <= previous) ||
            !json_object_is_type(at(group,1),json_type_array)) goto done;
        previous = pc;
        size_t n = json_object_array_length(at(group,1));
        if (!n || n > MAX_HINTS-nhints) goto done;
        nhints += n;
    }

    if (nhints) {
        err = "cannot allocate CASM working memory";
        hints = calloc(nhints,sizeof *hints);
        if (!hints) goto done;
    }
    k = 0;
    for (size_t i = 0; i < ngroups; ++i) {
        Json *group = at(groups,i), *items = at(group,1);
        for (size_t j = 0; j < json_object_array_length(items); ++j) {
            hints[k].pc = (size_t)json_object_get_int64(at(group,0));
            err = hint(at(items,j),hints+k++);
            if (err) goto done;
        }
    }
    CvmClassError wrong;
    if (cvm_class_compile(engine,code,words,hints,nhints,entries,nentries,&image,&wrong)) {
        err = wrong.reason ? wrong.reason : "CASM compilation failed";
        goto done;
    }
    if (bind_v2) dest->compiled_hash = dest->compiled_hash_v2 = compiled;
    dest->image = image;
    dest->hash_resources = hash;
    dest->migration_resources = migration;
    dest->code_bytes = 0;
    err = NULL;
done:
    free(code);
    free(hints);
    free(entries);
    free(segments);
    if (why) *why = err;
    return image;
}

CvmClass *snos_load_costed(const CvmEngine *engine, Json *casm, int chained,
                           BfClass *dest, const char **why)
{
    return compile(engine,casm,chained,dest,why,0);
}

CvmClass *snos_load_v2(const CvmEngine *engine, Json *casm, int chained,
                       BfClass *dest, const char **why)
{
    return compile(engine,casm,chained,dest,why,1);
}

CvmClass *snos_load_class(const CvmEngine *engine, Json *casm, const char **why)
{
    BfClass cost = {0};
    return snos_load_costed(engine,casm,BF_PUBLIC_OS,&cost,why);
}
