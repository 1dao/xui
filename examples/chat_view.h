#ifndef CODUA_CHAT_VIEW_H
#define CODUA_CHAT_VIEW_H

#include "layout.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { CODUA_HISTORY_TOP = 152, CODUA_TRANSCRIPT_TOP = 140, CODUA_CONVERSATION_X = 320 };

typedef enum {
    CODUA_EDITOR, CODUA_SEND, CODUA_MODELS, CODUA_SEARCH, CODUA_ACTIONS,
    CODUA_RENAME, CODUA_RENAME_SAVE, CODUA_RENAME_CANCEL,
    CODUA_START_PROJECT, CODUA_START_FEATURE, CODUA_START_DEBUG,
    CODUA_CLASSIC_SIDEBAR, CODUA_CLASSIC_MENU, CODUA_CLASSIC_MINIMIZE, CODUA_CLASSIC_MAXIMIZE,
    CODUA_CLASSIC_CLOSE, CODUA_CLASSIC_TAB, CODUA_CLASSIC_COLLAPSE, CODUA_CLASSIC_ATTACH,
    CODUA_CONTROL_COUNT
} codua_chat_control;

typedef enum {
    CODUA_INSPECTOR_TITLE, CODUA_INSPECTOR_ACTION, CODUA_INSPECTOR_CLOSE,
    CODUA_INSPECTOR_DESCRIPTION, CODUA_INSPECTOR_TREE, CODUA_INSPECTOR_CONTROL_COUNT
} codua_inspector_control;

typedef enum { CODUA_FIELD, CODUA_MULTILINE, CODUA_BUTTON, CODUA_CHOICES } codua_control_kind;

typedef struct {
    codua_control_kind kind;
    const char *label;
    const char *placeholder;
    int text_limit;
    bool visible, enabled;
} codua_control_spec;

typedef struct {
    xui_widget_id caption, heading, activity, history, transcript;
    xui_widget_id sidebar, composer, composer_fill, composer_hint, welcome, welcome_hint;
    xui_widget_id title_bar, tab_rule, workspace, readiness, composer_mode, composer_mode_fill, inspector;
    xui_widget_id conversation, conversation_content, transcript_frame, welcome_region, welcome_actions;
    xui_widget_id control_slots[CODUA_CONTROL_COUNT], inspector_slots[CODUA_INSPECTOR_CONTROL_COUNT];
    xui_rect welcome_row, welcome_buttons[3];
    float history_width;
    xui_splitter history_splitter;
} codua_chat_view;

/* Theme IDs are saved in Windows preferences. */
typedef enum {
    CODUA_THEME_DARK = 0, CODUA_THEME_LIGHT = 1, CODUA_THEME_CLASSIC = 2, CODUA_THEME_COUNT
} codua_chat_theme;

typedef struct {
    xui_color background, sidebar, field, outline, heading, secondary, disabled;
    xui_color title, title_badge, tab_rule, mode_badge, send, send_text;
    xui_color user_bubble, user_text;
    struct {
        struct { xui_color normal, hover, pressed, text; } button;
        struct { xui_color hover, selected, text, indicator; } tree;
    } theme;
} codua_chat_palette;

/* App composition, separate from the reusable xui library. The host owns the
 * platform text controls and places them using the same logical coordinates. */
bool codua_chat_build(codua_chat_view *view, xui_ui *ui, const xui_layout_events *events, const char *json,
                      size_t size, xui_layout_error *error);
const codua_control_spec *codua_chat_controls(void);
const char *codua_chat_control_name(codua_chat_control control);
const codua_chat_palette *codua_chat_colors(codua_chat_theme theme);
bool codua_chat_apply_theme(const codua_chat_view *view, xui_ui *ui, codua_chat_theme theme);
bool codua_chat_apply_palette(const codua_chat_view *view, xui_ui *ui, codua_chat_theme theme,
                              const codua_chat_palette *palette);
void codua_chat_layout(codua_chat_view *view, xui_ui *ui, float width, float height,
                       xui_rect controls[CODUA_CONTROL_COUNT], bool empty, bool sidebar, bool inspector);
bool codua_chat_history_splitter(const codua_chat_view *view, xui_ui *ui, xui_rect *bounds);
bool codua_chat_resize_history(codua_chat_view *view, xui_ui *ui, float width);
bool codua_chat_drag_history(codua_chat_view *view, xui_ui *ui, xui_point point);

#ifdef __cplusplus
}
#endif
#endif
