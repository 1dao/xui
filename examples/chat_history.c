#include "chat_history.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    xui_tree_node node;
    unsigned flags;
} history_row;

struct codua_chat_history {
    char **profiles;
    size_t profile_count;
    history_row *rows;
    size_t row_count, session_count;
};

static const char pinned_label[] = "[置顶] ";

static char *prefixed(const char *prefix, const char *text)
{
    const size_t prefix_size = strlen(prefix);
    const size_t text_size = strlen(text) + 1;
    if (prefix_size > SIZE_MAX - text_size) return NULL;
    char *copy = malloc(prefix_size + text_size);
    if (copy) {
        memcpy(copy, prefix, prefix_size);
        memcpy(copy + prefix_size, text, text_size);
    }
    return copy;
}

void codua_chat_history_destroy(codua_chat_history *history)
{
    if (!history) return;
    for (size_t i = 0; i < history->profile_count; ++i) free(history->profiles[i]);
    for (size_t i = 0; i < history->row_count; ++i) {
        free((void *)history->rows[i].node.id);
        free((void *)history->rows[i].node.label);
    }
    free(history->profiles);
    free(history->rows);
    free(history);
}

codua_chat_history *codua_chat_history_create(const codua_chat_catalog *catalog)
{
    codua_chat_history *history = calloc(1, sizeof(*history));
    if (!history) return NULL;
    if (catalog->profile_count) {
        history->profiles = calloc(catalog->profile_count, sizeof(*history->profiles));
        if (!history->profiles) goto failed;
        for (size_t i = 0; i < catalog->profile_count; ++i) {
            char *name = prefixed("", catalog->profiles[i]);
            if (!name) goto failed;
            history->profiles[history->profile_count++] = name;
        }
    }
    if (catalog->row_count) {
        history->rows = calloc(catalog->row_count, sizeof(*history->rows));
        if (!history->rows) goto failed;
        for (size_t i = 0; i < catalog->row_count; ++i) {
            const codua_chat_catalog_row *source = &catalog->rows[i];
            history_row *row = &history->rows[history->row_count++];
            if (source->flags) {
                row->flags = CODUA_HISTORY_SESSION;
                if (strchr(source->flags, 'a')) row->flags |= CODUA_HISTORY_ARCHIVED;
                if (strchr(source->flags, 'p')) row->flags |= CODUA_HISTORY_PINNED;
                ++history->session_count;
            }
            row->node.id = prefixed(source->flags ? "s:" : "g:", source->id);
            row->node.label = prefixed(row->flags & CODUA_HISTORY_PINNED ? pinned_label : "", source->label);
            row->node.depth = source->flags ? 1 : 0;
            row->node.expanded = !source->flags;
            if (!row->node.id || !row->node.label) goto failed;
        }
    }
    return history;

failed:
    codua_chat_history_destroy(history);
    return NULL;
}

size_t codua_chat_history_profile_count(const codua_chat_history *history)
{
    return history->profile_count;
}

const char *codua_chat_history_profile(const codua_chat_history *history, size_t index)
{
    return index < history->profile_count ? history->profiles[index] : NULL;
}

size_t codua_chat_history_session_count(const codua_chat_history *history)
{
    return history->session_count;
}

static const history_row *find_session(const codua_chat_history *history, const char *id)
{
    if (!id || !*id) return NULL;
    for (size_t i = 0; i < history->row_count; ++i) {
        const history_row *row = &history->rows[i];
        if ((row->flags & CODUA_HISTORY_SESSION) && strcmp(row->node.id + 2, id) == 0) return row;
    }
    return NULL;
}

unsigned codua_chat_history_flags(const codua_chat_history *history, const char *session_id)
{
    const history_row *row = find_session(history, session_id);
    return row ? row->flags : 0;
}

bool codua_chat_history_show(const codua_chat_history *history, xui_ui *ui, xui_widget_id tree,
    bool archived, const char *selected_id, codua_chat_history_match_fn matches, void *context)
{
    xui_tree_node *visible = NULL;
    if (history->row_count) {
        visible = malloc(history->row_count * sizeof(*visible));
        if (!visible) return false;
    }
    size_t count = 0;
    const xui_tree_node *workspace = NULL;
    bool workspace_matches = false, show_workspace = false;
    for (size_t i = 0; i < history->row_count; ++i) {
        const history_row *row = &history->rows[i];
        if (!(row->flags & CODUA_HISTORY_SESSION)) {
            workspace = &row->node;
            workspace_matches = !matches || matches(context, row->node.label);
            show_workspace = true;
            continue;
        }
        if (!workspace || ((row->flags & CODUA_HISTORY_ARCHIVED) != 0) != archived) continue;
        const char *label = row->node.label;
        if (row->flags & CODUA_HISTORY_PINNED) label += sizeof(pinned_label) - 1;
        if (matches && !workspace_matches && !matches(context, label)) continue;
        if (show_workspace) {
            visible[count++] = *workspace;
            show_workspace = false;
        }
        visible[count++] = row->node;
    }
    bool updated;
    if (matches) {
        updated = xui_set_tree_nodes(ui, tree, visible, count, false);
    } else {
        const history_row *selection = find_session(history, selected_id);
        updated = xui_refresh_tree_nodes(ui, tree, visible, count, selection ? selection->node.id : NULL);
    }
    free(visible);
    return updated;
}
