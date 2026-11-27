#include "chat_view.h"

#include <math.h>

static const float margin = 16;
static const float history_width = 272;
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
        .background = {253, 253, 253, 255},
        .sidebar = {248, 246, 246, 255},
        .field = {253, 253, 253, 255},
        .outline = {208, 216, 215, 255},
        .heading = {32, 52, 55, 255},
        .secondary = {96, 113, 115, 255},
        .disabled = {110, 123, 124, 255},
        .theme = {
            .button = {{217, 220, 220, 255}, {207, 214, 214, 255}, {194, 204, 204, 255}, {32, 52, 55, 255}, 15},
            .tree = {{0, 0, 0, 0}, {239, 240, 240, 255}, {233, 232, 232, 255},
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

bool codua_chat_apply_theme(const codua_chat_view *view, xui_ui *ui, codua_chat_theme theme)
{
    const codua_chat_palette *palette = codua_chat_colors(theme);
    const bool classic = theme == CODUA_THEME_CLASSIC;
    return view && xui_set_theme(ui, &palette->theme) && xui_set_color(ui, XUI_ROOT, palette->background) &&
        xui_tree_show_folders(ui, view->history, classic) &&
        xui_set_corner_radius(ui, view->history, classic ? 7.0f : 0.0f) &&
        xui_set_color(ui, view->caption, palette->heading) && xui_set_color(ui, view->heading, palette->heading) &&
        xui_set_color(ui, view->activity, palette->secondary) &&
        xui_set_color(ui, view->sidebar, palette->sidebar) &&
        xui_set_color(ui, view->search_frame, palette->outline) &&
        xui_set_color(ui, view->search_fill, palette->sidebar) &&
        xui_set_color(ui, view->composer, palette->outline) &&
        xui_set_color(ui, view->composer_fill, palette->field) &&
        xui_set_color(ui, view->composer_hint, palette->secondary) &&
        xui_set_color(ui, view->welcome, palette->heading) &&
        xui_set_color(ui, view->welcome_hint, palette->secondary) &&
        xui_set_color(ui, view->workspace, palette->heading) &&
        xui_set_color(ui, view->readiness, palette->secondary) &&
        xui_set_color(ui, view->composer_mode, palette->heading) &&
        xui_set_corner_radius(ui, view->new_chat, classic ? 9.0f : 0.0f) &&
        xui_set_text(ui, view->new_chat, classic ? "+ 新对话" : "新对话");
}

xui_rect codua_chat_transcript_bounds(float width, float height, codua_chat_theme theme, bool sidebar)
{
    const bool classic = theme == CODUA_THEME_CLASSIC;
    const float x = classic ? (sidebar ? 320.0f : 20.0f) : (float)CODUA_CONVERSATION_X;
    const float composer_height = classic ? 142.0f : 64.0f;
    const float top = classic ? 140.0f : (float)CODUA_TRANSCRIPT_TOP;
    return (xui_rect){x, top, fmaxf(0, width - (classic ? 20.0f : margin) - x),
        fmaxf(0, height - margin - composer_height - top - margin)};
}

bool codua_chat_build(codua_chat_view *view, xui_ui *ui, xui_click_fn new_chat,
                      xui_select_fn select_chat, void *context)
{
    const codua_chat_palette *palette = codua_chat_colors(CODUA_THEME_DARK);
    const xui_rect unset = {0};
    view->sidebar = xui_add_panel(ui, XUI_ROOT, unset, palette->sidebar);
    view->search_frame = xui_add_panel(ui, XUI_ROOT, unset, palette->outline);
    view->search_fill = xui_add_panel(ui, view->search_frame, unset, palette->sidebar);
    view->title_bar = xui_add_panel(ui, XUI_ROOT, unset, (xui_color){228, 234, 233, 255});
    view->tab_rule = xui_add_panel(ui, XUI_ROOT, unset, (xui_color){224, 228, 228, 255});
    view->workspace_fill = xui_add_panel(ui, view->title_bar, unset, (xui_color){214, 223, 222, 255});
    view->workspace = xui_add_label(ui, view->workspace_fill, unset, "", 15, palette->heading);
    view->readiness = xui_add_label(ui, view->title_bar, unset, "ready", 12, palette->secondary);
    view->composer = xui_add_panel(ui, XUI_ROOT, unset, palette->outline);
    view->composer_fill = xui_add_panel(ui, view->composer, unset, palette->field);
    view->composer_mode_fill = xui_add_panel(ui, view->composer_fill, unset, (xui_color){231, 233, 233, 255});
    view->composer_mode = xui_add_label(ui, view->composer_mode_fill, unset, "写入 · 自动执行", 15, palette->heading);
    view->composer_hint = xui_add_label(ui, view->composer_fill, unset, "Enter 换行 · Ctrl+Enter 发送", 13,
        palette->secondary);
    view->caption = xui_add_label(ui, XUI_ROOT, (xui_rect){margin, 8, 102, 32},
        "历史会话", 19, palette->heading);
    view->new_chat = xui_add_button(ui, XUI_ROOT, (xui_rect){190, 9, 98, 30}, "新对话", new_chat, context, NULL);
    view->heading = xui_add_label(ui, XUI_ROOT, unset, "新对话", 19, palette->heading);
    view->activity = xui_add_label(ui, XUI_ROOT, unset, "", 14, palette->secondary);
    view->history = xui_add_tree(ui, XUI_ROOT, unset, NULL, 0, select_chat, context, NULL);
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
        xui_set_corner_radius(ui, view->search_frame, search_radius) &&
        xui_set_corner_radius(ui, view->search_fill, search_radius - 1) &&
        xui_set_corner_radius(ui, view->composer, 17.0f) &&
        xui_set_corner_radius(ui, view->composer_fill, 16.0f) &&
        xui_set_corner_radius(ui, view->composer_mode_fill, 12.0f) &&
        xui_set_corner_radius(ui, view->workspace_fill, 6.0f) &&
        codua_chat_apply_theme(view, ui, CODUA_THEME_DARK);
}

void codua_chat_layout(const codua_chat_view *view, xui_ui *ui, float width, float height,
                       xui_rect boxes[CODUA_CONTROL_COUNT], codua_chat_theme theme, bool empty, bool sidebar)
{
    const bool classic = theme == CODUA_THEME_CLASSIC;
    const xui_rect unset = {0};
    const xui_rect transcript = codua_chat_transcript_bounds(width, height, theme, sidebar);
    const float x = transcript.x;
    const float right = width - (classic ? 20.0f : margin);
    const float chat_width = fmaxf(0, right - x);
    const float composer = height - (classic ? 13.0f : margin) - (classic ? 142 : 64);
    const float welcome_top = classic ? CODUA_CLASSIC_TABS + fmaxf(12, (composer - CODUA_CLASSIC_TABS) * 0.32f - 32) : 0;
    const bool show_welcome = classic && empty && welcome_top + 70 <= composer;
    const xui_rect search_frame = classic && sidebar ? (xui_rect){12, 116, 169, 27} : unset;

    xui_resize(ui, width, height);
    xui_set_bounds(ui, view->sidebar, classic && sidebar ?
        (xui_rect){0, CODUA_CLASSIC_TABS, 300, fmaxf(0, height - CODUA_CLASSIC_TABS)} : unset);
    xui_set_bounds(ui, view->search_frame, search_frame);
    xui_set_bounds(ui, view->search_fill, search_frame.width > 0 ?
        (xui_rect){1, 1, search_frame.width - 2, search_frame.height - 2} : unset);
    xui_set_bounds(ui, view->title_bar, classic ? (xui_rect){0, 0, width, CODUA_CLASSIC_TITLE} : unset);
    xui_set_bounds(ui, view->tab_rule, classic ? (xui_rect){0, CODUA_CLASSIC_TABS - 1, width, 1} : unset);
    xui_set_bounds(ui, view->workspace_fill, (xui_rect){50, 8, 105, 22});
    xui_set_bounds(ui, view->workspace, (xui_rect){8, 0, 89, 22});
    xui_set_bounds(ui, view->readiness, (xui_rect){170, 0, 80, CODUA_CLASSIC_TITLE});
    xui_set_bounds(ui, view->composer, classic ? (xui_rect){x, composer, chat_width, 142} : unset);
    xui_set_bounds(ui, view->composer_fill, classic ? (xui_rect){1, 1, fmaxf(0, chat_width - 2), 140} : unset);
    xui_set_bounds(ui, view->composer_mode_fill, classic ? (xui_rect){47, 93, 132, 30} : unset);
    xui_set_bounds(ui, view->composer_mode, (xui_rect){0, 0, 132, 30});
    xui_set_bounds(ui, view->composer_hint, classic ? (xui_rect){187, 93, fmaxf(0, chat_width - 330), 30} : unset);
    const float history_top = classic ? (float)CODUA_CLASSIC_HISTORY : (float)CODUA_HISTORY_TOP;
    xui_set_bounds(ui, view->history, classic && !sidebar ? unset :
        (xui_rect){classic ? 12.0f : margin, history_top, classic ? 276.0f : history_width,
            fmaxf(0, height - history_top - margin)});
    xui_set_bounds(ui, view->caption, !classic ? (xui_rect){margin, 8, 102, 32} :
        sidebar ? (xui_rect){15, 84, 102, 28} : unset);
    xui_set_bounds(ui, view->new_chat, !classic ? (xui_rect){190, 9, 98, 30} :
        sidebar ? (xui_rect){188, 84, 100, 28} : unset);
    xui_set_bounds(ui, view->heading, classic && empty ? unset :
        (xui_rect){x, classic ? 84.0f : 8.0f, fmaxf(0, chat_width - (classic ? 94 : 212)), 32});
    xui_set_bounds(ui, view->activity, (xui_rect){x, classic ? 115.0f : 42.0f, fmaxf(0, chat_width - 96), 24});
    xui_set_bounds(ui, view->transcript, classic && empty ? unset :
        (xui_rect){x, transcript.y, chat_width, transcript.height});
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
    for (int id = CODUA_START_PROJECT; id < CODUA_CONTROL_COUNT; ++id) boxes[id] = unset;
    if (classic) {
        boxes[CODUA_THEME] = unset;
        boxes[CODUA_SEARCH] = sidebar ?
            (xui_rect){search_frame.x + search_radius, search_frame.y + 1,
                search_frame.width - 2 * search_radius, search_frame.height - 2} : unset;
        boxes[CODUA_ARCHIVE] = sidebar ? (xui_rect){187, 116, 48, 27} : unset;
        boxes[CODUA_CLASSIC_COLLAPSE] = sidebar ? (xui_rect){239, 116, 49, 27} : unset;
        boxes[CODUA_CLASSIC_SIDEBAR] = (xui_rect){0, 0, 46, CODUA_CLASSIC_TITLE};
        boxes[CODUA_CLASSIC_MENU] = (xui_rect){width - 190, 0, 46, CODUA_CLASSIC_TITLE};
        boxes[CODUA_CLASSIC_MINIMIZE] = (xui_rect){width - 138, 0, 46, CODUA_CLASSIC_TITLE};
        boxes[CODUA_CLASSIC_MAXIMIZE] = (xui_rect){width - 92, 0, 46, CODUA_CLASSIC_TITLE};
        boxes[CODUA_CLASSIC_CLOSE] = (xui_rect){width - 46, 0, 46, CODUA_CLASSIC_TITLE};
        boxes[CODUA_CLASSIC_TAB] = (xui_rect){6, 41, 180, 36};
        boxes[CODUA_CLASSIC_NEW_TAB] = (xui_rect){186, 41, 30, 36};
        boxes[CODUA_CLASSIC_ATTACH] = (xui_rect){x + 10, composer + 94, 30, 30};
        boxes[CODUA_EDITOR] = (xui_rect){x + 12, composer + 15, fmaxf(0, chat_width - 24), 74};
        boxes[CODUA_SEND] = (xui_rect){right - 44, composer + 94, 32, 30};
        boxes[CODUA_MODELS] = (xui_rect){right - 155, composer + 95, 102, 28};
        boxes[CODUA_ACTIONS].y = 93;
        boxes[CODUA_RENAME].y = boxes[CODUA_RENAME_SAVE].y = boxes[CODUA_RENAME_CANCEL].y = 115;
        if (empty && chat_width >= 260 && welcome_top + 137 <= composer) {
            const float button_width = fminf(144, (chat_width - 20) / 3);
            const float start_x = x + (chat_width - 3 * button_width - 20) / 2;
            for (int id = CODUA_START_PROJECT; id <= CODUA_START_DEBUG; ++id) {
                boxes[id] = (xui_rect){start_x + (id - CODUA_START_PROJECT) * (button_width + 10),
                    welcome_top + 99, button_width, 38};
            }
        }
    }
}
