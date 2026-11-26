#ifndef CODUA_CHAT_HISTORY_H
#define CODUA_CHAT_HISTORY_H

#include "chat_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct codua_chat_history codua_chat_history;
typedef bool (*codua_chat_history_match_fn)(void *context, const char *label);

enum { CODUA_HISTORY_SESSION = 1, CODUA_HISTORY_ARCHIVED = 2, CODUA_HISTORY_PINNED = 4 };

/* The model copies the catalog so the input packet can be released. */
codua_chat_history *codua_chat_history_create(const codua_chat_catalog *catalog);
void codua_chat_history_destroy(codua_chat_history *history);
size_t codua_chat_history_profile_count(const codua_chat_history *history);
const char *codua_chat_history_profile(const codua_chat_history *history, size_t index);
size_t codua_chat_history_session_count(const codua_chat_history *history);
unsigned codua_chat_history_flags(const codua_chat_history *history, const char *session_id);

/* With a matcher, show workspaces that contain matching sessions or match
 * themselves. Without one, preserve expansion, scroll, and selection. */
bool codua_chat_history_show(const codua_chat_history *history, xui_ui *ui, xui_widget_id tree,
    bool archived, const char *selected_id, codua_chat_history_match_fn matches, void *context);

#ifdef __cplusplus
}
#endif
#endif
