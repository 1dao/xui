#include "chat_view.h"

#include <math.h>

static const float margin = 16;
static const float history_width = 272;

static const codua_chat_palette palettes[CODUA_THEME_COUNT] = {
    [CODUA_THEME_DARK] = {
        .background = {17, 25, 37, 255},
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
        xui_set_color(ui, view->activity, palette->secondary);
}

xui_rect codua_chat_transcript_bounds(float width, float height)
{
    return (xui_rect){CODUA_CONVERSATION_X, CODUA_TRANSCRIPT_TOP,
        fmaxf(0, width - margin - CODUA_CONVERSATION_X),
        fmaxf(0, height - margin - 64 - CODUA_TRANSCRIPT_TOP - margin)};
}

bool codua_chat_build(codua_chat_view *view, xui_ui *ui, xui_click_fn new_chat,
                      xui_select_fn select_chat, void *context)
{
    const codua_chat_palette *palette = codua_chat_colors(CODUA_THEME_DARK);
    const xui_rect unset = {0};
    view->caption = xui_add_label(ui, XUI_ROOT, (xui_rect){margin, 8, 102, 32},
        "历史会话", 19, palette->heading);
    xui_widget_id new_button = xui_add_button(ui, XUI_ROOT, (xui_rect){190, 9, 98, 30},
        "新对话", new_chat, context, NULL);
    view->heading = xui_add_label(ui, XUI_ROOT, unset, "新对话", 19, palette->heading);
    view->activity = xui_add_label(ui, XUI_ROOT, unset, "", 14, palette->secondary);
    view->history = xui_add_tree(ui, XUI_ROOT, unset, NULL, 0, select_chat, context, NULL);
    view->transcript = xui_add_tree(ui, XUI_ROOT, unset, NULL, 0, NULL, NULL, NULL);
    return view->caption != XUI_INVALID_WIDGET && new_button != XUI_INVALID_WIDGET &&
        view->heading != XUI_INVALID_WIDGET && view->activity != XUI_INVALID_WIDGET &&
        view->history != XUI_INVALID_WIDGET && view->transcript != XUI_INVALID_WIDGET &&
        codua_chat_apply_theme(view, ui, CODUA_THEME_DARK);
}

void codua_chat_layout(const codua_chat_view *view, xui_ui *ui, float width, float height,
                       xui_rect boxes[CODUA_CONTROL_COUNT])
{
    const float x = CODUA_CONVERSATION_X;
    const float right = width - margin;
    const float chat_width = fmaxf(0, right - x);
    const float composer = height - margin - 64;

    xui_resize(ui, width, height);
    xui_set_bounds(ui, view->history, (xui_rect){margin, CODUA_HISTORY_TOP, history_width,
        fmaxf(0, height - CODUA_HISTORY_TOP - margin)});
    xui_set_bounds(ui, view->heading, (xui_rect){x, 8, fmaxf(0, chat_width - 212), 32});
    xui_set_bounds(ui, view->activity, (xui_rect){x, 42, fmaxf(0, chat_width - 96), 24});
    xui_set_bounds(ui, view->transcript, codua_chat_transcript_bounds(width, height));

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
}
