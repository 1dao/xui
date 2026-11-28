#ifndef CODUA_CHAT_SESSION_H
#define CODUA_CHAT_SESSION_H

#include "chat_view.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct codua_chat_session codua_chat_session;

typedef enum {
    CODUA_CHAT_OPEN, CODUA_CHAT_SEND, CODUA_CHAT_RENAME, CODUA_CHAT_PIN, CODUA_CHAT_DELETE, CODUA_CHAT_WORKSPACE
} codua_chat_action;

typedef enum { CODUA_CHAT_IDLE, CODUA_CHAT_STREAM, CODUA_CHAT_SENT } codua_chat_reply_kind;
typedef enum { CODUA_CHAT_FAILED = -1, CODUA_CHAT_IGNORED, CODUA_CHAT_CHANGED } codua_chat_result;
typedef enum {
    CODUA_CHAT_SEND_DISABLED, CODUA_CHAT_SEND_READY, CODUA_CHAT_SEND_STOP, CODUA_CHAT_SEND_STOPPING
} codua_chat_send_state;

typedef struct {
    void *context;
    bool (*request)(void *context, const char *id, const char *action, unsigned profile, const char *text);
    bool (*cancel)(void *context);
} codua_chat_transport;

typedef struct {
    const char *current_id;
    const char *pending_id;
    const char *title;
    const char *send_label;
    bool editor_enabled;
    bool models_enabled;
    bool has_transcript;
    codua_chat_send_state send;
} codua_chat_state;

typedef struct {
    codua_chat_reply_kind kind;
    const char *token;
    const char *resolved_id;
    const char *title;
    const char *status;
    const xui_tree_node *rows;
    size_t row_count;
    const bool *continued_rows;
    const xui_text_style *styles;
} codua_chat_reply;

/* The UI must outlive the session. Transport callbacks complete
 * synchronously and must not call back into the session. */
codua_chat_session *codua_chat_session_create(xui_ui *ui, const codua_chat_view *view,
                                               codua_chat_transport transport);
void codua_chat_session_destroy(codua_chat_session *session);

/* Snapshot strings are borrowed until the next session operation. */
codua_chat_state codua_chat_get_state(const codua_chat_session *session);

/* For OPEN, value is the conversation ID or "new". SEND and RENAME take
 * UTF-8 text. WORKSPACE takes a UTF-8 directory path. PIN and DELETE use
 * the current conversation. Profiles are 1-based. */
codua_chat_result codua_chat_request(codua_chat_session *session, codua_chat_action action,
                                     const char *value, unsigned profile);
codua_chat_result codua_chat_stop(codua_chat_session *session);
bool codua_chat_accepts(const codua_chat_session *session, const char *token, codua_chat_reply_kind kind);

/* Provide editor_update to receive an optional replacement for the editor.
 * An empty string clears it. The string is borrowed until the next operation. */
codua_chat_result codua_chat_receive(codua_chat_session *session, const codua_chat_reply *reply,
                                     const char *editor_text, unsigned profile, const char **editor_update);

#ifdef __cplusplus
}
#endif
#endif
