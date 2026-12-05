#include "json.h"

#include <float.h>
#include <inttypes.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Tiny recursive-descent JSON reader written to replace yyjson in xui.
 * Performance is not a concern; correctness and tiny size are.
 *
 * Design:
 *  - All parsed data lives in a bump arena owned by json_doc, so a single
 *    json_doc_free() releases everything. The arena hands out oversized
 *    requests (long strings, big arrays/objects) from dedicated blocks, so
 *    nothing is ever bounded by the 4 KiB block size.
 *  - Strings are copied into the arena and NUL-terminated, so json_get_str()
 *    pointers stay valid until the document is freed. A string may contain
 *    embedded NULs (from \u0000): use json_get_len() / json_equals_str() /
 *    json_obj_get() when that matters, they compare by length.
 *  - Array elements / object members are collected on two temporary heap
 *    stacks while a container is parsed and then copied into the arena with
 *    their exact size, so no arena space is wasted on growth.
 *  - Nesting depth is capped to guard against maliciously deep input.
 *  - Input is strict RFC 8259 JSON (plus: a leading UTF-8 BOM is skipped).
 *    Strings must be valid UTF-8 unless built with -DJSON_VALIDATE_UTF8=0.
 */

#define JSON_BLOCK_SIZE 4096
#define JSON_ALIGN 8u

#ifndef JSON_VALIDATE_UTF8
#define JSON_VALIDATE_UTF8 1
#endif

#define JSON_IS_DIGIT(c) ((c) >= '0' && (c) <= '9')

/* ------------------------------------------------------------------------ */
/* Arena                                                                     */
/* ------------------------------------------------------------------------ */

typedef struct json_block {
    struct json_block *next;
} json_block;

/* Payload starts right after the header, rounded up to JSON_ALIGN. */
#define JSON_BLOCK_HDR \
    ((sizeof(json_block) + JSON_ALIGN - 1) & ~(size_t)(JSON_ALIGN - 1))

typedef struct {
    json_block *head; /* every block ever allocated, newest first */
    char *cur;        /* bump pointer inside the newest shared block */
    size_t avail;     /* bytes left in that shared block */
} json_arena;

struct json_doc {
    json_val *root;
    json_arena arena;
};

static void *json_arena_alloc(json_arena *a, size_t size)
{
    size_t padded;
    json_block *b;
    void *ptr;

    if (size > SIZE_MAX - JSON_BLOCK_HDR - JSON_ALIGN) return NULL;
    padded = (size + JSON_ALIGN - 1) & ~(size_t)(JSON_ALIGN - 1);
    if (padded == 0) padded = JSON_ALIGN;

    if (padded > JSON_BLOCK_SIZE / 4) {
        /* Big request: dedicated block, leaves the shared block untouched. */
        b = (json_block *)malloc(JSON_BLOCK_HDR + padded);
        if (!b) return NULL;
        b->next = a->head;
        a->head = b;
        return (char *)b + JSON_BLOCK_HDR;
    }

    if (padded > a->avail) {
        b = (json_block *)malloc(JSON_BLOCK_HDR + JSON_BLOCK_SIZE);
        if (!b) return NULL;
        b->next = a->head;
        a->head = b;
        a->cur = (char *)b + JSON_BLOCK_HDR;
        a->avail = JSON_BLOCK_SIZE;
    }
    ptr = a->cur;
    a->cur += padded;
    a->avail -= padded;
    return ptr;
}

static void json_arena_free(json_arena *a)
{
    json_block *b = a->head;
    while (b) {
        json_block *next = b->next;
        free(b);
        b = next;
    }
    a->head = NULL;
    a->cur = NULL;
    a->avail = 0;
}

/* ------------------------------------------------------------------------ */
/* Scratch stack (temporary storage for container children)                  */
/* ------------------------------------------------------------------------ */

typedef struct {
    void *data;
    size_t count;
    size_t cap;
    size_t elem; /* element size in bytes */
} json_stack;

static void *json_stack_push(json_stack *s)
{
    if (s->count == s->cap) {
        size_t ncap = s->cap ? s->cap * 2 : 16;
        void *nd;
        if (ncap > SIZE_MAX / s->elem) return NULL;
        nd = realloc(s->data, ncap * s->elem);
        if (!nd) return NULL;
        s->data = nd;
        s->cap = ncap;
    }
    return (char *)s->data + (s->count++) * s->elem;
}

/* ------------------------------------------------------------------------ */
/* Parser context                                                            */
/* ------------------------------------------------------------------------ */

typedef struct {
    const char *base; /* start of the input buffer, for error offsets */
    const char *cur;
    const char *end;
    json_arena *arena;
    int depth;
    json_stack vals;    /* json_val       children of arrays being parsed  */
    json_stack members; /* json_member    children of objects being parsed */
    json_read_err err;
} json_ctx;

/* Record the first error (pos is relative to the start of the input). */
static bool json_fail(json_ctx *ctx, const char *at, json_read_code code,
                      const char *msg)
{
    if (ctx->err.code == JSON_READ_SUCCESS) {
        ctx->err.code = code;
        ctx->err.msg = msg;
        ctx->err.pos = (size_t)(at - ctx->base);
    }
    return false;
}

#define json_fail_oom(ctx) \
    json_fail((ctx), (ctx)->cur, JSON_READ_ERROR_MEMORY_ALLOCATION, "out of memory")

static json_val *json_make_val(json_ctx *ctx)
{
    json_val *v = (json_val *)json_arena_alloc(ctx->arena, sizeof(*v));
    if (v) memset(v, 0, sizeof(*v));
    return v;
}

static void json_skip_ws(json_ctx *ctx)
{
    while (ctx->cur < ctx->end) {
        char c = *ctx->cur;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
            ctx->cur++;
        else
            break;
    }
}

/* ------------------------------------------------------------------------ */
/* Strings                                                                   */
/* ------------------------------------------------------------------------ */

/* Reads exactly 4 hex digits at s (without advancing anything). */
static bool json_read_hex4(const char *s, const char *lim, unsigned *out)
{
    unsigned value = 0;
    if (lim - s < 4) return false;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        value = (value << 4) | (unsigned)d;
    }
    *out = value;
    return true;
}

static char *json_append_utf8(char *p, char *end, unsigned cp)
{
    if (cp < 0x80) {
        if (end - p < 1) return NULL;
        *p++ = (char)cp;
    } else if (cp < 0x800) {
        if (end - p < 2) return NULL;
        *p++ = (char)(0xC0 | (cp >> 6));
        *p++ = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        if (end - p < 3) return NULL;
        *p++ = (char)(0xE0 | (cp >> 12));
        *p++ = (char)(0x80 | ((cp >> 6) & 0x3F));
        *p++ = (char)(0x80 | (cp & 0x3F));
    } else {
        if (end - p < 4) return NULL;
        *p++ = (char)(0xF0 | (cp >> 18));
        *p++ = (char)(0x80 | ((cp >> 12) & 0x3F));
        *p++ = (char)(0x80 | ((cp >> 6) & 0x3F));
        *p++ = (char)(0x80 | (cp & 0x3F));
    }
    return p;
}

/* Length of the well-formed UTF-8 sequence at s (limit e), or 0 if invalid.
 * Rejects overlong forms, UTF-16 surrogates and code points > U+10FFFF. */
static size_t json_utf8_len(const unsigned char *s, const unsigned char *e)
{
    unsigned char c = s[0];
    if (c < 0x80) return 1;
    if (c >= 0xC2 && c <= 0xDF) {
        if (e - s < 2 || (s[1] & 0xC0) != 0x80) return 0;
        return 2;
    }
    if (c >= 0xE0 && c <= 0xEF) {
        if (e - s < 3 || (s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80) return 0;
        if (c == 0xE0 && s[1] < 0xA0) return 0; /* overlong  */
        if (c == 0xED && s[1] >= 0xA0) return 0; /* surrogate */
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4) {
        if (e - s < 4 || (s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80 ||
            (s[3] & 0xC0) != 0x80)
            return 0;
        if (c == 0xF0 && s[1] < 0x90) return 0; /* overlong  */
        if (c == 0xF4 && s[1] >= 0x90) return 0; /* > U+10FFFF */
        return 4;
    }
    return 0;
}
/* Parse a JSON string; ctx->cur points at the opening quote. */
static bool json_parse_string(json_ctx *ctx, json_val *out)
{
    const char *start = ctx->cur; /* opening quote */
    const char *q = start + 1;
    size_t max;
    char *buf, *p;

    /* Find the closing quote first. The decoded string is never longer than
     * the raw text between the quotes (escapes only shrink), so that length
     * is an exact upper bound for the buffer. */
    while (q < ctx->end && *q != '"') {
        if (*q == '\\' && ++q >= ctx->end) break;
        q++;
    }
    if (q >= ctx->end)
        return json_fail(ctx, start, JSON_READ_ERROR_INVALID_STRING,
                         "unterminated string");

    max = (size_t)(q - (start + 1));
    buf = (char *)json_arena_alloc(ctx->arena, max + 1);
    if (!buf) return json_fail_oom(ctx);
    p = buf;
    ctx->cur = start + 1;

    while (ctx->cur < q) {
        const char *at = ctx->cur;
        unsigned char c = (unsigned char)*ctx->cur++;

        if (c == '\\') {
            char e;
            if (ctx->cur >= q)
                return json_fail(ctx, at, JSON_READ_ERROR_INVALID_STRING,
                                 "unterminated escape");
            e = *ctx->cur++;
            switch (e) {
                case '"':  *p++ = '"'; break;
                case '\\': *p++ = '\\'; break;
                case '/':  *p++ = '/'; break;
                case 'b':  *p++ = '\b'; break;
                case 'f':  *p++ = '\f'; break;
                case 'n':  *p++ = '\n'; break;
                case 'r':  *p++ = '\r'; break;
                case 't':  *p++ = '\t'; break;
                case 'u': {
                    unsigned cp, low;
                    char *np;
                    if (!json_read_hex4(ctx->cur, q, &cp))
                        return json_fail(ctx, at, JSON_READ_ERROR_INVALID_STRING,
                                         "invalid unicode escape");
                    ctx->cur += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (q - ctx->cur < 6 || ctx->cur[0] != '\\' ||
                            ctx->cur[1] != 'u')
                            return json_fail(ctx, at, JSON_READ_ERROR_INVALID_STRING,
                                             "lone high surrogate");
                        if (!json_read_hex4(ctx->cur + 2, q, &low) ||
                            low < 0xDC00 || low > 0xDFFF)
                            return json_fail(ctx, at, JSON_READ_ERROR_INVALID_STRING,
                                             "invalid low surrogate");
                        cp = 0x10000u + ((cp - 0xD800u) << 10) + (low - 0xDC00u);
                        ctx->cur += 6;
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return json_fail(ctx, at, JSON_READ_ERROR_INVALID_STRING,
                                         "lone low surrogate");
                    }
                    np = json_append_utf8(p, buf + max, cp);
                    if (!np)
                        return json_fail(ctx, at, JSON_READ_ERROR_INVALID_STRING,
                                         "string buffer overflow");
                    p = np;
                    break;
                }
                default:
                    return json_fail(ctx, at, JSON_READ_ERROR_INVALID_STRING,
                                     "invalid escape");
            }
        } else if (c < 0x20) {
            return json_fail(ctx, at, JSON_READ_ERROR_INVALID_STRING,
                             "raw control character in string");
        } else if (c >= 0x80) {
#if JSON_VALIDATE_UTF8
            size_t n = json_utf8_len((const unsigned char *)at,
                                     (const unsigned char *)q);
            if (!n)
                return json_fail(ctx, at, JSON_READ_ERROR_INVALID_STRING,
                                 "invalid UTF-8");
            memcpy(p, at, n);
            p += n;
            ctx->cur = at + n;
#else
            *p++ = (char)c;
#endif
        } else {
            *p++ = (char)c;
        }
    }

    ctx->cur = q + 1; /* skip closing quote */
    *p = '\0';
    out->type = JSON_STRING;
    out->as.string.ptr = buf;
    out->as.string.len = (size_t)(p - buf);
    return true;
}

/* ------------------------------------------------------------------------ */
/* Numbers / literals                                                        */
/* ------------------------------------------------------------------------ */

/*
 * Grammar: -? (0 | [1-9][0-9]*) (. [0-9]+)? ([eE] [+-]? [0-9]+)?
 * Integers that fit in uint64 or int64 are kept exactly; everything else
 * is converted with strtod() after translating JSON's decimal point if needed.
 */
static bool json_parse_number(json_ctx *ctx, json_val *out)
{
    const char *start = ctx->cur;
    const char *p = start;
    const char *dot = NULL;
    bool neg = false;
    bool integral = true;
    bool fits = true;
    uint64_t iv = 0;

    if (*p == '-') { neg = true; p++; }
    if (p >= ctx->end || !JSON_IS_DIGIT(*p))
        return json_fail(ctx, start, JSON_READ_ERROR_INVALID_NUMBER, "invalid number");

    if (*p == '0') {
        p++;
        if (p < ctx->end && JSON_IS_DIGIT(*p))
            return json_fail(ctx, start, JSON_READ_ERROR_INVALID_NUMBER,
                             "leading zeros are not allowed");
    } else {
        while (p < ctx->end && JSON_IS_DIGIT(*p)) {
            unsigned d = (unsigned)(*p - '0');
            if (fits) {
                if (iv > (UINT64_MAX - d) / 10) fits = false;
                else iv = iv * 10 + d;
            }
            p++;
        }
    }

    if (p < ctx->end && *p == '.') {
        dot = p;
        integral = false;
        p++;
        if (p >= ctx->end || !JSON_IS_DIGIT(*p))
            return json_fail(ctx, start, JSON_READ_ERROR_INVALID_NUMBER, "invalid number");
        while (p < ctx->end && JSON_IS_DIGIT(*p)) p++;
    }

    if (p < ctx->end && (*p == 'e' || *p == 'E')) {
        integral = false;
        p++;
        if (p < ctx->end && (*p == '+' || *p == '-')) p++;
        if (p >= ctx->end || !JSON_IS_DIGIT(*p))
            return json_fail(ctx, start, JSON_READ_ERROR_INVALID_NUMBER, "invalid number");
        while (p < ctx->end && JSON_IS_DIGIT(*p)) p++;
    }

    ctx->cur = p;

    if (integral && !neg && fits) {
        out->type = JSON_NUMBER;
        out->is_uinteger = true;
        out->as.uinteger = iv;
        return true;
    }
    if (integral && neg && fits && iv && iv <= (uint64_t)INT64_MAX + 1) {
        out->type = JSON_NUMBER;
        out->is_sinteger = true;
        out->as.sinteger = -(int64_t)(iv - 1) - 1;
        return true;
    }

    {
        char small[64];
        size_t len = (size_t)(p - start);
        char *tmp = small;
        char *end;
        const char *decimal = dot ? localeconv()->decimal_point : ".";
        size_t decimal_len = strlen(decimal);
        bool translate = decimal_len != 1 || decimal[0] != '.';

        if (translate) {
            if (decimal_len > SIZE_MAX - len) return json_fail_oom(ctx);
            len = len - 1 + decimal_len;
        }
        if (len >= sizeof(small)) {
            tmp = (char *)malloc(len + 1);
            if (!tmp) return json_fail_oom(ctx);
        }
        if (translate) {
            size_t prefix = (size_t)(dot - start);
            memcpy(tmp, start, prefix);
            memcpy(tmp + prefix, decimal, decimal_len);
            memcpy(tmp + prefix + decimal_len, dot + 1, (size_t)(p - dot - 1));
        } else {
            memcpy(tmp, start, len);
        }
        tmp[len] = '\0';

        double d = strtod(tmp, &end);
        bool complete = end == tmp + len;
        if (tmp != small) free(tmp);
        if (!complete)
            return json_fail(ctx, start, JSON_READ_ERROR_INVALID_NUMBER, "invalid number");
        if (!isfinite(d))
            return json_fail(ctx, start, JSON_READ_ERROR_INVALID_NUMBER,
                             "number out of range");
        out->type = JSON_NUMBER;
        out->is_uinteger = false;
        out->as.number = d;
    }
    return true;
}

static bool json_parse_literal(json_ctx *ctx, json_val *out, const char *lit,
                               json_type type)
{
    const char *start = ctx->cur;
    while (*lit) {
        if (ctx->cur >= ctx->end || *ctx->cur != *lit)
            return json_fail(ctx, start, JSON_READ_ERROR_LITERAL, "invalid literal");
        lit++;
        ctx->cur++;
    }
    out->type = type;
    return true;
}

/* ------------------------------------------------------------------------ */
/* Containers                                                                */
/* ------------------------------------------------------------------------ */

static bool json_parse_value(json_ctx *ctx, json_val *out);

/* Where a value is required (array element, object value), a structural
 * delimiter means the value is missing, so report a structure error rather
 * than json_parse_value's generic unexpected-character. End-of-input and
 * other invalid characters keep their own codes. */
static bool json_require_value(json_ctx *ctx)
{
    char c;
    json_skip_ws(ctx);
    if (ctx->cur >= ctx->end)
        return json_fail(ctx, ctx->cur, JSON_READ_ERROR_UNEXPECTED_END,
                         "unexpected end of input");
    c = *ctx->cur;
    if (c == ',' || c == ']' || c == '}')
        return json_fail(ctx, ctx->cur, JSON_READ_ERROR_JSON_STRUCTURE,
                         "expected a value");
    return true;
}

static bool json_parse_array(json_ctx *ctx, json_val *out)
{
    size_t base = ctx->vals.count;
    size_t n;
    json_val *items = NULL;

    ctx->cur++; /* skip '[' */
    json_skip_ws(ctx);
    if (ctx->cur < ctx->end && *ctx->cur == ']') {
        ctx->cur++;
        out->type = JSON_ARRAY;
        return true;
    }

    for (;;) {
        json_val item;
        json_val *slot;

        if (!json_require_value(ctx)) return false;
        if (!json_parse_value(ctx, &item)) return false;
        slot = (json_val *)json_stack_push(&ctx->vals);
        if (!slot) return json_fail_oom(ctx);
        *slot = item;

        json_skip_ws(ctx);
        if (ctx->cur >= ctx->end)
            return json_fail(ctx, ctx->cur, JSON_READ_ERROR_UNEXPECTED_END,
                             "unterminated array");
        if (*ctx->cur == ',') { ctx->cur++; continue; }
        if (*ctx->cur == ']') { ctx->cur++; break; }
        return json_fail(ctx, ctx->cur, JSON_READ_ERROR_JSON_STRUCTURE,
                         "expected ',' or ']' in array");
    }

    n = ctx->vals.count - base;
    items = (json_val *)json_arena_alloc(ctx->arena, n * sizeof(*items));
    if (!items) return json_fail_oom(ctx);
    memcpy(items, (json_val *)ctx->vals.data + base, n * sizeof(*items));
    ctx->vals.count = base;

    out->type = JSON_ARRAY;
    out->as.array.items = items;
    out->as.array.count = n;
    return true;
}

static bool json_parse_object(json_ctx *ctx, json_val *out)
{
    size_t base = ctx->members.count;
    size_t n;
    json_member *members;

    ctx->cur++; /* skip '{' */
    json_skip_ws(ctx);
    if (ctx->cur < ctx->end && *ctx->cur == '}') {
        ctx->cur++;
        out->type = JSON_OBJECT;
        return true;
    }

    for (;;) {
        json_val *key, *value;
        json_member *m;

        json_skip_ws(ctx);
        if (ctx->cur >= ctx->end)
            return json_fail(ctx, ctx->cur, JSON_READ_ERROR_UNEXPECTED_END,
                             "unterminated object");
        if (*ctx->cur != '"')
            return json_fail(ctx, ctx->cur, JSON_READ_ERROR_JSON_STRUCTURE,
                             "object key must be a string");

        key = json_make_val(ctx);
        if (!key) return json_fail_oom(ctx);
        if (!json_parse_string(ctx, key)) return false;

        json_skip_ws(ctx);
        if (ctx->cur >= ctx->end || *ctx->cur != ':')
            return json_fail(ctx, ctx->cur, JSON_READ_ERROR_JSON_STRUCTURE,
                             "expected ':' after object key");
        ctx->cur++;

        if (!json_require_value(ctx)) return false;
        value = json_make_val(ctx);
        if (!value) return json_fail_oom(ctx);
        if (!json_parse_value(ctx, value)) return false;
        key->next = value; /* mirrors yyjson: key->next is the paired value */

        m = (json_member *)json_stack_push(&ctx->members);
        if (!m) return json_fail_oom(ctx);
        m->key = key;
        m->value = value;

        json_skip_ws(ctx);
        if (ctx->cur >= ctx->end)
            return json_fail(ctx, ctx->cur, JSON_READ_ERROR_UNEXPECTED_END,
                             "unterminated object");
        if (*ctx->cur == ',') { ctx->cur++; continue; }
        if (*ctx->cur == '}') { ctx->cur++; break; }
        return json_fail(ctx, ctx->cur, JSON_READ_ERROR_JSON_STRUCTURE,
                         "expected ',' or '}' in object");
    }

    n = ctx->members.count - base;
    members = (json_member *)json_arena_alloc(ctx->arena, n * sizeof(*members));
    if (!members) return json_fail_oom(ctx);
    memcpy(members, (json_member *)ctx->members.data + base, n * sizeof(*members));
    ctx->members.count = base;

    out->type = JSON_OBJECT;
    out->as.object.members = members;
    out->as.object.count = n;
    return true;
}

static bool json_parse_value(json_ctx *ctx, json_val *out)
{
    char c;

    memset(out, 0, sizeof(*out));
    json_skip_ws(ctx);
    if (ctx->cur >= ctx->end)
        return json_fail(ctx, ctx->cur, JSON_READ_ERROR_UNEXPECTED_END,
                         "unexpected end of input");

    c = *ctx->cur;
    switch (c) {
        case '{':
        case '[': {
            bool ok;
            if (ctx->depth >= XUI_JSON_MAX_DEPTH)
                return json_fail(ctx, ctx->cur, JSON_READ_ERROR_DEPTH,
                                 "nesting too deep");
            ctx->depth++;
            ok = (c == '{') ? json_parse_object(ctx, out) : json_parse_array(ctx, out);
            ctx->depth--;
            return ok;
        }
        case '"': return json_parse_string(ctx, out);
        case 't': return json_parse_literal(ctx, out, "true", JSON_TRUE);
        case 'f': return json_parse_literal(ctx, out, "false", JSON_FALSE);
        case 'n': return json_parse_literal(ctx, out, "null", JSON_NULL);
        default:
            if (c == '-' || JSON_IS_DIGIT(c)) return json_parse_number(ctx, out);
            return json_fail(ctx, ctx->cur, JSON_READ_ERROR_UNEXPECTED_CHARACTER,
                             "unexpected character");
    }
}

/* ------------------------------------------------------------------------ */
/* Public API                                                                */
/* ------------------------------------------------------------------------ */

json_doc *json_read(const char *dat, size_t len, json_read_err *err)
{
    json_read_err local_err;
    json_arena arena = {NULL, NULL, 0};
    json_ctx ctx;
    json_doc *doc;
    json_val *root;

    if (!err) err = &local_err;
    err->code = JSON_READ_SUCCESS;
    err->msg = NULL;
    err->pos = 0;

    if (!dat || !len) {
        err->code = JSON_READ_ERROR_EMPTY_CONTENT;
        err->msg = "empty content";
        return NULL;
    }

    memset(&ctx, 0, sizeof(ctx));
    ctx.base = dat;
    ctx.cur = dat;
    ctx.end = dat + len;
    ctx.arena = &arena;
    ctx.vals.elem = sizeof(json_val);
    ctx.members.elem = sizeof(json_member);

    /* Skip a UTF-8 byte order mark (common in files saved on Windows). */
    if (len >= 3 && (unsigned char)dat[0] == 0xEF && (unsigned char)dat[1] == 0xBB &&
        (unsigned char)dat[2] == 0xBF)
        ctx.cur += 3;

    json_skip_ws(&ctx);
    if (ctx.cur >= ctx.end) {
        json_fail(&ctx, ctx.cur, JSON_READ_ERROR_EMPTY_CONTENT, "empty content");
        goto fail;
    }

    doc = (json_doc *)json_arena_alloc(&arena, sizeof(*doc));
    root = doc ? json_make_val(&ctx) : NULL;
    if (!root) {
        json_fail_oom(&ctx);
        goto fail;
    }

    if (!json_parse_value(&ctx, root)) goto fail;

    json_skip_ws(&ctx);
    if (ctx.cur < ctx.end) {
        json_fail(&ctx, ctx.cur, JSON_READ_ERROR_UNEXPECTED_CONTENT, "trailing content");
        goto fail;
    }

    doc->root = root;
    doc->arena = arena; /* doc itself lives inside the arena it now owns */
    free(ctx.vals.data);
    free(ctx.members.data);
    return doc;

fail:
    *err = ctx.err;
    if (err->code == JSON_READ_SUCCESS) { /* defensive: never fail silently */
        err->code = JSON_READ_ERROR_MEMORY_ALLOCATION;
        err->msg = "out of memory";
    }
    free(ctx.vals.data);
    free(ctx.members.data);
    json_arena_free(&arena);
    return NULL;
}

void json_doc_free(json_doc *doc)
{
    json_arena arena;
    if (!doc) return;
    /* doc lives inside the arena: copy the arena out before freeing it. */
    arena = doc->arena;
    json_arena_free(&arena);
}

json_val *json_doc_get_root(json_doc *doc)
{
    return doc ? doc->root : NULL;
}

bool json_is_obj(json_val *value) { return value && value->type == JSON_OBJECT; }
bool json_is_arr(json_val *value) { return value && value->type == JSON_ARRAY; }
bool json_is_bool(json_val *value) {
    return value && (value->type == JSON_TRUE || value->type == JSON_FALSE);
}
bool json_is_uint(json_val *value) {
    return value && value->type == JSON_NUMBER && value->is_uinteger;
}
bool json_is_num(json_val *value) { return value && value->type == JSON_NUMBER; }
size_t json_obj_size(json_val *value) {
    return value && value->type == JSON_OBJECT ? value->as.object.count : 0;
}
size_t json_arr_size(json_val *value) {
    return value && value->type == JSON_ARRAY ? value->as.array.count : 0;
}

json_val *json_obj_get(json_val *obj, const char *key)
{
    size_t klen;
    if (!obj || obj->type != JSON_OBJECT || !key) return NULL;
    klen = strlen(key);
    for (size_t i = 0; i < obj->as.object.count; i++) {
        json_val *k = obj->as.object.members[i].key;
        if (k->as.string.len == klen && memcmp(k->as.string.ptr, key, klen) == 0)
            return obj->as.object.members[i].value;
    }
    return NULL;
}

json_obj_iter json_obj_iter_with(json_val *obj)
{
    return (json_obj_iter){json_is_obj(obj) ? obj : NULL, 0};
}

json_val *json_obj_iter_next(json_obj_iter *iter)
{
    if (!iter || !iter->obj || iter->obj->type != JSON_OBJECT) return NULL;
    if (iter->index >= iter->obj->as.object.count) return NULL;
    return iter->obj->as.object.members[iter->index++].key;
}

json_val *json_obj_iter_get_val(json_val *key)
{
    return key && key->type == JSON_STRING ? key->next : NULL;
}

json_arr_iter json_arr_iter_with(json_val *arr)
{
    if (!json_is_arr(arr)) return (json_arr_iter){NULL, 0, 0};
    return (json_arr_iter){arr->as.array.items, 0, arr->as.array.count};
}

json_val *json_arr_iter_next(json_arr_iter *iter)
{
    if (!iter || !iter->items || iter->index >= iter->count) return NULL;
    return &iter->items[iter->index++];
}

const char *json_get_str(json_val *value)
{
    return value && value->type == JSON_STRING ? value->as.string.ptr : NULL;
}

size_t json_get_len(json_val *value)
{
    return value && value->type == JSON_STRING ? value->as.string.len : 0;
}

double json_get_num(json_val *value)
{
    if (!value || value->type != JSON_NUMBER) return 0.0;
    if (value->is_sinteger) return (double)value->as.sinteger;
    return value->is_uinteger ? (double)value->as.uinteger : value->as.number;
}

bool json_get_bool(json_val *value)
{
    return value && value->type == JSON_TRUE;
}

uint64_t json_get_uint(json_val *value)
{
    double d;
    if (!value || value->type != JSON_NUMBER) return 0;
    if (value->is_uinteger) return value->as.uinteger;
    if (value->is_sinteger) return 0;
    d = value->as.number;
    if (!(d > 0.0)) return 0;                      /* negative, -0.0 or NaN */
    if (d >= 18446744073709551616.0) return UINT64_MAX; /* 2^64: saturate   */
    return (uint64_t)d;
}

bool json_equals_str(json_val *value, const char *str)
{
    size_t n;
    if (!value || value->type != JSON_STRING || !str) return false;
    n = strlen(str);
    return value->as.string.len == n && memcmp(value->as.string.ptr, str, n) == 0;
}

/* Compact JSON writer. */
typedef struct {
    char *data;
    size_t len;
    size_t capacity;
    bool pretty;
} json_output;

static bool json_output_append(json_output *out, const char *data, size_t len)
{
    if (len > SIZE_MAX - out->len) return false;
    size_t needed = out->len + len;
    if (needed > out->capacity) {
        size_t capacity = out->capacity ? out->capacity : 256;
        while (capacity < needed) {
            if (capacity > SIZE_MAX / 2) {
                capacity = needed;
                break;
            }
            capacity *= 2;
        }
        char *buffer = realloc(out->data, capacity);
        if (!buffer) return false;
        out->data = buffer;
        out->capacity = capacity;
    }
    memcpy(out->data + out->len, data, len);
    out->len = needed;
    return true;
}

static bool json_write_string(json_output *out, const json_val *value)
{
    static const char hex[] = "0123456789abcdef";
    const unsigned char *p = (const unsigned char *)value->as.string.ptr;
    if (!p || !json_output_append(out, "\"", 1)) return false;
    const unsigned char *end = p + value->as.string.len;
    while (p < end) {
        unsigned char c = *p;
        if (c < 0x20) {
            const char escape[] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 15]};
            if (!json_output_append(out, escape, sizeof(escape))) return false;
            ++p;
        } else if (c == '"' || c == '\\') {
            const char escape[] = {'\\', (char)c};
            if (!json_output_append(out, escape, sizeof(escape))) return false;
            ++p;
        } else {
            size_t len = json_utf8_len(p, end);
            if (!len || !json_output_append(out, (const char *)p, len)) return false;
            p += len;
        }
    }
    return json_output_append(out, "\"", 1);
}

static bool json_write_number(json_output *out, const json_val *value)
{
    char text[128];
    int len;
    if (value->is_uinteger || value->is_sinteger) {
        len = value->is_uinteger ? snprintf(text, sizeof(text), "%" PRIu64, value->as.uinteger) :
            snprintf(text, sizeof(text), "%" PRId64, value->as.sinteger);
        return len > 0 && (size_t)len < sizeof(text) &&
            json_output_append(out, text, (size_t)len);
    }

    if (!isfinite(value->as.number)) return false;
    len = snprintf(text, sizeof(text), "%.*g", DBL_DECIMAL_DIG, value->as.number);
    if (len <= 0 || (size_t)len >= sizeof(text)) return false;

    char *suffix = text + strspn(text, "-0123456789");
    if (!*suffix) {
        /* Keep whole-valued doubles distinct from unsigned integers. */
        return json_output_append(out, text, (size_t)len) &&
            json_output_append(out, ".0", 2);
    }
    if (*suffix == 'e' || *suffix == 'E') return json_output_append(out, text, (size_t)len);

    const char *decimal = localeconv()->decimal_point;
    size_t decimal_len = strlen(decimal);
    if (!decimal_len || strncmp(suffix, decimal, decimal_len) != 0) return false;
    return json_output_append(out, text, (size_t)(suffix - text)) &&
        json_output_append(out, ".", 1) &&
        json_output_append(out, suffix + decimal_len,
                           (size_t)(text + len - suffix - decimal_len));
}

static bool json_write_indent(json_output *out, unsigned depth)
{
    if (!out->pretty) return true;
    if (!json_output_append(out, "\n", 1)) return false;
    for (unsigned i = 0; i < depth; ++i) {
        if (!json_output_append(out, "  ", 2)) return false;
    }
    return true;
}

static bool json_write_value(json_output *out, const json_val *value, unsigned depth)
{
    if (!value) return false;
    switch (value->type) {
        case JSON_NULL: return json_output_append(out, "null", 4);
        case JSON_FALSE: return json_output_append(out, "false", 5);
        case JSON_TRUE: return json_output_append(out, "true", 4);
        case JSON_NUMBER: return json_write_number(out, value);
        case JSON_STRING: return json_write_string(out, value);
        case JSON_ARRAY: {
            const json_val *items = value->as.array.items;
            size_t count = value->as.array.count;
            if (depth >= XUI_JSON_MAX_DEPTH || (count && !items) ||
                !json_output_append(out, "[", 1)) return false;
            for (size_t i = 0; i < count; ++i) {
                if ((i && !json_output_append(out, ",", 1)) ||
                    !json_write_indent(out, depth + 1) ||
                    !json_write_value(out, &items[i], depth + 1)) return false;
            }
            return (!count || json_write_indent(out, depth)) && json_output_append(out, "]", 1);
        }
        case JSON_OBJECT: {
            const json_member *members = value->as.object.members;
            size_t count = value->as.object.count;
            if (depth >= XUI_JSON_MAX_DEPTH || (count && !members) ||
                !json_output_append(out, "{", 1)) return false;
            for (size_t i = 0; i < count; ++i) {
                const json_val *key = members[i].key;
                if (!key || key->type != JSON_STRING ||
                    (i && !json_output_append(out, ",", 1)) ||
                    !json_write_indent(out, depth + 1) ||
                    !json_write_string(out, key) ||
                    !json_output_append(out, ": ", out->pretty ? 2 : 1) ||
                    !json_write_value(out, members[i].value, depth + 1)) return false;
            }
            return (!count || json_write_indent(out, depth)) && json_output_append(out, "}", 1);
        }
        default: return false;
    }
}

static char *json_write_output(const json_val *value, size_t *len, bool pretty)
{
    json_output out = {.pretty = pretty};
    if (len) *len = 0;
    if (!json_write_value(&out, value, 0) || !json_write_indent(&out, 0) ||
        !json_output_append(&out, "", 1)) {
        free(out.data);
        return NULL;
    }
    if (len) *len = out.len - 1;
    return out.data;
}

char *json_write(const json_val *value, size_t *len)
{
    return json_write_output(value, len, false);
}

char *json_write_pretty(const json_val *value, size_t *len)
{
    return json_write_output(value, len, true);
}
