/* Streaming counterpart of blockifier/oracle/casm_hash.py. */
#include "casm.h"
#include "blake.h"
#include <json-c/json.h>
#include <string.h>

/* Hold even a full last block until the next word arrives, so that
 * cvm_blake_compress receives the final flag on the right block. */
typedef struct {
    unsigned h[8], block[16], used, bytes;
} Digest;

static const Digest initial = {
    .h = {0x6a09e667U ^ 0x01010020U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
          0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U}
};

static int append(Digest *d, const Felt *value)
{
    /* Big-endian order of the 32-bit words, bit 255 tags long values.
     * The VM compressor takes words directly regardless of host endian. */
    const unsigned long *v = value->limb;
    unsigned n = (v[3] | v[2] | v[1] | (v[0] >> 63)) ? 4 : 1;
    if (d->bytes > UINT_MAX - 8*n)
        return 0;
    while (n) {
        if (d->used == 16) {
            cvm_blake_compress(d->h, d->h, d->block, d->bytes, 0);
            d->used = 0;
        }
        --n;
        d->block[d->used++] = (unsigned)(v[n] >> 32) | (n == 3 ? 0x80000000U : 0);
        d->block[d->used++] = (unsigned)v[n];
        d->bytes += 8;
    }
    return 1;
}

static void finish(Digest *d, Felt *out)
{
    memset(d->block + d->used, 0, (16 - d->used) * sizeof(unsigned));
    cvm_blake_compress(d->h, d->h, d->block, d->bytes, 1);
    /* Interpret the digest little-endian. Reduce the high five bits
     * using 2^251 = -(1 + 17*2^192) (mod p). Both operands are < p. */
    Felt low;
    for (unsigned i = 0; i < 4; ++i)
        low.limb[i] = d->h[2*i] | ((unsigned long)d->h[2*i+1] << 32);
    unsigned long q = low.limb[3] >> 59;
    low.limb[3] &= (1UL << 59) - 1;
    const Felt correction = {{q, 0, 0, 17*q}};
    felt_sub(out, &low, &correction);
}

static struct json_object *member(const struct json_object *obj, const char *key)
{
    struct json_object *v = NULL;
    if (!json_object_is_type(obj, json_type_object) || !json_object_object_get_ex(obj, key, &v))
        return NULL;
    return v;
}

static int field(struct json_object *obj, Felt *out)
{
    if (!json_object_is_type(obj, json_type_string))
        return 0;
    const char *s = json_object_get_string(obj);
    int n = json_object_get_string_len(obj);
    return n >= 3 && n <= 66 && s[0] == '0' && s[1] == 'x' &&
           !memchr(s, 0, (size_t)n) && felt_parse(out, s);
}

static int short_string(const char *s, int n, Felt *out)
{
    if (n < 1 || n > 31)
        return 0;
    *out = (Felt){{0}};
    for (int i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[n-1-i];
        if (!c || c > 127)
            return 0;
        out->limb[i/8] |= (unsigned long)c << (8*(i%8));
    }
    return 1;
}

static int builtins(struct json_object *names, Felt *out)
{
    Digest d = initial;
    if (!json_object_is_type(names, json_type_array))
        return 0;
    for (size_t i = 0; i < json_object_array_length(names); ++i) {
        struct json_object *name = json_object_array_get_idx(names, i);
        Felt value;
        if (!json_object_is_type(name, json_type_string) ||
            !short_string(json_object_get_string(name), json_object_get_string_len(name), &value) ||
            !append(&d, &value))
            return 0;
    }
    finish(&d, out);
    return 1;
}

static int entries(struct json_object *rows, size_t length, Felt *out)
{
    Digest d = initial;
    if (!json_object_is_type(rows, json_type_array))
        return 0;
    for (size_t i = 0; i < json_object_array_length(rows); ++i) {
        struct json_object *row = json_object_array_get_idx(rows, i);
        struct json_object *pc = member(row, "offset");
        Felt selector, ports;
        if (!field(member(row, "selector"), &selector) ||
            !json_object_is_type(pc, json_type_int) || json_object_get_int64(pc) < 0 ||
            json_object_get_uint64(pc) >= length || !builtins(member(row, "builtins"), &ports))
            return 0;
        const Felt offset = {{json_object_get_uint64(pc)}};
        if (!append(&d, &selector) || !append(&d, &offset) || !append(&d, &ports))
            return 0;
    }
    finish(&d, out);
    return 1;
}

typedef struct {
    struct json_object *code;
    size_t length, offset;
    Felt *decoded;
} Bytecode;

static int segment(Bytecode *code, struct json_object *shape, unsigned depth, Felt *out)
{
    Digest d = initial;
    if (json_object_is_type(shape, json_type_array)) {
        size_t n = json_object_array_length(shape);
        if (!n || depth >= 64)
            return 0;
        for (size_t i = 0; i < n; ++i) {
            size_t start = code->offset;
            Felt hash;
            if (!segment(code, json_object_array_get_idx(shape, i), depth + 1, &hash))
                return 0;
            const Felt size = {{code->offset - start}};
            if (!append(&d, &size) || !append(&d, &hash))
                return 0;
        }
        const Felt one = {{1}};
        finish(&d, out);
        felt_add(out, out, &one);
        return 1;
    }
    /* Absent or null lengths denote one unsegmented class. Within an
     * array every leaf must be an explicit nonnegative integer. */
    size_t remaining = code->length - code->offset;
    if (depth || shape) {
        if (!json_object_is_type(shape, json_type_int) || json_object_get_int64(shape) < 0 ||
            json_object_get_uint64(shape) > remaining)
            return 0;
        remaining = (size_t)json_object_get_uint64(shape);
    }
    for (size_t i = 0; i < remaining; ++i) {
        Felt word;
        if (!field(json_object_array_get_idx(code->code, code->offset++), &word) ||
            !append(&d, &word))
            return 0;
        if (code->decoded) code->decoded[code->offset-1] = word;
    }
    finish(&d, out);
    return 1;
}

int snos_casm_decode_v2(const struct json_object *casm, Felt *out, Felt *dst, size_t capacity)
{
    static const char tag[] = "COMPILED_CLASS_V1"; /* V2 retains this domain. */
    static const char *const groups[] = {"EXTERNAL", "L1_HANDLER", "CONSTRUCTOR"};
    struct json_object *table = member(casm, "entry_points_by_type");
    struct json_object *words = member(casm, "bytecode");
    Felt values[5];
    if (!out || !json_object_is_type(table, json_type_object) ||
        json_object_object_length(table) != 3 || !json_object_is_type(words, json_type_array) ||
        !short_string(tag, sizeof tag - 1, &values[0]))
        return 0;
    Bytecode code = {words, json_object_array_length(words), 0, dst};
    if (dst && capacity != code.length) return 0;
    for (unsigned i = 0; i < 3; ++i)
        if (!entries(member(table, groups[i]), code.length, &values[i+1]))
            return 0;
    if (!segment(&code, member(casm, "bytecode_segment_lengths"), 0, &values[4]) ||
        code.offset != code.length)
        return 0;
    cvm_blake_felts(out, values, 5);
    return 1;
}

int snos_casm_hash_v2(const struct json_object *casm, Felt *out)
{
    return snos_casm_decode_v2(casm,out,NULL,0);
}
