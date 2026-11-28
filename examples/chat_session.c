#include "chat_session.h"

#include <stdlib.h>
#include <string.h>

typedef struct chat_draft {
    struct chat_draft *next;
    char *id;
    char *text;
} chat_draft;

struct codua_chat_session {
    xui_ui *ui;
    codua_chat_view view;
    codua_chat_transport transport;
    char *current;
    char *pending;
    char *queued;
    char *title;
    chat_draft *drafts;
    bool editor_enabled;
    bool models_enabled;
    bool has_transcript;
    codua_chat_send_state send;
    codua_chat_action pending_action;
};

static const char *const action_names[] = {"open", "send", "rename", "pin", "delete", "workspace"};
static const char *const send_labels[] = {"发送", "发送", "停止", "停止中"};

static char *copy_text(const char *text)
{
    const size_t length = strlen(text) + 1;
    char *copy = malloc(length);
    if (copy) memcpy(copy, text, length);
    return copy;
}

static const char *or_empty(const char *text)
{
    return text ? text : "";
}

codua_chat_session *codua_chat_session_create(xui_ui *ui, const codua_chat_view *view,
                                               codua_chat_transport transport)
{
    if (!ui || !view || !transport.request || !transport.cancel) return NULL;
    codua_chat_session *session = calloc(1, sizeof(*session));
    if (!session) return NULL;
    session->ui = ui;
    session->view = *view;
    session->transport = transport;
    session->current = copy_text("new");
    session->title = copy_text("新对话");
    if (!session->current || !session->title) {
        codua_chat_session_destroy(session);
        return NULL;
    }
    session->editor_enabled = session->models_enabled = true;
    session->send = CODUA_CHAT_SEND_READY;
    return session;
}

void codua_chat_session_destroy(codua_chat_session *session)
{
    if (!session) return;
    while (session->drafts) {
        chat_draft *draft = session->drafts;
        session->drafts = draft->next;
        free(draft->id);
        free(draft->text);
        free(draft);
    }
    free(session->current);
    free(session->pending);
    free(session->queued);
    free(session->title);
    free(session);
}

codua_chat_state codua_chat_get_state(const codua_chat_session *session)
{
    return (codua_chat_state){or_empty(session->current), or_empty(session->pending), or_empty(session->title),
        send_labels[session->send], session->editor_enabled, session->models_enabled,
        session->has_transcript, session->send};
}

static bool write_request(codua_chat_session *session, const char *id, codua_chat_action action,
                          unsigned profile, const char *text)
{
    return session->transport.request(session->transport.context, id, action_names[action], profile, text);
}

codua_chat_result codua_chat_request(codua_chat_session *session, codua_chat_action action,
                                     const char *value, unsigned profile)
{
    if (action < CODUA_CHAT_OPEN || action > CODUA_CHAT_WORKSPACE) return CODUA_CHAT_IGNORED;
    const char *id = action == CODUA_CHAT_OPEN ? value : session->current;
    const char *text = action == CODUA_CHAT_SEND || action == CODUA_CHAT_RENAME || action == CODUA_CHAT_WORKSPACE
        ? or_empty(value) : "";
    if (!id || !*id) return CODUA_CHAT_IGNORED;
    if (action == CODUA_CHAT_DELETE && strcmp(id, "new") == 0) return CODUA_CHAT_IGNORED;
    if (session->pending) {
        if (action != CODUA_CHAT_OPEN || strcmp(id, "new") == 0) return CODUA_CHAT_IGNORED;
        char *queued = copy_text(id);
        if (!queued) return CODUA_CHAT_FAILED;
        free(session->queued);
        session->queued = queued;
        return CODUA_CHAT_IGNORED;
    }
    if (action == CODUA_CHAT_SEND && text[strspn(text, " \r\n\t")] == '\0') return CODUA_CHAT_IGNORED;
    if (action == CODUA_CHAT_RENAME && text[strspn(text, " \t")] == '\0') return CODUA_CHAT_IGNORED;
    if (action == CODUA_CHAT_WORKSPACE && !*text) return CODUA_CHAT_IGNORED;

    char *pending = copy_text(id);
    if (!pending) return CODUA_CHAT_FAILED;
    if (!write_request(session, id, action, profile, text)) {
        free(pending);
        return CODUA_CHAT_FAILED;
    }
    session->pending = pending;
    session->pending_action = action;
    session->send = action == CODUA_CHAT_SEND ? CODUA_CHAT_SEND_STOP : CODUA_CHAT_SEND_DISABLED;
    if (action == CODUA_CHAT_SEND) {
        session->editor_enabled = session->models_enabled = false;
        if (!xui_set_text(session->ui, session->view.activity, "正在等待模型回复…")) return CODUA_CHAT_FAILED;
    }
    return CODUA_CHAT_CHANGED;
}

codua_chat_result codua_chat_stop(codua_chat_session *session)
{
    if (session->send != CODUA_CHAT_SEND_STOP) return CODUA_CHAT_IGNORED;
    if (!session->transport.cancel(session->transport.context)) return CODUA_CHAT_FAILED;
    session->send = CODUA_CHAT_SEND_STOPPING;
    return CODUA_CHAT_CHANGED;
}

bool codua_chat_accepts(const codua_chat_session *session, const char *token, codua_chat_reply_kind kind)
{
    if (!session->pending || !token || strcmp(session->pending, token) != 0) return false;
    if (kind == CODUA_CHAT_STREAM || kind == CODUA_CHAT_SENT) {
        return session->send == CODUA_CHAT_SEND_STOP || session->send == CODUA_CHAT_SEND_STOPPING;
    }
    return kind == CODUA_CHAT_IDLE;
}

static chat_draft *find_draft(const codua_chat_session *session, const char *id)
{
    for (chat_draft *draft = session->drafts; draft; draft = draft->next) {
        if (strcmp(draft->id, id) == 0) return draft;
    }
    return NULL;
}

static bool save_draft(codua_chat_session *session, const char *id, const char *text)
{
    if (!id || strcmp(id, "new") == 0) return true;
    chat_draft *draft = find_draft(session, id);
    if (!draft && !*text) return true;
    char *copy = copy_text(text);
    if (!copy) return false;
    if (!draft) {
        draft = malloc(sizeof(*draft));
        if (!draft) {
            free(copy);
            return false;
        }
        draft->id = copy_text(id);
        if (!draft->id) {
            free(copy);
            free(draft);
            return false;
        }
        draft->next = session->drafts;
        draft->text = NULL;
        session->drafts = draft;
    }
    free(draft->text);
    draft->text = copy;
    return true;
}

static void discard_draft(codua_chat_session *session, const char *id)
{
    for (chat_draft **link = &session->drafts; *link; link = &(*link)->next) {
        chat_draft *draft = *link;
        if (strcmp(draft->id, id) != 0) continue;
        *link = draft->next;
        free(draft->id);
        free(draft->text);
        free(draft);
        return;
    }
}

static bool show_reply(codua_chat_session *session, const codua_chat_reply *reply)
{
    if (!xui_set_text(session->ui, session->view.heading, reply->title) ||
        !xui_set_text(session->ui, session->view.activity, reply->status)) return false;
    const xui_widget_id transcript = session->view.transcript;
    const bool updating = reply->kind != CODUA_CHAT_IDLE;
    const bool preserve_scroll = updating && !xui_tree_at_end(session->ui, transcript);
    const bool installed = xui_set_tree_styled_nodes(session->ui, transcript, reply->rows, reply->row_count,
        reply->styles, preserve_scroll, updating);
    if (!installed) return false;
    if (!updating) xui_tree_clear_text_selection(session->ui, transcript);
    if (!xui_tree_set_continued_rows(session->ui, transcript, reply->continued_rows, reply->row_count)) return false;
    session->has_transcript = reply->row_count > 0;
    return true;
}

codua_chat_result codua_chat_receive(codua_chat_session *session, const codua_chat_reply *reply,
                                     const char *editor_text, unsigned profile, const char **editor_update)
{
    *editor_update = NULL;
    if (!codua_chat_accepts(session, reply->token, reply->kind)) return CODUA_CHAT_IGNORED;
    if (reply->kind == CODUA_CHAT_STREAM) {
        return show_reply(session, reply) ? CODUA_CHAT_CHANGED : CODUA_CHAT_FAILED;
    }

    const char *id = reply->resolved_id;
    const bool switching = !session->current || strcmp(session->current, id) != 0;
    const bool deleted = session->pending_action == CODUA_CHAT_DELETE && strcmp(id, "new") == 0;
    const bool open_queued = !deleted && session->queued && strcmp(session->queued, id) != 0;
    const bool sent = reply->kind == CODUA_CHAT_SENT;
    char *current = switching ? copy_text(id) : NULL;
    char *title = copy_text(reply->title);
    if ((switching && !current) || !title ||
        (switching && !deleted && !save_draft(session, session->current, sent ? "" : or_empty(editor_text)))) {
        free(current);
        free(title);
        return CODUA_CHAT_FAILED;
    }
    if (switching) {
        if (deleted) discard_draft(session, session->current);
        free(session->current);
        session->current = current;
        const chat_draft *draft = find_draft(session, id);
        *editor_update = draft ? draft->text : "";
    } else if (sent || (strcmp(id, "new") == 0 && !*reply->status)) {
        *editor_update = "";
    }

    free(session->pending);
    session->pending = NULL;
    if (open_queued && write_request(session, session->queued, CODUA_CHAT_OPEN, profile, "")) {
        session->pending = session->queued;
        session->pending_action = CODUA_CHAT_OPEN;
        session->queued = NULL;
        session->send = CODUA_CHAT_SEND_DISABLED;
        free(title);
        return CODUA_CHAT_CHANGED;
    }
    free(session->queued);
    session->queued = NULL;
    const bool displayed = show_reply(session, reply);
    free(session->title);
    session->title = title;
    session->editor_enabled = session->models_enabled = true;
    session->send = CODUA_CHAT_SEND_READY;
    return displayed && !open_queued ? CODUA_CHAT_CHANGED : CODUA_CHAT_FAILED;
}
