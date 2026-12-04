#include "xui.h"
#ifdef _WIN32
#include "win32.h"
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
    if (!xui_window_attach_splitter(window, divider, sidebar, content, &split, 130) ||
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
