#include "win32_controls.h"
#include "utils.h"

#include <dwmapi.h>
#include <windowsx.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static void control_error(xui_chat_error *error, const char *message)
{
    if (error) snprintf(error->message, sizeof(error->message), "%s", message);
}

xui_win32_edit_frame xui_win32_chat_sidebar_frame(const codua_chat_palette *colors)
{
    return (xui_win32_edit_frame){colors->sidebar, colors->sidebar, colors->outline};
}

xui_win32_combo_style xui_win32_chat_model_style(const codua_chat_palette *colors)
{
    return (xui_win32_combo_style){colors->field, colors->sidebar, colors->outline, colors->theme.tree.text,
        colors->disabled, colors->theme.tree.selected, colors->theme.tree.indicator, XUI_WIN32_CHAT_POPUP_RADIUS};
}

static void apply_inspector_colors(const xui_win32_chat_controls *controls)
{
    if (!controls->tree) return;
    const codua_chat_palette *colors = &controls->colors;
    TreeView_SetBkColor(controls->tree, xui_win32_color(colors->sidebar));
    TreeView_SetTextColor(controls->tree, xui_win32_color(colors->theme.tree.text));
    TreeView_SetLineColor(controls->tree, xui_win32_color(colors->secondary));
}

void xui_win32_chat_controls_dispose(xui_win32_chat_controls *controls)
{
    if (controls->font) DeleteObject(controls->font);
    if (controls->inspector_font) DeleteObject(controls->inspector_font);
    if (controls->images) ImageList_Destroy(controls->images);
    if (controls->field_brush) DeleteObject(controls->field_brush);
    if (controls->search_brush) DeleteObject(controls->search_brush);
    xui_win32_edit_scrollbar_destroy(controls->scrollbar);
}

void xui_win32_chat_clear_transcript_selection(const xui_win32_chat_controls *controls)
{
    if (!xui_tree_copy_text(controls->ui, controls->transcript, NULL, 0)) return;
    xui_tree_clear_text_selection(controls->ui, controls->transcript);
    InvalidateRect(controls->owner, NULL, FALSE);
}

static void paint_editor_placeholder(const xui_win32_chat_controls *controls, HWND edit, HDC dc)
{
    static const wchar_t placeholder[] = L"问点什么，或描述一个任务…   @ 引用文件";
    RECT bounds = {0};
    GetClientRect(edit, &bounds);
    const UINT dpi = GetDpiForWindow(edit);
    bounds.left += MulDiv(8, dpi, 96);
    bounds.bottom = MulDiv(27, dpi, 96);
    xui_win32_paint_control_text(dc, edit, bounds, placeholder, sizeof(placeholder) / sizeof(*placeholder) - 1,
        controls->colors.secondary, DT_LEFT);
}

static LRESULT CALLBACK chat_edit_proc(HWND control, UINT message, WPARAM wparam, LPARAM lparam,
    UINT_PTR id, DWORD_PTR context)
{
    xui_win32_chat_controls *controls = (xui_win32_chat_controls *)context;
    if (message == WM_SETFOCUS || message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN ||
        (message == WM_KEYDOWN && wparam != VK_CONTROL && wparam != VK_SHIFT && wparam != VK_MENU)) {
        xui_win32_chat_clear_transcript_selection(controls);
    }
    if (message == WM_IME_STARTCOMPOSITION) {
        controls->ime_editor = control;
    } else if (message == WM_IME_ENDCOMPOSITION || message == WM_KILLFOCUS || message == WM_NCDESTROY) {
        if (controls->ime_editor == control) controls->ime_editor = NULL;
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(control, chat_edit_proc, id);
    LRESULT result = DefSubclassProc(control, message, wparam, lparam);
    if (control != controls->items[CODUA_EDITOR]) return result;
    if (message == WM_SETFOCUS || message == WM_KILLFOCUS) InvalidateRect(control, NULL, TRUE);
    if ((message == WM_PAINT || message == WM_PRINTCLIENT) && GetFocus() != control &&
        GetWindowTextLengthW(control) == 0) {
        HDC dc = message == WM_PAINT ? GetDC(control) : (HDC)wparam;
        if (dc) {
            paint_editor_placeholder(controls, control, dc);
            if (message == WM_PAINT) ReleaseDC(control, dc);
        }
    }
    return result;
}

static wchar_t *wide_label(const char *label)
{
    return xui_utf8_to_utf16_alloc(label, strlen(label));
}

static HWND create_control(HWND owner, HINSTANCE instance, codua_chat_control id, const codua_control_spec *spec,
    const codua_chat_palette *colors)
{
    DWORD styles = WS_CHILD | WS_TABSTOP | (spec->visible ? WS_VISIBLE : 0);
    const wchar_t *window_type = NULL;
    switch (spec->kind) {
    case CODUA_FIELD:
        styles |= ES_AUTOHSCROLL;
        break;
    case CODUA_MULTILINE:
        styles |= WS_CLIPCHILDREN | ES_MULTILINE | ES_AUTOVSCROLL;
        break;
    case CODUA_BUTTON:
        window_type = L"BUTTON";
        styles |= BS_OWNERDRAW;
        break;
    case CODUA_CHOICES:
        window_type = L"COMBOBOX";
        styles |= CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS;
        break;
    }
    wchar_t *label = wide_label(spec->label);
    if (!label) return NULL;
    HWND control = NULL;
    if (window_type) {
        control = CreateWindowExW(0, window_type, label, styles, 0, 0, 0, 0, owner, NULL, instance, NULL);
    } else {
        wchar_t *name = wide_label(codua_chat_control_name(id));
        wchar_t *placeholder = spec->placeholder ? wide_label(spec->placeholder) : NULL;
        if (name && (!spec->placeholder || placeholder)) {
            const xui_win32_edit_frame frame = id == CODUA_SEARCH ? xui_win32_chat_sidebar_frame(colors)
                : (xui_win32_edit_frame){colors->background, colors->field, colors->outline};
            const xui_win32_edit_spec edit = {name, label, placeholder, styles, 0, (UINT)spec->text_limit,
                spec->kind == CODUA_FIELD ? &frame : NULL};
            control = xui_win32_edit_create(owner, instance, (RECT){0}, &edit);
        }
        free(placeholder);
        free(name);
    }
    free(label);
    return control;
}

bool xui_win32_chat_controls_create(xui_win32_chat_controls *controls, HWND owner, HINSTANCE instance,
    xui_ui *ui, xui_widget_id transcript, xui_chat_error *error)
{
    controls->owner = owner;
    controls->ui = ui;
    controls->transcript = transcript;
    const codua_control_spec *specs = codua_chat_controls();
    for (size_t i = 0; i < CODUA_CONTROL_COUNT; ++i) {
        const codua_control_spec *spec = &specs[i];
        HWND control = create_control(owner, instance, (codua_chat_control)i, spec, &controls->colors);
        if (!control) {
            control_error(error, "Could not create a chat control");
            return false;
        }
        if (i == CODUA_CLASSIC_CLOSE && !xui_win32_attach_close_button(control)) {
            control_error(error, "Could not configure the window close button");
            return false;
        }
        if (spec->kind == CODUA_CHOICES && !xui_win32_attach_combo(control, xui_win32_chat_model_style(&controls->colors))) {
            control_error(error, "Could not style the model selector");
            return false;
        }
        if ((spec->kind == CODUA_FIELD || spec->kind == CODUA_MULTILINE) &&
            !SetWindowSubclass(control, chat_edit_proc, 0, (DWORD_PTR)controls)) {
            control_error(error, "Could not track IME composition");
            return false;
        }
        EnableWindow(control, spec->enabled);
        controls->items[i] = control;
    }
    return true;
}

bool xui_win32_chat_controls_attach_scrollbar(xui_win32_chat_controls *controls, HINSTANCE instance)
{
    const codua_chat_palette *colors = &controls->colors;
    controls->scrollbar = xui_win32_edit_scrollbar_create(controls->items[CODUA_EDITOR], instance,
        (xui_win32_scrollbar_colors){colors->field, colors->theme.tree.indicator, colors->disabled});
    return controls->scrollbar != NULL;
}

bool xui_win32_chat_inspector_create(xui_win32_chat_controls *controls, HWND owner, HINSTANCE instance,
    xui_chat_error *error)
{
    INITCOMMONCONTROLSEX common = {sizeof(common), ICC_TREEVIEW_CLASSES};
    if (!InitCommonControlsEx(&common)) {
        control_error(error, "Could not initialize the workspace tree");
        return false;
    }
    const struct {
        HWND *control;
        const wchar_t *kind, *caption;
        DWORD style;
    } specs[] = {
        {&controls->title, L"STATIC", L"工作区文件", SS_CENTERIMAGE},
        {&controls->description, L"STATIC", L"", SS_CENTERIMAGE | SS_PATHELLIPSIS},
        {&controls->action, L"BUTTON", L"", WS_TABSTOP | BS_OWNERDRAW},
        {&controls->close, L"BUTTON", L"×", WS_TABSTOP | BS_OWNERDRAW},
        {&controls->tree, WC_TREEVIEWW, L"", WS_TABSTOP | TVS_HASBUTTONS | TVS_LINESATROOT |
            TVS_SHOWSELALWAYS | TVS_FULLROWSELECT | TVS_NOHSCROLL},
    };
    for (size_t i = 0; i < sizeof(specs) / sizeof(*specs); ++i) {
        HWND control = CreateWindowExW(0, specs[i].kind, specs[i].caption, WS_CHILD | specs[i].style,
            0, 0, 0, 0, owner, NULL, instance, NULL);
        if (!control) {
            control_error(error, "Could not create a workspace control");
            return false;
        }
        *specs[i].control = control;
    }
    if (!xui_win32_create_tooltip(owner, controls->close, instance, L"关闭面板")) {
        control_error(error, "Could not create the inspector close tooltip");
        return false;
    }
    TreeView_SetUnicodeFormat(controls->tree, TRUE);
    apply_inspector_colors(controls);
    return true;
}

static HFONT make_font(UINT dpi, DWORD quality)
{
    return CreateFontW(-MulDiv(14, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, quality, DEFAULT_PITCH, L"Segoe UI");
}

bool xui_win32_chat_controls_set_font(xui_win32_chat_controls *controls, UINT dpi, bool workspace)
{
    if (controls->font && controls->font_dpi == dpi) return true;
    // Match DirectWrite at 14 DIPs. The inspector uses grayscale like the history view.
    HFONT font = make_font(dpi, CLEARTYPE_QUALITY);
    if (!font) return false;
    HFONT inspector = make_font(dpi, ANTIALIASED_QUALITY);
    HIMAGELIST images = inspector ? xui_win32_workspace_folder_images(dpi) : NULL;
    if (!images) {
        if (inspector) DeleteObject(inspector);
        DeleteObject(font);
        return false;
    }
    for (size_t i = 0; i < CODUA_CONTROL_COUNT; ++i) {
        SendMessageW(controls->items[i], WM_SETFONT, (WPARAM)font, TRUE);
    }
    const HWND panels[] = {controls->title, controls->description, controls->action, controls->close, controls->tree};
    for (size_t i = 0; i < sizeof(panels) / sizeof(*panels); ++i) {
        if (panels[i]) SendMessageW(panels[i], WM_SETFONT, (WPARAM)inspector, TRUE);
    }
    TreeView_SetItemHeight(controls->tree, MulDiv(24, dpi, 96));
    if (controls->font) DeleteObject(controls->font);
    if (controls->inspector_font) DeleteObject(controls->inspector_font);
    if (workspace) TreeView_SetImageList(controls->tree, images, TVSIL_NORMAL);
    if (controls->images) ImageList_Destroy(controls->images);
    controls->font = font;
    controls->inspector_font = inspector;
    controls->images = images;
    controls->font_dpi = dpi;
    return true;
}

bool xui_win32_chat_controls_set_theme(xui_win32_chat_controls *controls, HWND owner, xui_ui *ui,
    const codua_chat_view *view, codua_chat_theme theme,
    const xui_win32_palette *overrides, xui_chat_error *error)
{
    const codua_chat_palette colors = xui_win32_chat_palette(theme, overrides);
    HBRUSH brush = CreateSolidBrush(xui_win32_color(colors.field));
    if (!brush) {
        control_error(error, "Could not create the chat field brush");
        return false;
    }
    HBRUSH search = CreateSolidBrush(xui_win32_color(colors.sidebar));
    if (!search || !codua_chat_apply_palette(view, ui, theme, &colors)) {
        DeleteObject(brush);
        if (search) DeleteObject(search);
        control_error(error, "Could not apply the chat theme");
        return false;
    }
    if (controls->field_brush) DeleteObject(controls->field_brush);
    if (controls->search_brush) DeleteObject(controls->search_brush);
    controls->field_brush = brush;
    controls->search_brush = search;
    controls->theme = theme;
    controls->colors = colors;
    const HWND model = controls->items[CODUA_MODELS];
    if (model && !xui_win32_attach_combo(model, xui_win32_chat_model_style(&colors))) {
        control_error(error, "Could not update the model selector style");
        return false;
    }
    xui_win32_edit_set_frame(controls->items[CODUA_SEARCH], xui_win32_chat_sidebar_frame(&colors));
    xui_win32_edit_set_frame(controls->items[CODUA_RENAME],
        (xui_win32_edit_frame){colors.background, colors.field, colors.outline});
    apply_inspector_colors(controls);
    xui_win32_edit_scrollbar_set_colors(controls->scrollbar,
        (xui_win32_scrollbar_colors){colors.field, colors.theme.tree.indicator, colors.disabled});
    const COLORREF caption = xui_win32_color(colors.background);
    const COLORREF text = xui_win32_color(colors.theme.tree.text);
    const COLORREF border = xui_win32_color(colors.outline);
    DwmSetWindowAttribute(owner, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
    DwmSetWindowAttribute(owner, DWMWA_TEXT_COLOR, &text, sizeof(text));
    DwmSetWindowAttribute(owner, DWMWA_BORDER_COLOR, &border, sizeof(border));
    RedrawWindow(owner, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    return true;
}

void xui_win32_chat_controls_layout(const xui_win32_chat_controls *controls, xui_ui *ui,
    const codua_chat_view *view, UINT dpi, xui_win32_inspector_page panel)
{
    const float scale = dpi / 96.0f;
    for (size_t i = 0; i < CODUA_CONTROL_COUNT; ++i) {
        xui_rect box = {0};
        xui_get_visible_bounds(ui, view->control_slots[i], &box);
        if (i == CODUA_MODELS) {
            SendMessageW(controls->items[i], CB_SETITEMHEIGHT, (WPARAM)-1, lroundf(box.height * scale) - 4);
            SendMessageW(controls->items[i], CB_SETITEMHEIGHT, 0, lroundf(26 * scale));
            box.height = 300;
        } else if (i == CODUA_EDITOR) {
            SendMessageW(controls->items[i], EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                MAKELPARAM(lroundf(8 * scale), lroundf((XUI_SCROLLBAR_GUTTER + 4) * scale)));
        }
        // Rename and action visibility are managed by the composer.
        xui_win32_place_control(controls->items[i], box, dpi, i >= CODUA_START_PROJECT || i == CODUA_SEARCH);
    }
    xui_win32_edit_scrollbar_layout(controls->scrollbar);
    if (!controls->tree) return;
    const HWND panels[CODUA_INSPECTOR_CONTROL_COUNT] = {
        controls->title, controls->action, controls->close, controls->description, controls->tree,
    };
    for (size_t i = 0; i < CODUA_INSPECTOR_CONTROL_COUNT; ++i) {
        bool allowed = i != CODUA_INSPECTOR_ACTION || panel == XUI_INSPECTOR_TOOLS || panel == XUI_INSPECTOR_LOGS;
        xui_win32_sync_slot(panels[i], ui, allowed ? view->inspector_slots[i] : XUI_INVALID_WIDGET, dpi);
    }
}

LRESULT xui_win32_chat_hit_test(HWND window, const xui_ui *ui, const codua_chat_view *view, LPARAM position)
{
    POINT point = {GET_X_LPARAM(position), GET_Y_LPARAM(position)};
    ScreenToClient(window, &point);
    RECT bounds = {0};
    GetClientRect(window, &bounds);
    const UINT dpi = GetDpiForWindow(window);
    const int edge = MulDiv(6, dpi, 96);
    if (!IsZoomed(window)) {
        const bool left = point.x < edge, right = point.x >= bounds.right - edge;
        if (point.y < edge) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
        if (point.y >= bounds.bottom - edge) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
        if (left || right) return left ? HTLEFT : HTRIGHT;
    }
    xui_rect title, sidebar, menu, workspace;
    if (dpi && xui_get_visible_bounds(ui, view->title_bar, &title) &&
        xui_get_bounds(ui, view->control_slots[CODUA_CLASSIC_SIDEBAR], &sidebar) &&
        xui_get_bounds(ui, view->control_slots[CODUA_CLASSIC_MENU], &menu)) {
        const float scale = dpi / 96.0f;
        const float x = point.x / scale, y = point.y / scale;
        if (xui_get_visible_bounds(ui, view->workspace, &workspace) &&
            x >= workspace.x && x < workspace.x + workspace.width &&
            y >= workspace.y && y < workspace.y + workspace.height) return HTCLIENT;
        if (y >= title.y && y < title.y + title.height && x >= sidebar.x + sidebar.width && x < menu.x)
            return HTCAPTION;
    }
    return HTCLIENT;
}

bool xui_win32_chat_splitter_message(HWND window, xui_ui *ui, codua_chat_view *view,
    UINT message, WPARAM wparam, LPARAM position, bool *layout_changed)
{
    *layout_changed = false;
    xui_splitter *drag = &view->history_splitter;
    if (drag->dragging) {
        if (message == WM_MOUSEMOVE) {
            const float scale = GetDpiForWindow(window) / 96.0f;
            if (scale) *layout_changed = codua_chat_drag_history(view, ui,
                (xui_point){GET_X_LPARAM(position) / scale, GET_Y_LPARAM(position) / scale});
            return true;
        }
        if (message == WM_LBUTTONUP || message == WM_CANCELMODE || message == WM_CAPTURECHANGED ||
            message == WM_KILLFOCUS || (message == WM_ACTIVATE && LOWORD(wparam) == WA_INACTIVE)) {
            xui_splitter_cancel(drag);
            if (message != WM_CAPTURECHANGED && GetCapture() == window) ReleaseCapture();
            return message == WM_LBUTTONUP || message == WM_CAPTURECHANGED;
        }
    }
    if (message != WM_SETCURSOR && message != WM_LBUTTONDOWN && message != WM_LBUTTONDBLCLK) return false;
    POINT point = {GET_X_LPARAM(position), GET_Y_LPARAM(position)};
    if (message == WM_SETCURSOR) {
        if (LOWORD(position) != HTCLIENT || !GetCursorPos(&point)) return false;
        ScreenToClient(window, &point);
    }
    const float scale = GetDpiForWindow(window) / 96.0f;
    if (!scale) return false;
    const xui_point logical = {point.x / scale, point.y / scale};
    if (!drag->dragging) {
        xui_rect bounds;
        if (!codua_chat_history_splitter(view, ui, &bounds)) return false;
        if (message == WM_SETCURSOR) {
            if (!xui_splitter_hit(bounds, logical)) return false;
        } else {
            if (!xui_splitter_begin(drag, bounds, logical)) return false;
            SetCapture(window);
            if (GetCapture() != window) xui_splitter_cancel(drag);
        }
    }
    SetCursor(LoadCursorW(NULL, MAKEINTRESOURCEW(32644)));
    return true;
}

static bool is_send_icon(HWND button)
{
    wchar_t text[3];
    return GetWindowTextW(button, text, 3) == 1 && text[0] == L'⬆';
}

static void paint_button_text(HDC dc, HWND control, RECT bounds, xui_color ink, UINT alignment)
{
    wchar_t *text = xui_win32_read_control_text(control);
    if (!text) return;
    xui_win32_paint_control_text(dc, control, bounds, text, (int)wcslen(text), ink, alignment);
    free(text);
}

static bool paint_classic_button(const xui_win32_chat_controls *controls, const DRAWITEMSTRUCT *item)
{
    const HWND button = item->hwndItem;
    const codua_chat_palette colors = controls->colors;
    if (button == controls->items[CODUA_CLASSIC_CLOSE]) {
        xui_win32_paint_close_button(item, (xui_win32_close_button_style){colors.title, colors.theme.tree.selected, colors.heading, colors.disabled});
        return true;
    }
    const bool pressed = (item->itemState & ODS_SELECTED) != 0;
    const bool focused = (item->itemState & ODS_FOCUS) != 0;
    const bool enabled = (item->itemState & ODS_DISABLED) == 0;
    const bool sidebar_icon = button == controls->items[CODUA_CLASSIC_SIDEBAR];
    const bool menu_icon = button == controls->items[CODUA_CLASSIC_MENU];
    const bool active_tab = button == controls->items[CODUA_CLASSIC_TAB];
    const bool actions_button = button == controls->items[CODUA_ACTIONS];
    const bool capsule = active_tab || button == controls->items[CODUA_SEND] ||
        button == controls->items[CODUA_START_PROJECT] || button == controls->items[CODUA_START_FEATURE] ||
        button == controls->items[CODUA_START_DEBUG];
    const bool in_title = sidebar_icon || menu_icon ||
        button == controls->items[CODUA_CLASSIC_MINIMIZE] || button == controls->items[CODUA_CLASSIC_MAXIMIZE];
    const bool inspector_button = button == controls->action || button == controls->close;
    const bool in_sidebar = button == controls->items[CODUA_CLASSIC_COLLAPSE] || inspector_button;
    if (!capsule && !in_title && !in_sidebar && !actions_button && button != controls->items[CODUA_CLASSIC_ATTACH]) return false;

    const bool icon_button = in_title || actions_button;
    const xui_color base = in_title ? colors.title : in_sidebar ? colors.sidebar :
        actions_button ? colors.background : colors.field;
    if (icon_button) {
        xui_win32_paint_icon_button(item, (xui_win32_icon_button_style){base, colors.theme.tree.selected, colors.theme.tree.indicator});
    } else {
        const xui_color fill = pressed && !capsule ? colors.theme.tree.selected : base;
        xui_win32_paint_rect(item->hDC, item->rcItem, fill, fill);
    }
    RECT text = item->rcItem;
    const UINT dpi = GetDpiForWindow(button);
    if (capsule) {
        const xui_color surface = button == controls->items[CODUA_SEND] && enabled ? colors.send :
            pressed ? colors.theme.tree.selected : colors.theme.tree.hover;
        xui_win32_paint_rounded_rect(item->hDC, text, MulDiv(18, dpi, 96), surface,
            active_tab && focused ? colors.theme.tree.indicator : surface);
    }
    if (active_tab) {
        RECT line = item->rcItem;
        line.left += MulDiv(6, dpi, 96);
        line.right -= MulDiv(6, dpi, 96);
        line.top = line.bottom - MulDiv(2, dpi, 96);
        xui_win32_paint_rect(item->hDC, line, colors.heading, colors.heading);
        text.left += MulDiv(18, dpi, 96);
    }
    const xui_color ink = button == controls->items[CODUA_SEND] && enabled ? colors.send_text : colors.heading;
    if (sidebar_icon || menu_icon || actions_button) {
        const POINT center = {(text.left + text.right) / 2, (text.top + text.bottom) / 2};
        const int width = MulDiv(sidebar_icon ? 16 : actions_button ? 2 : 3, dpi, 96);
        const int height = MulDiv(sidebar_icon || actions_button ? 2 : 3, dpi, 96);
        const int step = MulDiv(actions_button ? 5 : 6, dpi, 96);
        xui_win32_paint_three_marks(item->hDC, center, width, height, step, enabled ? ink : colors.disabled);
    } else if (button == controls->items[CODUA_SEND] && is_send_icon(button)) {
        const POINT center = {(text.left + text.right) / 2, (text.top + text.bottom) / 2};
        xui_win32_paint_chevron(item->hDC, center, MulDiv(5, dpi, 96), true,
            enabled ? ink : colors.disabled);
    } else {
        paint_button_text(item->hDC, button, text, enabled ? ink : colors.disabled,
            active_tab ? DT_LEFT : DT_CENTER);
    }
    if (focused && !active_tab && !icon_button) DrawFocusRect(item->hDC, &item->rcItem);
    return true;
}

bool xui_win32_chat_controls_paint(const xui_win32_chat_controls *controls, const DRAWITEMSTRUCT *item)
{
    if (item->CtlType != ODT_BUTTON) return false;
    const codua_chat_palette colors = controls->colors;
    const bool enabled = IsWindowEnabled(item->hwndItem) && !(item->itemState & ODS_DISABLED);
    const bool focused = (item->itemState & ODS_FOCUS) != 0;
    RECT label_bounds = item->rcItem;
    const int saved = SaveDC(item->hDC);
    if (paint_classic_button(controls, item)) {
        if (saved) RestoreDC(item->hDC, saved);
        return true;
    }

    const bool primary = item->hwndItem == controls->items[CODUA_SEND] || item->hwndItem == controls->items[CODUA_RENAME_SAVE];
    const bool pressed = (item->itemState & ODS_SELECTED) != 0;
    const bool starter = item->hwndItem == controls->items[CODUA_START_PROJECT] ||
        item->hwndItem == controls->items[CODUA_START_FEATURE] || item->hwndItem == controls->items[CODUA_START_DEBUG];
    const xui_color fill = !enabled ? colors.sidebar :
        primary ? (pressed ? colors.theme.button.pressed : colors.theme.button.normal) :
        pressed ? colors.theme.tree.selected : starter ? colors.theme.tree.hover : colors.field;
    xui_win32_paint_rect(item->hDC, item->rcItem, fill,
        focused ? colors.theme.tree.indicator : primary && enabled ? fill : colors.outline);
    InflateRect(&label_bounds, -4, 0);
    paint_button_text(item->hDC, item->hwndItem, label_bounds,
        enabled ? (primary ? colors.theme.button.text : colors.theme.tree.text) : colors.disabled, DT_CENTER);
    if (saved) RestoreDC(item->hDC, saved);
    return true;
}
