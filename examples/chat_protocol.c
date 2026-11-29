#include "chat_protocol.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct codua_chat_packet {
    codua_chat_reply reply;
    const char *workspace;
    bool has_catalog;
    codua_chat_catalog catalog;
    char *row_ids;
    xui_tree_node *rows;
    xui_text_style *styles;
    char bytes[];
};

static const char catalog_header[] = "xui-history-2";
static const char packet_end[] = "\nxui-packet-end\n";

char *codua_chat_encode_request(const char *id, const char *action, unsigned profile, const char *text)
{
    static const char format[] = "XUI_SESSION %s %s %u\n%s\nXUI_REQUEST_END\n";
    const size_t id_length = strspn(id, "abcdefghijklmnopqrstuvwxyz0123456789");
    const size_t action_length = strspn(action, "abcdefghijklmnopqrstuvwxyz");
    if (!id_length || id[id_length] || !action_length || action[action_length]) return NULL;
    const int length = snprintf(NULL, 0, format, id, action, profile, text);
    if (length < 0) return NULL;
    const size_t capacity = (size_t)length + 1;
    char *bytes = malloc(capacity);
    if (!bytes) return NULL;
    if (snprintf(bytes, capacity, format, id, action, profile, text) != length) {
        free(bytes);
        return NULL;
    }
    return bytes;
}

const codua_chat_reply *codua_chat_packet_reply(const codua_chat_packet *packet)
{
    return packet && packet->reply.token ? &packet->reply : NULL;
}

const codua_chat_catalog *codua_chat_packet_catalog(const codua_chat_packet *packet)
{
    return packet && packet->has_catalog ? &packet->catalog : NULL;
}

const char *codua_chat_packet_workspace(const codua_chat_packet *packet)
{
    return packet ? packet->workspace : NULL;
}

void codua_chat_packet_dispose(codua_chat_packet **handle)
{
    if (!handle || !*handle) return;
    codua_chat_packet *packet = *handle;
    free(packet->catalog.profiles);
    free(packet->catalog.rows);
    free(packet->rows);
    for (size_t i = 0; i < packet->reply.row_count; ++i) free((void *)packet->styles[i].bold);
    free(packet->styles);
    free(packet->row_ids);
    free(packet);
    *handle = NULL;
}

static char *take_field(char **rest, char separator)
{
    char *field = *rest;
    if (!field) return NULL;
    char *end = strchr(field, separator);
    if (end) *end++ = '\0';
    *rest = end;
    return field;
}

static char *next_line(char **rest)
{
    return *rest && **rest ? take_field(rest, '\n') : NULL;
}

static bool is_line(const char *line, const char *expected)
{
    return line && strcmp(line, expected) == 0;
}

static bool unescape_text(char *text, bool allow_tabs)
{
    char *out = text;
    for (const char *in = text; *in; ++in) {
        if (*in != '\\') {
            *out++ = *in;
        } else if (*++in == 'n') {
            *out++ = '\n';
        } else if (*in == '\\') {
            *out++ = '\\';
        } else if (*in == 't' && allow_tabs) {
            *out++ = '\t';
        } else {
            return false;
        }
    }
    *out = '\0';
    return true;
}

static void *grow_array(void *items, size_t count, size_t *capacity, size_t element_size)
{
    if (count < *capacity) return items;
    if (*capacity > SIZE_MAX / 2) return NULL;
    const size_t size = *capacity ? *capacity * 2 : 8;
    if (size > SIZE_MAX / element_size) return NULL;
    void *grown = realloc(items, size * element_size);
    if (grown) *capacity = size;
    return grown;
}

static bool read_offset(const char **rest, size_t *value)
{
    const char *p = *rest;
    if (*p < '0' || *p > '9') return false;
    size_t n = 0;
    do {
        const unsigned digit = (unsigned)(*p++ - '0');
        if (n > (SIZE_MAX - digit) / 10) return false;
        n = n * 10 + digit;
    } while (*p >= '0' && *p <= '9');
    *rest = p;
    *value = n;
    return true;
}

static codua_chat_packet_result read_markdown(char **label, xui_text_style *style)
{
    static const char *const kinds[] = {"paragraph", "heading", "list", "quote", "rule", "code"};
    char *fields = *label;
    const char *kind = take_field(&fields, '\t');
    const char *heading = take_field(&fields, '\t');
    char *language = take_field(&fields, '\t');
    const char *ranges = take_field(&fields, '\t');
    if (!fields || !unescape_text(fields, true) || !unescape_text(language, false) ||
        strchr(language, '\n') || strchr(fields, '\r') || strchr(language, '\r')) return CODUA_CHAT_PACKET_INVALID;
    size_t i = 0;
    while (i < sizeof(kinds) / sizeof(*kinds) && strcmp(kind, kinds[i]) != 0) ++i;
    if (i == sizeof(kinds) / sizeof(*kinds) || heading[0] < '0' || heading[0] > '6' || heading[1] ||
        ((i == XUI_TEXT_HEADING) != (heading[0] != '0')) || (i != XUI_TEXT_CODE && *language)) {
        return CODUA_CHAT_PACKET_INVALID;
    }
    if ((i == XUI_TEXT_CODE || i == XUI_TEXT_RULE) && *ranges) return CODUA_CHAT_PACKET_INVALID;
    if (i == XUI_TEXT_RULE && *fields) return CODUA_CHAT_PACKET_INVALID;
    const size_t length = strlen(fields);
    size_t capacity = 0, previous_end = 0;
    while (*ranges) {
        xui_text_span span;
        if (!read_offset(&ranges, &span.start) || *ranges++ != ':' || !read_offset(&ranges, &span.end) ||
            span.start < previous_end || span.start >= span.end || span.end > length ||
            ((unsigned char)fields[span.start] & 0xc0) == 0x80 ||
            ((unsigned char)fields[span.end] & 0xc0) == 0x80 ||
            (*ranges && (*ranges != ',' || !ranges[1]))) return CODUA_CHAT_PACKET_INVALID;
        xui_text_span *spans = grow_array((void *)style->bold, style->bold_count, &capacity, sizeof(*spans));
        if (!spans) return CODUA_CHAT_PACKET_NO_MEMORY;
        style->bold = spans;
        spans[style->bold_count++] = span;
        previous_end = span.end;
        if (*ranges) ++ranges;
    }
    style->kind = (xui_text_block_kind)i;
    style->heading = (unsigned)(heading[0] - '0');
    style->language = i == XUI_TEXT_CODE ? (*language ? language : "代码") : NULL;
    *label = fields;
    return CODUA_CHAT_PACKET_OK;
}

static codua_chat_packet_result read_catalog(char **rest, bool embedded, codua_chat_catalog *catalog)
{
    size_t profile_capacity = 0, row_capacity = 0;
    bool has_workspace = false;
    char *line;
    while ((line = next_line(rest))) {
        if (strcmp(line, "xui-history-end") == 0) return CODUA_CHAT_PACKET_OK;
        if (line[0] == '\0' || line[1] != '\t') return CODUA_CHAT_PACKET_INVALID;
        if (line[0] == 'M') {
            const char **profiles = grow_array(catalog->profiles, catalog->profile_count,
                &profile_capacity, sizeof(*profiles));
            if (!profiles) return CODUA_CHAT_PACKET_NO_MEMORY;
            catalog->profiles = profiles;
            catalog->profiles[catalog->profile_count++] = line + 2;
            continue;
        }
        char *label = line + 2;
        const char *id = take_field(&label, '\t');
        if (!label || !*id) return CODUA_CHAT_PACKET_INVALID;
        const char *flags = NULL;
        if (line[0] == 'G') {
            has_workspace = true;
        } else {
            const size_t length = strspn(id, "0123456789abcdef");
            if (line[0] != 'S' || !has_workspace || id[length] || length % 2 != 0) {
                return CODUA_CHAT_PACKET_INVALID;
            }
            flags = take_field(&label, '\t');
            if (!label) return CODUA_CHAT_PACKET_INVALID;
        }
        codua_chat_catalog_row *rows = grow_array(catalog->rows, catalog->row_count, &row_capacity, sizeof(*rows));
        if (!rows) return CODUA_CHAT_PACKET_NO_MEMORY;
        catalog->rows = rows;
        catalog->rows[catalog->row_count++] = (codua_chat_catalog_row){id, label, flags};
    }
    return embedded ? CODUA_CHAT_PACKET_INVALID : CODUA_CHAT_PACKET_OK;
}

static codua_chat_packet_result read_preview(char *rest, const char *expected_token, codua_chat_packet *packet)
{
    if (!is_line(next_line(&rest), "xui-preview-2")) return CODUA_CHAT_PACKET_INVALID;
    codua_chat_reply *reply = &packet->reply;
    reply->token = next_line(&rest);
    const char *kind = next_line(&rest);
    reply->resolved_id = next_line(&rest);
    const char *title = next_line(&rest);
    const char *status = next_line(&rest);
    if (!reply->token || !*reply->token || !reply->resolved_id || !*reply->resolved_id ||
        !title || strncmp(title, "T\t", 2) != 0 || !status || strncmp(status, "I\t", 2) != 0) {
        return CODUA_CHAT_PACKET_INVALID;
    }
    if (is_line(kind, "idle")) reply->kind = CODUA_CHAT_IDLE;
    else if (is_line(kind, "stream")) reply->kind = CODUA_CHAT_STREAM;
    else if (is_line(kind, "sent")) reply->kind = CODUA_CHAT_SENT;
    else return CODUA_CHAT_PACKET_INVALID;
    if (expected_token && strcmp(reply->token, expected_token) != 0) return CODUA_CHAT_PACKET_STALE;
    reply->title = title + 2;
    reply->status = status + 2;

    size_t row_capacity = 0, style_capacity = 0;
    char *label_end = NULL;
    char *line = next_line(&rest);
    if (line && strncmp(line, "W\t", 2) == 0) {
        packet->workspace = line + 2;
        line = next_line(&rest);
    }
    while (line && (line[0] == 'L' || line[0] == 'C' || line[0] == 'U' || line[0] == 'M') && line[1] == '\t') {
        char *label = line + 2;
        const size_t length = strlen(label);
        if (line[0] == 'C') {
            if (!label_end) return CODUA_CHAT_PACKET_INVALID;
            // Reassemble a logical line in packet storage. The next record starts after the old terminator.
            memmove(label_end, label, length + 1);
            label_end += length;
        } else {
            const size_t index = reply->row_count;
            xui_tree_node *rows = grow_array(packet->rows, index, &row_capacity, sizeof(*rows));
            if (!rows) return CODUA_CHAT_PACKET_NO_MEMORY;
            packet->rows = rows;
            xui_text_style *styles = grow_array(packet->styles, index, &style_capacity, sizeof(*styles));
            if (!styles) return CODUA_CHAT_PACKET_NO_MEMORY;
            packet->styles = styles;
            styles[index] = (xui_text_style){0};
            ++reply->row_count;
            const bool user = line[0] == 'U';
            if (user && !unescape_text(label, false)) return CODUA_CHAT_PACKET_INVALID;
            if (line[0] == 'M') {
                const codua_chat_packet_result result = read_markdown(&label, &styles[index]);
                if (result != CODUA_CHAT_PACKET_OK) return result;
            }
            packet->rows[index] = (xui_tree_node){user ? "u" : NULL, label, 0, false};
            label_end = line[0] == 'L' ? label + length : NULL;
        }
        line = next_line(&rest);
    }
    if (!is_line(line, "xui-preview-end")) return CODUA_CHAT_PACKET_INVALID;
    line = next_line(&rest);
    if (is_line(line, catalog_header)) {
        if (reply->kind == CODUA_CHAT_STREAM) return CODUA_CHAT_PACKET_INVALID;
        const codua_chat_packet_result result = read_catalog(&rest, true, &packet->catalog);
        if (result != CODUA_CHAT_PACKET_OK) return result;
        packet->has_catalog = true;
        line = next_line(&rest);
    }
    if (!is_line(line, "xui-packet-end") || next_line(&rest)) return CODUA_CHAT_PACKET_INVALID;

    if (reply->row_count) {
        const size_t id_width = sizeof(size_t) * 3 + 3;
        if (reply->row_count > SIZE_MAX / id_width) return CODUA_CHAT_PACKET_NO_MEMORY;
        packet->row_ids = malloc(reply->row_count * id_width);
        if (!packet->row_ids) return CODUA_CHAT_PACKET_NO_MEMORY;
        for (size_t i = 0; i < reply->row_count; ++i) {
            char *id = packet->row_ids + i * id_width;
            snprintf(id, id_width, "%s%zu", packet->rows[i].id ? "u:" : "", i);
            packet->rows[i].id = id;
        }
    }
    reply->rows = packet->rows;
    reply->styles = packet->styles;
    return CODUA_CHAT_PACKET_OK;
}

static codua_chat_packet_result decode(const char *bytes, size_t size, bool preview,
    const char *expected_token, codua_chat_packet **output)
{
    if (!output || *output || (!bytes && size)) return CODUA_CHAT_PACKET_INVALID;
    if (size > SIZE_MAX - sizeof(codua_chat_packet) - 1) return CODUA_CHAT_PACKET_NO_MEMORY;
    if (preview && (size < sizeof(packet_end) - 1 ||
        memcmp(bytes + size - (sizeof(packet_end) - 1), packet_end, sizeof(packet_end) - 1) != 0)) {
        return CODUA_CHAT_PACKET_INCOMPLETE;
    }
    if (!size || memchr(bytes, 0, size)) return CODUA_CHAT_PACKET_INVALID;
    codua_chat_packet *packet = malloc(sizeof(*packet) + size + 1);
    if (!packet) return CODUA_CHAT_PACKET_NO_MEMORY;
    *packet = (codua_chat_packet){0};
    char *rest = packet->bytes;
    memcpy(rest, bytes, size);
    rest[size] = '\0';
    codua_chat_packet_result result;
    if (preview) {
        result = read_preview(rest, expected_token, packet);
    } else if (is_line(next_line(&rest), catalog_header)) {
        result = read_catalog(&rest, false, &packet->catalog);
        packet->has_catalog = result == CODUA_CHAT_PACKET_OK;
    } else {
        result = CODUA_CHAT_PACKET_INVALID;
    }
    if (result == CODUA_CHAT_PACKET_OK) *output = packet;
    else codua_chat_packet_dispose(&packet);
    return result;
}

codua_chat_packet_result codua_chat_decode_catalog(const char *bytes, size_t size, codua_chat_packet **packet)
{
    return decode(bytes, size, false, NULL, packet);
}

codua_chat_packet_result codua_chat_decode_preview(const char *bytes, size_t size,
    const char *expected_token, codua_chat_packet **packet)
{
    return decode(bytes, size, true, expected_token, packet);
}
