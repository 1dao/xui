#include "chat_view.h"

#include <math.h>
#include <stdio.h>

static const codua_chat_palette palettes[CODUA_THEME_COUNT] = {
    [CODUA_THEME_DARK] = {
        .background = {17, 25, 37, 255},
        .sidebar = {25, 36, 53, 255},
        .field = {34, 49, 72, 255},
        .outline = {66, 84, 109, 255},
        .heading = {245, 248, 253, 255},
        .secondary = {162, 181, 207, 255},
        .disabled = {137, 154, 176, 255},
        .title = {25, 36, 53, 255}, .title_badge = {34, 49, 72, 255},
        .tab_rule = {47, 65, 87, 255}, .mode_badge = {46, 65, 91, 255},
        .send = {40, 90, 177, 255}, .send_text = {245, 248, 253, 255},
        .user_bubble = {35, 59, 89, 255}, .user_text = {231, 241, 255, 255},
        .theme = {
            .button = {{40, 90, 177, 255}, {43, 96, 188, 255}, {31, 70, 140, 255}, {245, 248, 253, 255}},
            .tree = {{35, 47, 65, 255}, {44, 75, 115, 255}, {221, 231, 245, 255}, {141, 167, 202, 255}},
        },
    },
    [CODUA_THEME_LIGHT] = {
        .background = {236, 241, 248, 255},
        .sidebar = {249, 251, 254, 255},
        .field = {255, 255, 255, 255},
        .outline = {151, 168, 189, 255},
        .heading = {22, 35, 55, 255},
        .secondary = {65, 86, 113, 255},
        .disabled = {91, 110, 136, 255},
        .title = {220, 230, 243, 255}, .title_badge = {203, 217, 235, 255},
        .tab_rule = {207, 220, 236, 255}, .mode_badge = {229, 238, 250, 255},
        .send = {40, 90, 177, 255}, .send_text = {255, 255, 255, 255},
        .user_bubble = {217, 235, 254, 255}, .user_text = {25, 52, 87, 255},
        .theme = {
            .button = {{40, 90, 177, 255}, {34, 81, 163, 255}, {29, 65, 132, 255}, {255, 255, 255, 255}},
            .tree = {{229, 238, 250, 255}, {201, 221, 248, 255}, {30, 45, 68, 255}, {75, 105, 147, 255}},
        },
    },
    [CODUA_THEME_CLASSIC] = {
        .background = {253, 253, 253, 255},
        .sidebar = {248, 246, 246, 255},
        .field = {253, 253, 253, 255},
        .outline = {208, 216, 215, 255},
        .heading = {32, 52, 55, 255},
        .secondary = {96, 113, 115, 255},
        .disabled = {110, 123, 124, 255},
        .title = {228, 234, 233, 255}, .title_badge = {214, 223, 222, 255},
        .tab_rule = {224, 228, 228, 255}, .mode_badge = {231, 233, 233, 255},
        .send = {32, 52, 55, 255}, .send_text = {253, 253, 253, 255},
        .user_bubble = {230, 242, 253, 255}, .user_text = {21, 50, 84, 255},
        .theme = {
            .button = {{217, 220, 220, 255}, {207, 214, 214, 255}, {194, 204, 204, 255}, {32, 52, 55, 255}},
            .tree = {{239, 240, 240, 255}, {233, 232, 232, 255}, {71, 72, 74, 255}, {120, 135, 135, 255}},
        },
    },
};

static const codua_control_spec controls[CODUA_CONTROL_COUNT] = {
    [CODUA_EDITOR] = {CODUA_MULTILINE, "", NULL, 65536, true, false},
    [CODUA_SEND] = {CODUA_BUTTON, "发送", NULL, 0, true, false},
    [CODUA_MODELS] = {CODUA_CHOICES, "", NULL, 0, true, true},
    [CODUA_SEARCH] = {CODUA_FIELD, "", "搜索会话或工作区", 240, true, true},
    [CODUA_ACTIONS] = {CODUA_BUTTON, "会话操作", NULL, 0, true, false},
    [CODUA_RENAME] = {CODUA_FIELD, "", NULL, 240, false, true},
    [CODUA_RENAME_SAVE] = {CODUA_BUTTON, "保存名称", NULL, 0, false, true},
    [CODUA_RENAME_CANCEL] = {CODUA_BUTTON, "取消", NULL, 0, false, true},
    [CODUA_START_PROJECT] = {CODUA_BUTTON, "理解项目", NULL, 0, false, true},
    [CODUA_START_FEATURE] = {CODUA_BUTTON, "实现功能", NULL, 0, false, true},
    [CODUA_START_DEBUG] = {CODUA_BUTTON, "排查问题", NULL, 0, false, true},
    [CODUA_CLASSIC_SIDEBAR] = {CODUA_BUTTON, "☰", NULL, 0, false, true},
    [CODUA_CLASSIC_MENU] = {CODUA_BUTTON, "⋮", NULL, 0, false, true},
    [CODUA_CLASSIC_MINIMIZE] = {CODUA_BUTTON, "−", NULL, 0, false, true},
    [CODUA_CLASSIC_MAXIMIZE] = {CODUA_BUTTON, "□", NULL, 0, false, true},
    [CODUA_CLASSIC_CLOSE] = {CODUA_BUTTON, "×", NULL, 0, false, true},
    [CODUA_CLASSIC_TAB] = {CODUA_BUTTON, "", NULL, 0, false, true},
    [CODUA_CLASSIC_COLLAPSE] = {CODUA_BUTTON, "折叠", NULL, 0, false, true},
    [CODUA_CLASSIC_ATTACH] = {CODUA_BUTTON, "+", NULL, 0, false, true},
};

const codua_control_spec *codua_chat_controls(void) { return controls; }

const codua_chat_palette *codua_chat_colors(codua_chat_theme theme)
{
    return &palettes[(unsigned)theme < CODUA_THEME_COUNT ? theme : CODUA_THEME_DARK];
}

static bool user_message(const char *id)
{
    return id[0] == 'u' && id[1] == ':';
}

bool codua_chat_apply_theme(const codua_chat_view *view, xui_ui *ui, codua_chat_theme theme)
{
    return codua_chat_apply_palette(view, ui, theme, codua_chat_colors(theme));
}

bool codua_chat_apply_palette(const codua_chat_view *view, xui_ui *ui, codua_chat_theme theme,
                              const codua_chat_palette *palette)
{
    if (!palette) return false;
    const xui_theme style = {
        .button = {palette->title_badge, palette->mode_badge, palette->tab_rule, palette->heading, 14},
        .tree = {{0}, palette->theme.tree.hover, palette->theme.tree.selected,
            palette->theme.tree.text, palette->theme.tree.indicator, 31, 16, 14},
    };
    const xui_tree_bubble_style bubbles = {user_message, palette->user_bubble, palette->user_text};
    const xui_color code_background = theme == CODUA_THEME_LIGHT || theme == CODUA_THEME_CLASSIC
        ? (xui_color){242, 242, 243, 255} : (xui_color){0};
    return view && xui_set_theme(ui, &style) && xui_set_color(ui, XUI_ROOT, palette->background) &&
        xui_tree_set_bubble_style(ui, view->transcript, &bubbles) &&
        xui_tree_set_code_background(ui, view->transcript, code_background) &&
        xui_set_color(ui, view->caption, palette->heading) && xui_set_color(ui, view->heading, palette->heading) &&
        xui_set_color(ui, view->activity, palette->secondary) &&
        xui_set_color(ui, view->sidebar, palette->sidebar) &&
        xui_set_color(ui, view->inspector, palette->sidebar) &&
        xui_set_color(ui, view->composer, palette->outline) &&
        xui_set_color(ui, view->composer_fill, palette->field) &&
        xui_set_color(ui, view->composer_hint, palette->secondary) &&
        xui_set_color(ui, view->welcome, palette->heading) &&
        xui_set_color(ui, view->welcome_hint, palette->secondary) &&
        xui_set_color(ui, view->title_bar, palette->title) &&
        xui_set_color(ui, view->tab_rule, palette->tab_rule) &&
        xui_set_color(ui, view->composer_mode_fill, palette->mode_badge) &&
        xui_set_color(ui, view->readiness, palette->secondary) &&
        xui_set_color(ui, view->composer_mode, palette->heading);
}

static const char *const control_names[CODUA_CONTROL_COUNT] = {
    [CODUA_EDITOR] = "editor", [CODUA_SEND] = "send", [CODUA_MODELS] = "models",
    [CODUA_SEARCH] = "search", [CODUA_ACTIONS] = "actions",
    [CODUA_RENAME] = "rename", [CODUA_RENAME_SAVE] = "rename_save", [CODUA_RENAME_CANCEL] = "rename_cancel",
    [CODUA_START_PROJECT] = "start_project", [CODUA_START_FEATURE] = "start_feature", [CODUA_START_DEBUG] = "start_debug",
    [CODUA_CLASSIC_SIDEBAR] = "show_sidebar", [CODUA_CLASSIC_MENU] = "main_menu",
    [CODUA_CLASSIC_MINIMIZE] = "minimize", [CODUA_CLASSIC_MAXIMIZE] = "maximize", [CODUA_CLASSIC_CLOSE] = "close",
    [CODUA_CLASSIC_TAB] = "chat_tab",
    [CODUA_CLASSIC_COLLAPSE] = "collapse_sidebar", [CODUA_CLASSIC_ATTACH] = "attach",
};

const char *codua_chat_control_name(codua_chat_control control)
{
    return (unsigned)control < CODUA_CONTROL_COUNT ? control_names[control] : NULL;
}

static const char *const inspector_names[CODUA_INSPECTOR_CONTROL_COUNT] = {
    [CODUA_INSPECTOR_TITLE] = "inspector_title", [CODUA_INSPECTOR_ACTION] = "inspector_action",
    [CODUA_INSPECTOR_CLOSE] = "inspector_close", [CODUA_INSPECTOR_DESCRIPTION] = "inspector_description",
    [CODUA_INSPECTOR_TREE] = "inspector_tree",
};

static bool find_widget(const xui_layout *layout, const char *name, xui_widget_id *out,
                         xui_layout_error *error)
{
    *out = xui_layout_find(layout, name);
    if (*out != XUI_INVALID_WIDGET) return true;
    if (error) snprintf(error->message, sizeof(error->message), "missing '%s' in chat layout", name);
    return false;
}

static bool bind_layout(codua_chat_view *view, const xui_layout *layout, xui_layout_error *error)
{
    const struct { const char *name; xui_widget_id *id; } widgets[] = {
        {"caption", &view->caption}, {"heading", &view->heading},
        {"activity", &view->activity}, {"history", &view->history}, {"transcript", &view->transcript},
        {"sidebar", &view->sidebar},
        {"composer", &view->composer}, {"composer_fill", &view->composer_fill}, {"composer_hint", &view->composer_hint},
        {"welcome_title", &view->welcome}, {"welcome_hint", &view->welcome_hint}, {"title_bar", &view->title_bar},
        {"tab_rule", &view->tab_rule}, {"workspace", &view->workspace},
        {"readiness", &view->readiness}, {"composer_mode", &view->composer_mode},
        {"composer_mode_badge", &view->composer_mode_fill}, {"inspector", &view->inspector},
        {"conversation", &view->conversation}, {"conversation_content", &view->conversation_content},
        {"transcript_frame", &view->transcript_frame}, {"welcome", &view->welcome_region},
        {"welcome_actions", &view->welcome_actions},
    };
    for (size_t i = 0; i < sizeof(widgets) / sizeof(*widgets); ++i) {
        if (!find_widget(layout, widgets[i].name, widgets[i].id, error)) return false;
    }
    for (size_t i = 0; i < CODUA_CONTROL_COUNT; ++i) {
        if (!find_widget(layout, codua_chat_control_name(i), &view->control_slots[i], error)) return false;
    }
    for (size_t i = 0; i < CODUA_INSPECTOR_CONTROL_COUNT; ++i) {
        if (!find_widget(layout, inspector_names[i], &view->inspector_slots[i], error)) return false;
    }
    return true;
}

bool codua_chat_build(codua_chat_view *view, xui_ui *ui, const xui_layout_events *events, const char *json,
                      size_t size, xui_layout_error *error)
{
    xui_layout *layout = xui_layout_load_events(ui, XUI_ROOT, json, size, events, error);
    if (!layout) return false;
    const bool bound = bind_layout(view, layout, error);
    xui_layout_free(layout);
    if (!bound) return false;

    xui_rect sidebar;
    xui_get_bounds(ui, view->sidebar, &sidebar);
    view->history_width = sidebar.width;
    view->history_splitter = (xui_splitter){
        .axis = XUI_SPLIT_X, .hit_size = 10, .first_min = 240, .second_min = 350
    };

    xui_rect region, row;
    xui_get_bounds(ui, view->welcome_region, &region);
    xui_get_bounds(ui, view->welcome_actions, &row);
    view->welcome_row = (xui_rect){row.x - region.x, row.y - region.y, row.width, row.height};
    for (int i = 0; i < 3; ++i) {
        xui_rect button;
        xui_get_bounds(ui, view->control_slots[CODUA_START_PROJECT + i], &button);
        button.x -= row.x;
        button.y -= row.y;
        view->welcome_buttons[i] = button;
    }

    return xui_set_focus_enabled(ui, view->transcript, false) &&
        codua_chat_apply_theme(view, ui, CODUA_THEME_DARK);
}

static void layout_welcome_actions(const codua_chat_view *view, xui_ui *ui, float width)
{
    const xui_rect preferred = view->welcome_row;
    const float row_width = fminf(width, preferred.width);
    float buttons_width = 0;
    for (int i = 0; i < 3; ++i) buttons_width += view->welcome_buttons[i].width;
    const float scale = buttons_width > 0 ? fmaxf(0, 1 - (preferred.width - row_width) / buttons_width) : 1;
    xui_set_bounds(ui, view->welcome_actions, (xui_rect){(width - row_width) / 2 + preferred.x,
        preferred.y, row_width, preferred.height});
    float removed = 0;
    for (int i = 0; i < 3; ++i) {
        xui_rect button = view->welcome_buttons[i];
        const float original_width = button.width;
        button.x -= removed;
        button.width *= scale;
        removed += original_width - button.width;
        xui_set_bounds(ui, view->control_slots[CODUA_START_PROJECT + i], button);
    }
}

bool codua_chat_history_splitter(const codua_chat_view *view, xui_ui *ui, xui_rect *bounds)
{
    xui_rect sidebar;
    if (!xui_get_visible_bounds(ui, view->sidebar, &sidebar)) return false;
    *bounds = xui_splitter_bounds(&view->history_splitter, sidebar);
    return true;
}

bool codua_chat_resize_history(codua_chat_view *view, xui_ui *ui, float width)
{
    xui_rect sidebar, conversation;
    if (!xui_get_visible_bounds(ui, view->sidebar, &sidebar) ||
        !xui_get_bounds(ui, view->conversation, &conversation)) return false;
    const float available = conversation.x + conversation.width - sidebar.x;
    const float next = xui_splitter_clamp(&view->history_splitter, width, available);
    if (next == sidebar.width) return false;
    view->history_width = next;
    return true;
}

bool codua_chat_drag_history(codua_chat_view *view, xui_ui *ui, xui_point point)
{
    xui_rect sidebar;
    float position;
    return xui_splitter_move(&view->history_splitter, point, &position) &&
        xui_get_bounds(ui, view->sidebar, &sidebar) &&
        codua_chat_resize_history(view, ui, position - sidebar.x);
}

void codua_chat_layout(codua_chat_view *view, xui_ui *ui, float width, float height,
                       xui_rect boxes[CODUA_CONTROL_COUNT], bool empty, bool sidebar, bool inspector)
{
    xui_resize(ui, width, height);
    xui_set_visible(ui, view->sidebar, sidebar);
    xui_set_visible(ui, view->inspector, inspector);
    xui_rect left, right;
    xui_get_bounds(ui, view->sidebar, &left);
    xui_get_bounds(ui, view->inspector, &right);
    const float conversation_right = inspector ? right.x : width;
    left.width = xui_splitter_clamp(&view->history_splitter, view->history_width, conversation_right - left.x);
    left.height = fmaxf(0, height - left.y);
    xui_set_bounds(ui, view->sidebar, left);
    const float conversation_left = sidebar ? left.x + left.width : 0;
    xui_set_bounds(ui, view->conversation, (xui_rect){conversation_left, 0,
        fmaxf(0, conversation_right - conversation_left), height});
    xui_rect divider;
    if (view->history_splitter.dragging && !codua_chat_history_splitter(view, ui, &divider))
        xui_splitter_cancel(&view->history_splitter);

    xui_set_visible(ui, view->heading, !empty);
    xui_set_visible(ui, view->transcript_frame, !empty);
    xui_rect content, composer, welcome, hint;
    xui_get_bounds(ui, view->conversation_content, &content);
    xui_get_bounds(ui, view->composer, &composer);
    xui_get_bounds(ui, view->welcome_region, &welcome);
    xui_get_bounds(ui, view->welcome_hint, &hint);
    const float top = left.y + fmaxf(12, (composer.y - left.y) * 0.32f - 32);
    const float hint_end = hint.y - welcome.y + hint.height;
    const float actions_end = view->welcome_row.y + view->welcome_row.height;
    xui_set_bounds(ui, view->welcome_region, (xui_rect){0, top - content.y, content.width, fmaxf(hint_end, actions_end)});
    const bool show_welcome = empty && top + hint_end <= composer.y;
    xui_set_visible(ui, view->welcome_region, show_welcome);
    const bool show_actions = show_welcome && content.width >= 260 && top + actions_end <= composer.y;
    xui_set_visible(ui, view->welcome_actions, show_actions);
    if (show_actions) layout_welcome_actions(view, ui, content.width);

    if (boxes) {
        for (int i = 0; i < CODUA_CONTROL_COUNT; ++i)
            xui_get_visible_bounds(ui, view->control_slots[i], &boxes[i]);
    }
}
