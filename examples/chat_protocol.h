#ifndef CODUA_CHAT_PROTOCOL_H
#define CODUA_CHAT_PROTOCOL_H

#include "chat_session.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CODUA_CHAT_PACKET_OK, CODUA_CHAT_PACKET_INCOMPLETE, CODUA_CHAT_PACKET_INVALID,
    CODUA_CHAT_PACKET_STALE, CODUA_CHAT_PACKET_NO_MEMORY
} codua_chat_packet_result;

typedef struct {
    const char *id;
    const char *label;
    const char *flags; /* NULL for a workspace. Sessions follow their workspace. */
} codua_chat_catalog_row;

typedef struct {
    const char **profiles;
    size_t profile_count;
    codua_chat_catalog_row *rows;
    size_t row_count;
} codua_chat_catalog;

typedef struct {
    codua_chat_reply reply;
    const char *workspace;
    bool has_catalog;
    codua_chat_catalog catalog;
    struct codua_chat_packet_storage *storage; /* Owned by the decoder. */
} codua_chat_packet;

/* Decode into a zero-initialized or disposed packet. The packet owns its
 * decoded data and must not be copied. On failure the destination is unchanged. */
codua_chat_packet_result codua_chat_decode_catalog(const char *bytes, size_t size, codua_chat_packet *packet);
codua_chat_packet_result codua_chat_decode_preview(const char *bytes, size_t size,
    const char *expected_token, codua_chat_packet *packet);
void codua_chat_packet_dispose(codua_chat_packet *packet);

/* Returns a NUL-terminated request owned by the caller. Release it with free. */
char *codua_chat_encode_request(const char *id, const char *action, unsigned profile, const char *text);

#ifdef __cplusplus
}
#endif
#endif
