#ifndef SNOS_JSON_INTERNAL_H
#define SNOS_JSON_INTERNAL_H
#include <stddef.h>
/* One owned JSON tree, or NULL. Same duplicate, depth, NUL, UTF-8,
 * token and size checks as the RPC batch. */
struct json_object *snos_json_parse(const char *bytes, size_t length);
#endif
