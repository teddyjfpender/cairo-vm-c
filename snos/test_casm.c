/* Test driver. Read a JSON array from stdin and report one result per row. */
#include "casm.h"
#include <json-c/json.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    struct json_object *rows = json_object_from_fd_ex(0, 128);
    if (!json_object_is_type(rows, json_type_array)) {
        json_object_put(rows);
        return 2;
    }
    const Felt sentinel = {{123456}};
    int status = 0;
    for (size_t i = 0; i < json_object_array_length(rows); ++i) {
        struct json_object *casm = json_object_array_get_idx(rows, i);
        Felt out = sentinel;
        if (snos_casm_hash_v2(casm, NULL)) {
            status = 3;
            break;
        }
        if (!snos_casm_hash_v2(casm, &out)) {
            if (memcmp(&out, &sentinel, sizeof out)) {
                status = 4;
                break;
            }
            puts("invalid");
            continue;
        }
        if (!felt_valid(&out)) {
            status = 5;
            break;
        }
        char hex[FELT_HEX_SIZE];
        felt_hex(hex, &out);
        puts(hex);
    }
    json_object_put(rows);
    return status;
}
