#ifndef XUI_JSON_H
#define XUI_JSON_H

/*
 * Minimal JSON reader and writer.
 *
 * All memory allocated while parsing is owned by json_doc and released in one
 * shot by json_doc_free(). Strings are NUL-terminated copies, so the returned
 * pointers remain valid until the document is freed.
 */

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct json_doc json_doc;
typedef struct json_val json_val;

#define XUI_JSON_MAX_DEPTH 128

typedef struct json_member {
    struct json_val *key;
    struct json_val *value;
} json_member;

typedef uint32_t json_read_code;
enum {
    JSON_READ_SUCCESS = 0,
    JSON_READ_ERROR_INVALID_PARAMETER = 1,
    JSON_READ_ERROR_MEMORY_ALLOCATION = 2,
    JSON_READ_ERROR_EMPTY_CONTENT = 3,
    JSON_READ_ERROR_UNEXPECTED_CONTENT = 4,
    JSON_READ_ERROR_UNEXPECTED_END = 5,
    JSON_READ_ERROR_UNEXPECTED_CHARACTER = 6,
    JSON_READ_ERROR_JSON_STRUCTURE = 7,
    JSON_READ_ERROR_INVALID_NUMBER = 8,
    JSON_READ_ERROR_INVALID_STRING = 9,
    JSON_READ_ERROR_LITERAL = 10,
    JSON_READ_ERROR_DEPTH = 11,
};

typedef struct json_read_err {
    json_read_code code;
    size_t pos;   /* zero-based byte offset of the error */
    const char *msg;
} json_read_err;

typedef enum {
    JSON_NULL,
    JSON_FALSE,
    JSON_TRUE,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
} json_type;

struct json_val {
    json_type type;
    /* For object keys: points to the paired value (mirrors yyjson's `next`). */
    struct json_val *next;
    union {
        double number;
        uint64_t uinteger;
        int64_t sinteger;
        struct {
            const char *ptr;
            size_t len;
        } string;
        struct {
            struct json_val *items;
            size_t count;
        } array;
        struct {
            json_member *members;
            size_t count;
        } object;
    } as;
    bool is_uinteger; /* number is a non-negative integer that fits in uint64 */
    bool is_sinteger; /* number is a negative integer that fits in int64 */
};

typedef struct {
    json_val *obj;
    size_t index;
} json_obj_iter;

typedef struct {
    json_val *items;
    size_t index;
    size_t count;
} json_arr_iter;

json_doc *json_read(const char *dat, size_t len, json_read_err *err);
/* Serialize a value to compact UTF-8 JSON. The caller frees the result with free().
 * len, if supplied, excludes the trailing NUL and is zero on failure. */
char *json_write(const json_val *value, size_t *len);
/* Like json_write(), with two-space indentation and a final newline. */
char *json_write_pretty(const json_val *value, size_t *len);
void json_doc_free(json_doc *doc);
json_val *json_doc_get_root(json_doc *doc);

bool json_is_obj(json_val *value);
bool json_is_arr(json_val *value);
bool json_is_bool(json_val *value);
bool json_is_uint(json_val *value);
bool json_is_num(json_val *value);
size_t json_obj_size(json_val *value);
size_t json_arr_size(json_val *value);
json_val *json_obj_get(json_val *obj, const char *key);
json_obj_iter json_obj_iter_with(json_val *obj);
json_val *json_obj_iter_next(json_obj_iter *iter);
json_val *json_obj_iter_get_val(json_val *key);
json_arr_iter json_arr_iter_with(json_val *arr);
json_val *json_arr_iter_next(json_arr_iter *iter);
const char *json_get_str(json_val *value);
size_t json_get_len(json_val *value);
double json_get_num(json_val *value);
bool json_get_bool(json_val *value);
uint64_t json_get_uint(json_val *value);
bool json_equals_str(json_val *value, const char *str);

#ifdef __cplusplus
}
#endif

#endif /* XUI_JSON_H */
