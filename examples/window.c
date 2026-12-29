#include "xui.h"
#include "image.h"
#ifdef _WIN32
#include "win32.h"
#include <shlobj.h>
#endif

#include <stdio.h>
#include <string.h>

static const char layout[] =
    "{\"type\":\"panel\",\"id\":\"root\",\"left\":0,\"top\":0,\"right\":0,\"bottom\":0,\"children\":["
    "{\"type\":\"panel\",\"id\":\"sidebar\",\"children\":["
    "{\"type\":\"label\",\"id\":\"caption\",\"theme\":\"heading\",\"left\":12,\"top\":12,\"right\":12,\"height\":30,\"text\":\"Native xui\"}]},"
    "{\"type\":\"panel\",\"id\":\"divider\",\"color\":\"#344054\"},"
    "{\"type\":\"panel\",\"id\":\"content\",\"children\":["
    "{\"type\":\"edit\",\"id\":\"edit\",\"theme\":\"field\",\"left\":12,\"right\":12,\"top\":12,\"height\":32,\"text\":\"Edit this text\"},"
    "{\"type\":\"select\",\"id\":\"choice\",\"left\":12,\"right\":12,\"top\":52,\"height\":32},"
    "{\"type\":\"button\",\"id\":\"apply\",\"theme\":\"action\",\"left\":12,\"top\":96,\"width\":100,\"height\":32,\"text\":\"Apply\",\"on_click\":\"apply\"},"
    "{\"type\":\"label\",\"id\":\"status\",\"left\":12,\"top\":140,\"right\":12,\"height\":32}]}]}";

static const char invalid_layout[] =
    "{\"type\":\"panel\",\"id\":\"root\",\"children\":["
    "{\"type\":\"panel\",\"id\":\"a\",\"splitter\":{\"axis\":\"x\",\"first\":\"left\",\"second\":\"right\","
    "\"size\":8,\"position\":130}},"
    "{\"type\":\"panel\",\"id\":\"b\",\"splitter\":{\"axis\":\"x\",\"first\":\"left\",\"second\":\"right\","
    "\"size\":8,\"position\":130}},"
    "{\"type\":\"panel\",\"id\":\"left\"},{\"type\":\"panel\",\"id\":\"right\"},"
    "{\"type\":\"edit\",\"id\":\"edit\",\"placeholder\":\"Draft\"}]}";

static bool apply_text(xui_window *window, xui_widget_id edit, xui_widget_id status)
{
    char *text = xui_window_get_edit_text(window, edit);
    if (!text) return false;
    const bool updated = xui_window_set_text(window, status, text);
    xui_window_free_text(text);
    return updated;
}

#ifdef _WIN32
static bool send_test_files(HWND host, POINT point)
{
    const wchar_t files[] = L"C:\\fixture\\\u6d4b\u8bd5.txt\0C:\\fixture\\next.txt\0";
    HGLOBAL memory = GlobalAlloc(GHND, sizeof(DROPFILES) + sizeof(files));
    if (!memory) return false;
    DROPFILES *drop = GlobalLock(memory);
    if (!drop) { GlobalFree(memory); return false; }
    *drop = (DROPFILES){.pFiles = sizeof(*drop), .pt = point, .fWide = TRUE};
    memcpy(drop + 1, files, sizeof(files));
    GlobalUnlock(memory);
    SendMessageW(host, WM_DROPFILES, (WPARAM)memory, 0);
    return true;
}

static bool check_file_drop(xui_window *window, xui_widget_id edit, xui_widget_id target)
{
    const HWND host = GetParent(xui_window_win32_edit(window, edit));
    RECT client;
    if (!host || !GetClientRect(host, &client) || !xui_window_set_file_drop_target(window, target)) return false;
    const POINT inside = {client.right * 3 / 4, client.bottom / 2};
    xui_window_event event;
    return send_test_files(host, (POINT){0, inside.y}) && !xui_window_poll_event(window, &event) &&
        send_test_files(host, inside) &&
        xui_window_poll_event(window, &event) && event.kind == XUI_WINDOW_FILE_DRAG_ENTER &&
        xui_window_poll_event(window, &event) && event.kind == XUI_WINDOW_FILE_DROP &&
        strcmp(event.data.text, "C:\\fixture\\\xe6\xb5\x8b\xe8\xaf\x95.txt") == 0 &&
        xui_window_poll_event(window, &event) && event.kind == XUI_WINDOW_FILE_DROP &&
        strcmp(event.data.text, "C:\\fixture\\next.txt") == 0 &&
        xui_window_poll_event(window, &event) && event.kind == XUI_WINDOW_FILE_DRAG_LEAVE &&
        !xui_window_poll_event(window, &event) &&
        xui_window_set_file_drop_target(window, XUI_INVALID_WIDGET) &&
        send_test_files(host, inside) && !xui_window_poll_event(window, &event);
}
#endif

#ifdef _WIN32
static COLORREF combo_background(HWND combo, HDC screen)
{
    RECT rect;
    if (!GetClientRect(combo, &rect)) return CLR_INVALID;
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, rect.right, rect.bottom);
    HGDIOBJ old = SelectObject(dc, bitmap);
    SendMessageW(combo, WM_PRINTCLIENT, (WPARAM)dc, PRF_CLIENT);
    COLORREF color = GetPixel(dc, rect.right / 2, rect.bottom / 2);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return color;
}
#endif

static bool check_controls(xui_window *window)
{
    const char json[] =
        "{\"type\":\"panel\",\"id\":\"box\",\"width\":300,\"height\":200,\"color\":\"#fafafa\",\"children\":["
        "{\"type\":\"checkbox\",\"id\":\"check\",\"size\":12,\"width\":90,\"height\":24},"
        "{\"type\":\"edit\",\"id\":\"field\",\"borderless\":true,\"top\":25,\"width\":160,\"height\":25},"
        "{\"type\":\"select\",\"id\":\"combo\",\"top\":110,\"width\":160,\"height\":28,\"items\":[\"x\"]},"
        "{\"type\":\"tree\",\"id\":\"rows\",\"top\":60,\"width\":180,\"height\":40,"
        "\"row_height\":20,\"size\":12,\"overflow\":\"ellipsis\"},"
        "{\"type\":\"button\",\"id\":\"more\",\"width\":20,\"height\":16}]}";
    char error[192];
    if (!xui_window_load_layout(window, json, sizeof(json)-1, error, sizeof(error))) return false;
    const xui_widget_id check = xui_window_find(window, "check"), edit = xui_window_find(window, "field");
    const unsigned char rgba[] = {255, 0, 0, 255};
    xui_texture texture = xui_window_create_texture(window, rgba, sizeof(rgba), 1, 1, 4);
    if (!texture) return false;
    xui_window_destroy_texture(texture);
    if (!xui_window_set_edit_borderless(window, edit, false) ||
        !xui_window_set_edit_borderless(window, edit, true) ||
        xui_window_set_edit_borderless(window, check, true)) return false;
    const xui_widget_id rows = xui_window_find(window, "rows"), more = xui_window_find(window, "more");
    const char *lines[] = {"one", "two", "three", "four", "five"};
    const char *node, *label;
    const char *invalid[] = {"bad\nline"};
    xui_rect rect;
    float position, limit;
    if (!xui_window_native_handle(window) || !xui_window_native_control(window, check) ||
        xui_window_native_control(window, rows) || xui_window_set_size_limits(window, 200, 100, 10, 0) ||
        !xui_window_set_size_limits(window, 120, 90, 0, 0) || !xui_window_set_font(window, edit, NULL, 13) ||
        !xui_window_attach_tree_action(window, rows, more, 2) || xui_window_bounds(window, more, &rect) ||
        !xui_window_set_lines(window, rows, lines, 3, XUI_WINDOW_SCROLL_END) ||
        xui_window_append_lines(window, rows, invalid, 1, 2, XUI_WINDOW_SCROLL_END) ||
        !xui_window_get_scroll(window, rows, &position, &limit) || position != 20 || limit != 20 ||
        !xui_window_set_tree_selection(window, rows, "2") || !xui_window_bounds(window, more, &rect) ||
        rect.y != 82 || !xui_window_set_scroll(window, rows, 0) || xui_window_bounds(window, more, &rect) ||
        !xui_window_append_lines(window, rows, lines+3, 1, 4, XUI_WINDOW_SCROLL_FOLLOW) ||
        !xui_window_get_scroll(window, rows, &position, &limit) || position != 0 || limit != 40 ||
        !xui_window_set_scroll(window, rows, limit) ||
        !xui_window_append_lines(window, rows, lines+4, 1, 4, XUI_WINDOW_SCROLL_FOLLOW) ||
        !xui_window_get_scroll(window, rows, &position, &limit) || position != 40 ||
        !xui_window_tree_node_bounds(window, rows, "3", &rect) || rect.y != 80 ||
        !xui_window_set_tree_selection(window, rows, "0") ||
        !xui_window_get_tree_selection(window, rows, &node, &label) || !label || strcmp(label, "two") ||
        !xui_window_append_lines(window, rows, lines, 5, 2, XUI_WINDOW_SCROLL_PRESERVE) ||
        !xui_window_set_tree_selection(window, rows, "0") ||
        !xui_window_get_tree_selection(window, rows, &node, &label) || !label || strcmp(label, "four")) return false;
#ifdef _WIN32
    HWND hwnd = xui_window_native_handle(window);
    HWND field = xui_window_native_control(window, edit), box = xui_window_native_control(window, check);
    HFONT font = (HFONT)SendMessageW(field, WM_GETFONT, 0, 0);
    xui_theme theme;
    if (!font || !xui_window_get_theme(window, &theme)) return false;
    theme.tree.background = (xui_color){233, 230, 225, 255};
    theme.tree.text = (xui_color){20, 21, 22, 255};
    if (!xui_window_set_theme(window, &theme) || !xui_window_set_visible(window, more, true) ||
        (HFONT)SendMessageW(field, WM_GETFONT, 0, 0) != font) return false;
    HDC dc = GetDC(hwnd);
    SendMessageW(hwnd, WM_CTLCOLORSTATIC, (WPARAM)dc, (LPARAM)box);
    bool ok = GetBkColor(dc) == RGB(250,250,250) && GetTextColor(dc) == RGB(20,21,22);
    SendMessageW(hwnd, WM_CTLCOLOREDIT, (WPARAM)dc, (LPARAM)field);
    ok = ok && GetBkColor(dc) == RGB(233,230,225);
    HWND combo = xui_window_native_control(window, xui_window_find(window, "combo"));
    ok = ok && combo_background(combo, dc) == RGB(233,230,225);
    const xui_color clear = {0}, paper = {236,241,248,255};
    theme.tree.background = clear;
    ok = ok && xui_window_set_theme(window, &theme) && xui_window_set_color(window, XUI_ROOT, paper);
    SendMessageW(hwnd, WM_CTLCOLOREDIT, (WPARAM)dc, (LPARAM)field);
    ok = ok && GetBkColor(dc) == RGB(236,241,248) && combo_background(combo, dc) == RGB(236,241,248);
    ok = ok && xui_window_set_popup_colors(window, theme.tree.text, paper) &&
        combo_background(combo, dc) == RGB(20,21,22) &&
        xui_window_set_popup_colors(window, clear, clear) && combo_background(combo, dc) == RGB(236,241,248);
    theme.tree.background = paper;
    ok = ok && xui_window_set_edit_colors(window, edit, theme.tree.text, theme.tree.background) &&
        xui_window_set_checkbox_colors(window, check, theme.tree.text, theme.tree.background) &&
        xui_window_set_theme(window, NULL);
    SendMessageW(hwnd, WM_CTLCOLOREDIT, (WPARAM)dc, (LPARAM)field);
    ok = ok && GetBkColor(dc) == RGB(20,21,22);
    SendMessageW(hwnd, WM_CTLCOLORSTATIC, (WPARAM)dc, (LPARAM)box);
    ok = ok && GetBkColor(dc) == RGB(20,21,22);
    ReleaseDC(hwnd, dc);
    if (!ok) return false;
#endif
    return xui_window_step(window, 0, error, sizeof(error));
}

int main(int argc, char **argv)
{
#ifdef _WIN32
    xui_win32_enable_thread_message_pump();
#endif
    const bool self_test = argc == 2 && strcmp(argv[1], "--self-test") == 0;
    char error[192] = {0};
    int result = 1;
    xui_window *window = xui_window_open(480, 240, "xui C window");
    if (!window) goto done;
    if (self_test) {
        if (xui_window_load_layout(window, invalid_layout, sizeof(invalid_layout) - 1, error, sizeof(error)) ||
            !strstr(error, "splitter 'b'") || xui_window_find(window, "a") != XUI_INVALID_WIDGET) goto done;
        error[0] = '\0';
    }
    if (!xui_window_load_layout(window, layout, sizeof(layout) - 1, error, sizeof(error))) goto done;
    const xui_layout_style styles[] = {
        {.name = "heading", .kind = XUI_STYLE_COLOR, .value = {.color = {255, 255, 255, 255}}},
        {.name = "field", .kind = XUI_STYLE_EDIT, .value = {.edit = {{26, 36, 50, 255}, {255, 255, 255, 255}}}},
        {.name = "action", .kind = XUI_STYLE_BUTTON, .value = {.button = xui_default_button_style()}},
    };
    if (self_test && (xui_window_apply_layout_styles(window, styles, 2, error, sizeof(error)) ||
        !strstr(error, "action"))) goto done;
    error[0] = '\0';
    if (!xui_window_apply_layout_styles(window, styles, 3, error, sizeof(error))) goto done;
    const xui_widget_id edit = xui_window_find_slot(window, "edit");
    const xui_widget_id choice = xui_window_find(window, "choice");
    const xui_widget_id status = xui_window_find(window, "status");
    const xui_widget_id divider = xui_window_find(window, "divider");
    const xui_widget_id sidebar = xui_window_find(window, "sidebar");
    const xui_widget_id content = xui_window_find(window, "content");
    const xui_window_splitter split = {XUI_SPLIT_X, 8, 95, 220};
    const char *items[] = {"Personal", "Work"};
    if ((self_test && !xui_window_set_font(window, choice, NULL, 12)) ||
        !xui_window_attach_splitter(window, divider, sidebar, content, &split, 130) ||
        !xui_window_set_items(window, choice, items, 2, 1) ||
        !xui_window_set_shortcut(window, XUI_KEY_ENTER, xui_window_primary_modifier(), "apply", edit) ||
        !xui_window_focus(window, edit)) goto done;

    if (self_test) {
        xui_window_event event;
        xui_rect bounds;
        float width, height;
        int value;
        if (!xui_window_bounds(window, sidebar, &bounds) || bounds.width != 130 ||
            !xui_window_set_splitter_position(window, divider, 160) ||
            !xui_window_bounds(window, sidebar, &bounds) || bounds.width != 160 ||
            !xui_window_set_splitter_collapsed(window, divider, true) ||
            !xui_window_size(window, &width, &height) ||
            !xui_window_bounds(window, content, &bounds) || bounds.x != 0 || bounds.width != width ||
            !xui_window_set_splitter_collapsed(window, divider, false) ||
            !xui_window_bounds(window, sidebar, &bounds) || bounds.width != 160 ||
            !xui_window_get_value(window, choice, &value) || value != 1 ||
            !xui_window_set_value(window, choice, 2) || !xui_window_get_value(window, choice, &value) || value != 2 ||
            !xui_window_set_edit_text(window, edit, "draft") || !xui_window_set_edit_selection(window, edit, 0, 5) ||
            !xui_window_replace_selection(window, edit, "C API") || !apply_text(window, edit, status) ||
            strcmp(xui_window_get_text(window, status), "C API") != 0 ||
            !xui_window_step(window, 0, error, sizeof(error)) || xui_window_poll_event(window, &event)) goto done;
#ifdef _WIN32
        if (!check_file_drop(window, edit, content)) goto done;
#endif
        xui_window_destroy(window);
        window = xui_window_open(360, 240, "xui control tests");
        if (!window || !check_controls(window)) goto done;
        puts("PASS standalone xui C window");
    } else {
        while (!xui_window_closed(window)) {
            if (!xui_window_step(window, 16, error, sizeof(error))) goto done;
            xui_window_event event;
            while (xui_window_poll_event(window, &event)) {
                if ((event.kind == XUI_WINDOW_WIDGET || event.kind == XUI_WINDOW_SHORTCUT) &&
                    event.data.name && strcmp(event.data.name, "apply") == 0 &&
                    !apply_text(window, edit, status)) goto done;
            }
        }
    }
    result = 0;
done:
    if (result) fprintf(stderr, "%s\n", *error ? error : "Could not run the xui C window");
    xui_window_destroy(window);
    return result;
}
