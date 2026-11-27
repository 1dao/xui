#include "chat_view.h"

#include <math.h>

static const float margin = 16;
static const float search_radius = 6;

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
            .tree = {{239, 240, 240, 255}, {233, 232, 232, 255}, {45, 64, 67, 255}, {120, 135, 135, 255}},
        },
    },
};

static const codua_control_spec controls[CODUA_CONTROL_COUNT] = {
    [CODUA_EDITOR] = {CODUA_MULTILINE, "", NULL, 65536, true, false},
    [CODUA_SEND] = {CODUA_BUTTON, "发送", NULL, 0, true, false},
    [CODUA_MODELS] = {CODUA_CHOICES, "", NULL, 0, true, true},
    [CODUA_SEARCH] = {CODUA_FIELD, "", "搜索会话或工作区", 240, true, true},
    [CODUA_ARCHIVE] = {CODUA_BUTTON, "归档", NULL, 0, true, true},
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
    [CODUA_CLASSIC_NEW_TAB] = {CODUA_BUTTON, "+", NULL, 0, false, true},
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
    const codua_chat_palette *palette = codua_chat_colors(theme);
    const xui_theme style = {
        .button = {palette->theme.button.normal, palette->theme.button.hover,
            palette->theme.button.pressed, palette->theme.button.text, 15},
        .tree = {{0}, palette->theme.tree.hover, palette->theme.tree.selected,
            palette->theme.tree.text, palette->theme.tree.indicator, 30, 16, 15},
    };
    const xui_tree_bubble_style bubbles = {user_message, palette->user_bubble, palette->user_text};
    return view && xui_set_theme(ui, &style) && xui_set_color(ui, XUI_ROOT, palette->background) &&
        xui_tree_set_bubble_style(ui, view->transcript, &bubbles) &&
        xui_set_color(ui, view->caption, palette->heading) && xui_set_color(ui, view->heading, palette->heading) &&
        xui_set_color(ui, view->activity, palette->secondary) &&
        xui_set_color(ui, view->sidebar, palette->sidebar) &&
        xui_set_color(ui, view->search_frame, palette->outline) &&
        xui_set_color(ui, view->search_fill, palette->sidebar) &&
        xui_set_color(ui, view->transcript_frame, palette->outline) &&
        xui_set_color(ui, view->transcript_fill, palette->background) &&
        xui_set_color(ui, view->composer, palette->outline) &&
        xui_set_color(ui, view->composer_fill, palette->field) &&
        xui_set_color(ui, view->composer_hint, palette->secondary) &&
        xui_set_color(ui, view->welcome, palette->heading) &&
        xui_set_color(ui, view->welcome_hint, palette->secondary) &&
        xui_set_color(ui, view->title_bar, palette->title) &&
        xui_set_color(ui, view->workspace_fill, palette->title_badge) &&
        xui_set_color(ui, view->tab_rule, palette->tab_rule) &&
        xui_set_color(ui, view->composer_mode_fill, palette->mode_badge) &&
        xui_set_color(ui, view->workspace, palette->heading) &&
        xui_set_color(ui, view->readiness, palette->secondary) &&
        xui_set_color(ui, view->composer_mode, palette->heading);
}

xui_rect codua_chat_transcript_bounds(float width, float height, bool sidebar)
{
    const float x = sidebar ? (float)CODUA_CONVERSATION_X : 20.0f;
    return (xui_rect){x, CODUA_TRANSCRIPT_TOP, fmaxf(0, width - 20 - x),
        fmaxf(0, height - margin - 142 - CODUA_TRANSCRIPT_TOP - margin)};
}

xui_rect codua_chat_transcript_content_bounds(float width, float height, bool sidebar)
{
    const xui_rect outer = codua_chat_transcript_bounds(width, height, sidebar);
    return (xui_rect){outer.x + 4, outer.y + 4, fmaxf(0, outer.width - 8), fmaxf(0, outer.height - 8)};
}

bool codua_chat_build(codua_chat_view *view, xui_ui *ui, xui_click_fn new_chat,
                      xui_select_fn select_chat, void *context)
{
    const codua_chat_palette *palette = codua_chat_colors(CODUA_THEME_DARK);
    const xui_rect unset = {0};
    view->sidebar = xui_add_panel(ui, XUI_ROOT, unset, palette->sidebar);
    view->search_frame = xui_add_panel(ui, XUI_ROOT, unset, palette->outline);
    view->search_fill = xui_add_panel(ui, view->search_frame, unset, palette->sidebar);
    view->title_bar = xui_add_panel(ui, XUI_ROOT, unset, palette->title);
    view->tab_rule = xui_add_panel(ui, XUI_ROOT, unset, palette->tab_rule);
    view->workspace_fill = xui_add_panel(ui, view->title_bar, unset, palette->title_badge);
    view->workspace = xui_add_label(ui, view->workspace_fill, unset, "", 15, palette->heading);
    view->readiness = xui_add_label(ui, view->title_bar, unset, "ready", 12, palette->secondary);
    view->composer = xui_add_panel(ui, XUI_ROOT, unset, palette->outline);
    view->composer_fill = xui_add_panel(ui, view->composer, unset, palette->field);
    view->composer_mode_fill = xui_add_panel(ui, view->composer_fill, unset, palette->mode_badge);
    view->composer_mode = xui_add_label(ui, view->composer_mode_fill, unset, "写入 · 自动执行", 15, palette->heading);
    view->composer_hint = xui_add_label(ui, view->composer_fill, unset, "Enter 换行 · Ctrl+Enter 发送", 13,
        palette->secondary);
    view->caption = xui_add_label(ui, XUI_ROOT, unset, "历史会话", 19, palette->heading);
    view->new_chat = xui_add_button(ui, XUI_ROOT, unset, "+ 新对话", new_chat, context, NULL);
    view->heading = xui_add_label(ui, XUI_ROOT, unset, "新对话", 19, palette->heading);
    view->activity = xui_add_label(ui, XUI_ROOT, unset, "", 14, palette->secondary);
    view->history = xui_add_tree(ui, XUI_ROOT, unset, NULL, 0, select_chat, context, NULL);
    view->transcript_frame = xui_add_panel(ui, XUI_ROOT, unset, palette->outline);
    view->transcript_fill = xui_add_panel(ui, view->transcript_frame, unset, palette->background);
    view->transcript = xui_add_tree(ui, XUI_ROOT, unset, NULL, 0, NULL, NULL, NULL);
    view->welcome = xui_add_label(ui, XUI_ROOT, unset, "从一个想法开始", 26, palette->heading);
    view->welcome_hint = xui_add_label(ui, XUI_ROOT, unset, "读懂项目、修改代码，或一起解决一个问题。",
        15, palette->secondary);
    return view->caption != XUI_INVALID_WIDGET && view->new_chat != XUI_INVALID_WIDGET &&
        view->heading != XUI_INVALID_WIDGET && view->activity != XUI_INVALID_WIDGET &&
        view->history != XUI_INVALID_WIDGET && view->transcript != XUI_INVALID_WIDGET &&
        xui_set_label_alignment(ui, view->welcome, XUI_TEXT_CENTER) &&
        xui_set_label_alignment(ui, view->welcome_hint, XUI_TEXT_CENTER) &&
        xui_set_label_alignment(ui, view->composer_mode, XUI_TEXT_CENTER) &&
        xui_tree_show_folders(ui, view->history, true) &&
        xui_set_corner_radius(ui, view->history, 7.0f) &&
        xui_set_corner_radius(ui, view->transcript, 7.0f) &&
        xui_set_corner_radius(ui, view->transcript_frame, 17.0f) &&
        xui_set_corner_radius(ui, view->transcript_fill, 16.0f) &&
        xui_set_panel_focus_target(ui, view->transcript_frame, view->transcript) &&
        xui_set_corner_radius(ui, view->new_chat, 9.0f) &&
        xui_set_corner_radius(ui, view->search_frame, search_radius) &&
        xui_set_corner_radius(ui, view->search_fill, search_radius - 1) &&
        xui_set_corner_radius(ui, view->composer, 17.0f) &&
        xui_set_corner_radius(ui, view->composer_fill, 16.0f) &&
        xui_set_corner_radius(ui, view->composer_mode_fill, 12.0f) &&
        xui_set_corner_radius(ui, view->workspace_fill, 6.0f) &&
        codua_chat_apply_theme(view, ui, CODUA_THEME_DARK);
}

void codua_chat_layout(const codua_chat_view *view, xui_ui *ui, float width, float height,
                       xui_rect boxes[CODUA_CONTROL_COUNT], bool empty, bool sidebar)
{
    const xui_rect unset = {0};
    const xui_rect transcript = codua_chat_transcript_bounds(width, height, sidebar);
    const float x = transcript.x;
    const float right = width - 20.0f;
    const float chat_width = transcript.width;
    const float composer = height - 155.0f;
    const float welcome_top = CODUA_TABS_BOTTOM + fmaxf(12, (composer - CODUA_TABS_BOTTOM) * 0.32f - 32);
    const bool show_welcome = empty && welcome_top + 70 <= composer;
    const xui_rect search_frame = sidebar ? (xui_rect){12, 116, 169, 27} : unset;

    xui_resize(ui, width, height);
    xui_set_bounds(ui, view->sidebar, sidebar ?
        (xui_rect){0, CODUA_TABS_BOTTOM, 300, fmaxf(0, height - CODUA_TABS_BOTTOM)} : unset);
    xui_set_bounds(ui, view->search_frame, search_frame);
    xui_set_bounds(ui, view->search_fill, sidebar ?
        (xui_rect){1, 1, search_frame.width - 2, search_frame.height - 2} : unset);
    xui_set_bounds(ui, view->title_bar, (xui_rect){0, 0, width, CODUA_TITLE_HEIGHT});
    xui_set_bounds(ui, view->tab_rule, (xui_rect){0, CODUA_TABS_BOTTOM - 1, width, 1});
    xui_set_bounds(ui, view->workspace_fill, (xui_rect){50, 8, 105, 22});
    xui_set_bounds(ui, view->workspace, (xui_rect){8, 0, 89, 22});
    xui_set_bounds(ui, view->readiness, (xui_rect){170, 0, 80, CODUA_TITLE_HEIGHT});
    xui_set_bounds(ui, view->composer, (xui_rect){x, composer, chat_width, 142});
    xui_set_bounds(ui, view->composer_fill, (xui_rect){1, 1, fmaxf(0, chat_width - 2), 140});
    xui_set_bounds(ui, view->composer_mode_fill, (xui_rect){47, 93, 132, 30});
    xui_set_bounds(ui, view->composer_mode, (xui_rect){0, 0, 132, 30});
    xui_set_bounds(ui, view->composer_hint, (xui_rect){187, 93, fmaxf(0, chat_width - 330), 30});
    xui_set_bounds(ui, view->history, sidebar ?
        (xui_rect){12, CODUA_HISTORY_TOP, 276, fmaxf(0, height - CODUA_HISTORY_TOP - margin)} : unset);
    xui_set_bounds(ui, view->caption, sidebar ? (xui_rect){15, 84, 102, 28} : unset);
    xui_set_bounds(ui, view->new_chat, sidebar ? (xui_rect){188, 84, 100, 28} : unset);
    xui_set_bounds(ui, view->heading, empty ? unset : (xui_rect){x, 84, fmaxf(0, chat_width - 40), 32});
    xui_set_bounds(ui, view->activity, (xui_rect){x, 115, fmaxf(0, chat_width - 96), 24});
    xui_set_bounds(ui, view->transcript_frame, empty ? unset : transcript);
    xui_set_bounds(ui, view->transcript_fill, empty ? unset :
        (xui_rect){1, 1, fmaxf(0, transcript.width - 2), fmaxf(0, transcript.height - 2)});
    xui_set_bounds(ui, view->transcript, empty ? unset : codua_chat_transcript_content_bounds(width, height, sidebar));
    xui_set_bounds(ui, view->welcome, show_welcome ? (xui_rect){x, welcome_top, chat_width, 40} : unset);
    xui_set_bounds(ui, view->welcome_hint, show_welcome ?
        (xui_rect){x, welcome_top + 40, chat_width, 30} : unset);

    boxes[CODUA_SEARCH] = sidebar ? (xui_rect){search_frame.x + search_radius, search_frame.y + 1,
        search_frame.width - 2 * search_radius, search_frame.height - 2} : unset;
    boxes[CODUA_ARCHIVE] = sidebar ? (xui_rect){187, 116, 48, 27} : unset;
    boxes[CODUA_CLASSIC_COLLAPSE] = sidebar ? (xui_rect){239, 116, 49, 27} : unset;
    boxes[CODUA_CLASSIC_SIDEBAR] = (xui_rect){0, 0, 46, CODUA_TITLE_HEIGHT};
    boxes[CODUA_CLASSIC_MENU] = (xui_rect){width - 190, 0, 46, CODUA_TITLE_HEIGHT};
    boxes[CODUA_CLASSIC_MINIMIZE] = (xui_rect){width - 138, 0, 46, CODUA_TITLE_HEIGHT};
    boxes[CODUA_CLASSIC_MAXIMIZE] = (xui_rect){width - 92, 0, 46, CODUA_TITLE_HEIGHT};
    boxes[CODUA_CLASSIC_CLOSE] = (xui_rect){width - 46, 0, 46, CODUA_TITLE_HEIGHT};
    boxes[CODUA_CLASSIC_TAB] = (xui_rect){6, 41, 180, 36};
    boxes[CODUA_CLASSIC_NEW_TAB] = (xui_rect){186, 41, 30, 36};
    boxes[CODUA_CLASSIC_ATTACH] = (xui_rect){x + 10, composer + 94, 30, 30};
    boxes[CODUA_EDITOR] = (xui_rect){x + 12, composer + 15, fmaxf(0, chat_width - 24), 74};
    boxes[CODUA_SEND] = (xui_rect){right - 44, composer + 94, 32, 30};
    boxes[CODUA_MODELS] = (xui_rect){right - 155, composer + 95, 102, 28};
    boxes[CODUA_ACTIONS] = (xui_rect){right - 32, 86, 32, 28};
    boxes[CODUA_RENAME] = (xui_rect){x, 115, fmaxf(0, chat_width - 142), 25};
    boxes[CODUA_RENAME_SAVE] = (xui_rect){right - 134, 115, 72, 25};
    boxes[CODUA_RENAME_CANCEL] = (xui_rect){right - 54, 115, 54, 25};

    for (int id = CODUA_START_PROJECT; id <= CODUA_START_DEBUG; ++id) boxes[id] = unset;
    if (empty && chat_width >= 260 && welcome_top + 137 <= composer) {
        const float button_width = fminf(144, (chat_width - 20) / 3);
        const float start_x = x + (chat_width - 3 * button_width - 20) / 2;
        for (int id = CODUA_START_PROJECT; id <= CODUA_START_DEBUG; ++id) {
            boxes[id] = (xui_rect){start_x + (id - CODUA_START_PROJECT) * (button_width + 10),
                welcome_top + 99, button_width, 38};
        }
    }
}
