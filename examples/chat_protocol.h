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

typedef struct codua_chat_packet codua_chat_packet;

/* On success, stores a new owned packet in a NULL handle. On failure the
 * destination is unchanged. */
codua_chat_packet_result codua_chat_decode_catalog(const char *bytes, size_t size, codua_chat_packet **packet);
codua_chat_packet_result codua_chat_decode_preview(const char *bytes, size_t size,
    const char *expected_token, codua_chat_packet **packet);

/* Data is borrowed until disposal. Absent data returns NULL. */
const codua_chat_reply *codua_chat_packet_reply(const codua_chat_packet *packet);
const codua_chat_catalog *codua_chat_packet_catalog(const codua_chat_packet *packet);
const char *codua_chat_packet_workspace(const codua_chat_packet *packet);
/* Releases the packet and clears the handle. A NULL handle is safe. */
void codua_chat_packet_dispose(codua_chat_packet **packet);

/* Returns a NUL-terminated request owned by the caller. Release it with free. */
char *codua_chat_encode_request(const char *id, const char *action, unsigned profile, const char *text);

#ifdef __cplusplus
}
#endif
#endif
