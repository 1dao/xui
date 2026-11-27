#include "chat_view.h"

#include <math.h>

static const float margin = 16;
static const float history_width = 272;

static const codua_chat_palette palettes[CODUA_THEME_COUNT] = {
    [CODUA_THEME_DARK] = {
        .background = {17, 25, 37, 255},
        .sidebar = {25, 36, 53, 255},
        .field = {34, 49, 72, 255},
        .outline = {66, 84, 109, 255},
        .heading = {245, 248, 253, 255},
        .secondary = {162, 181, 207, 255},
        .disabled = {137, 154, 176, 255},
        .theme = {
            .button = {{40, 90, 177, 255}, {43, 96, 188, 255}, {31, 70, 140, 255}, {245, 248, 253, 255}, 16},
            .tree = {{25, 36, 53, 255}, {35, 47, 65, 255}, {44, 75, 115, 255}, {221, 231, 245, 255},
                {141, 167, 202, 255}, 24, 16, 15},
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
        .theme = {
            .button = {{40, 90, 177, 255}, {34, 81, 163, 255}, {29, 65, 132, 255}, {255, 255, 255, 255}, 16},
            .tree = {{249, 251, 254, 255}, {229, 238, 250, 255}, {201, 221, 248, 255}, {30, 45, 68, 255},
                {75, 105, 147, 255}, 24, 16, 15},
        },
    },
    [CODUA_THEME_CLASSIC] = {
        .background = {252, 252, 252, 255},
        .sidebar = {247, 245, 245, 255},
        .field = {252, 252, 252, 255},
        .outline = {208, 216, 215, 255},
        .heading = {32, 52, 55, 255},
        .secondary = {96, 113, 115, 255},
        .disabled = {110, 123, 124, 255},
        .theme = {
            .button = {{36, 56, 59, 255}, {57, 78, 80, 255}, {23, 41, 44, 255}, {252, 252, 252, 255}, 15},
            .tree = {{0, 0, 0, 0}, {237, 237, 237, 255}, {229, 231, 229, 255},
                {45, 64, 67, 255}, {120, 135, 135, 255}, 30, 16, 15},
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
    [CODUA_THEME] = {CODUA_BUTTON, "主题", NULL, 0, true, true},
    [CODUA_START_PROJECT] = {CODUA_BUTTON, "理解项目", NULL, 0, false, true},
    [CODUA_START_FEATURE] = {CODUA_BUTTON, "实现功能", NULL, 0, false, true},
    [CODUA_START_DEBUG] = {CODUA_BUTTON, "排查问题", NULL, 0, false, true},
};

const codua_control_spec *codua_chat_controls(void) { return controls; }

const codua_chat_palette *codua_chat_colors(codua_chat_theme theme)
{
    return &palettes[(unsigned)theme < CODUA_THEME_COUNT ? theme : CODUA_THEME_DARK];
}

bool codua_chat_apply_theme(const codua_chat_view *view, xui_ui *ui, codua_chat_theme theme)
{
    const codua_chat_palette *palette = codua_chat_colors(theme);
    return view && xui_set_theme(ui, &palette->theme) && xui_set_color(ui, XUI_ROOT, palette->background) &&
        xui_set_color(ui, view->caption, palette->heading) && xui_set_color(ui, view->heading, palette->heading) &&
        xui_set_color(ui, view->activity, palette->secondary) &&
        xui_set_color(ui, view->sidebar, palette->sidebar) &&
        xui_set_color(ui, view->composer, palette->outline) &&
        xui_set_color(ui, view->composer_fill, palette->field) &&
        xui_set_color(ui, view->composer_hint, palette->secondary) &&
        xui_set_color(ui, view->welcome, palette->heading) &&
        xui_set_color(ui, view->welcome_hint, palette->secondary);
}

xui_rect codua_chat_transcript_bounds(float width, float height, codua_chat_theme theme)
{
    const bool classic = theme == CODUA_THEME_CLASSIC;
    const float x = classic ? 320.0f : (float)CODUA_CONVERSATION_X;
    const float composer_height = classic ? 140.0f : 64.0f;
    return (xui_rect){x, CODUA_TRANSCRIPT_TOP, fmaxf(0, width - margin - x),
        fmaxf(0, height - margin - composer_height - CODUA_TRANSCRIPT_TOP - margin)};
}

bool codua_chat_build(codua_chat_view *view, xui_ui *ui, xui_click_fn new_chat,
                      xui_select_fn select_chat, void *context)
{
    const codua_chat_palette *palette = codua_chat_colors(CODUA_THEME_DARK);
    const xui_rect unset = {0};
    view->sidebar = xui_add_panel(ui, XUI_ROOT, unset, palette->sidebar);
    view->composer = xui_add_panel(ui, XUI_ROOT, unset, palette->outline);
    view->composer_fill = xui_add_panel(ui, view->composer, unset, palette->field);
    view->composer_hint = xui_add_label(ui, view->composer_fill, unset, "Enter 换行 · Ctrl+Enter 发送", 13,
        palette->secondary);
    view->caption = xui_add_label(ui, XUI_ROOT, (xui_rect){margin, 8, 102, 32},
        "历史会话", 19, palette->heading);
    xui_widget_id new_button = xui_add_button(ui, XUI_ROOT, (xui_rect){190, 9, 98, 30},
        "新对话", new_chat, context, NULL);
    view->heading = xui_add_label(ui, XUI_ROOT, unset, "新对话", 19, palette->heading);
    view->activity = xui_add_label(ui, XUI_ROOT, unset, "", 14, palette->secondary);
    view->history = xui_add_tree(ui, XUI_ROOT, unset, NULL, 0, select_chat, context, NULL);
    view->transcript = xui_add_tree(ui, XUI_ROOT, unset, NULL, 0, NULL, NULL, NULL);
    view->welcome = xui_add_label(ui, XUI_ROOT, unset, "从一个想法开始", 26, palette->heading);
    view->welcome_hint = xui_add_label(ui, XUI_ROOT, unset, "读懂项目、修改代码，或一起解决一个问题。",
        15, palette->secondary);
    return view->caption != XUI_INVALID_WIDGET && new_button != XUI_INVALID_WIDGET &&
        view->heading != XUI_INVALID_WIDGET && view->activity != XUI_INVALID_WIDGET &&
        view->history != XUI_INVALID_WIDGET && view->transcript != XUI_INVALID_WIDGET &&
        xui_set_label_alignment(ui, view->welcome, XUI_TEXT_CENTER) &&
        xui_set_label_alignment(ui, view->welcome_hint, XUI_TEXT_CENTER) &&
        codua_chat_apply_theme(view, ui, CODUA_THEME_DARK);
}

void codua_chat_layout(const codua_chat_view *view, xui_ui *ui, float width, float height,
                       xui_rect boxes[CODUA_CONTROL_COUNT], codua_chat_theme theme, bool empty)
{
    const bool classic = theme == CODUA_THEME_CLASSIC;
    const xui_rect unset = {0};
    const xui_rect transcript = codua_chat_transcript_bounds(width, height, theme);
    const float x = transcript.x;
    const float right = width - margin;
    const float chat_width = fmaxf(0, right - x);
    const float composer = height - margin - (classic ? 140 : 64);
    const float welcome_top = transcript.y + transcript.height * 0.28f;
    const bool show_welcome = classic && empty && welcome_top + 70 <= composer;

    xui_resize(ui, width, height);
    xui_set_bounds(ui, view->sidebar, classic ? (xui_rect){0, 0, 300, height} : unset);
    xui_set_bounds(ui, view->composer, classic ? (xui_rect){x, composer, chat_width, 140} : unset);
    xui_set_bounds(ui, view->composer_fill, classic ? (xui_rect){1, 1, fmaxf(0, chat_width - 2), 138} : unset);
    xui_set_bounds(ui, view->composer_hint, classic ? (xui_rect){15, 99, fmaxf(0, chat_width - 292), 28} : unset);
    xui_set_bounds(ui, view->history, (xui_rect){margin, CODUA_HISTORY_TOP, history_width,
        fmaxf(0, height - CODUA_HISTORY_TOP - margin)});
    xui_set_bounds(ui, view->heading, classic && empty ? unset :
        (xui_rect){x, 8, fmaxf(0, chat_width - (classic ? 0 : 212)), 32});
    xui_set_bounds(ui, view->activity, (xui_rect){x, 42, fmaxf(0, chat_width - 96), 24});
    xui_set_bounds(ui, view->transcript, classic && empty ? unset : transcript);
    xui_set_bounds(ui, view->welcome, show_welcome ? (xui_rect){x, welcome_top, chat_width, 40} : unset);
    xui_set_bounds(ui, view->welcome_hint, show_welcome ?
        (xui_rect){x, welcome_top + 40, chat_width, 30} : unset);

    boxes[CODUA_EDITOR] = (xui_rect){x, composer, fmaxf(0, chat_width - 72 - margin), 64};
    boxes[CODUA_SEND] = (xui_rect){right - 72, composer, 72, 64};
    boxes[CODUA_SEARCH] = (xui_rect){margin, 47, 200, 27};
    boxes[CODUA_ARCHIVE] = (xui_rect){222, 47, 66, 27};
    boxes[CODUA_MODELS] = (xui_rect){right - 200, 11, 200, 28};
    boxes[CODUA_ACTIONS] = (xui_rect){right - 86, 43, 86, 25};
    boxes[CODUA_RENAME] = (xui_rect){x, 43, fmaxf(0, chat_width - 142), 25};
    boxes[CODUA_RENAME_SAVE] = (xui_rect){right - 134, 43, 72, 25};
    boxes[CODUA_RENAME_CANCEL] = (xui_rect){right - 54, 43, 54, 25};
    boxes[CODUA_THEME] = (xui_rect){122, 9, 60, 30};
    for (int id = CODUA_START_PROJECT; id <= CODUA_START_DEBUG; ++id) boxes[id] = unset;
    if (classic) {
        boxes[CODUA_EDITOR] = (xui_rect){x + 10, composer + 10, fmaxf(0, chat_width - 20), 86};
        boxes[CODUA_SEND] = (xui_rect){right - 75, composer + 99, 64, 30};
        boxes[CODUA_MODELS] = (xui_rect){right - 268, composer + 100, 182, 28};
        if (empty && chat_width >= 260 && welcome_top + 130 <= composer) {
            const float button_width = fminf(144, (chat_width - 20) / 3);
            const float start_x = x + (chat_width - 3 * button_width - 20) / 2;
            for (int id = CODUA_START_PROJECT; id <= CODUA_START_DEBUG; ++id) {
                boxes[id] = (xui_rect){start_x + (id - CODUA_START_PROJECT) * (button_width + 10),
                    welcome_top + 82, button_width, 36};
            }
        }
    }
}
