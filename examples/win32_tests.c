#include "win32_host.h"
#include "utils.h"

#include <windowsx.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

typedef void (*release_fn)(void *);
typedef struct test_resource {
    struct test_resource *next;
    void *value;
    release_fn release;
} test_resource;

typedef struct {
    xui_win32_demo_state *state;
    xui_chat_error *error;
    test_resource *resources;
    const wchar_t *fixture_directory, *fixture_file;
    wchar_t registry_key[96];
    bool failed;
} test_run;

#define VERIFY(condition, message) do { if (!record_check(tests, (condition), (message))) return false; } while (0)
#define RUN(test) do { if (!(test) || tests->failed) return false; } while (0)

static const xui_color background = {20, 27, 39, 255};

typedef enum {TEST_MENU_SETTINGS, TEST_MENU_THEME, TEST_MENU_ACTIONS, TEST_MENU_TRANSCRIPT} test_menu;

typedef struct {
    UINT width, height;
    float scale;
    const uint32_t *bgra;
} test_pixels;

static bool record_check(test_run *tests, bool condition, const char *message)
{
    if (!condition && !tests->failed) {
        tests->failed = true;
        if (tests->error) snprintf(tests->error->message, sizeof(tests->error->message), "%s", message);
    }
    return condition && !tests->failed;
}

static bool check(test_run *tests, HRESULT result, const char *operation)
{
    if (SUCCEEDED(result)) return true;
    char message[160];
    snprintf(message, sizeof(message), "%s failed (0x%08lX)", operation, (unsigned long)result);
    return record_check(tests, false, message);
}

static void *keep(test_run *tests, void *value, release_fn release)
{
    if (!value) return NULL;
    test_resource *entry = malloc(sizeof(*entry));
    if (!entry) {
        release(value);
        record_check(tests, false, "Could not retain a test resource");
        return NULL;
    }
    *entry = (test_resource){tests->resources, value, release};
    tests->resources = entry;
    return value;
}

static void track_workspace_fixture(test_run *tests, const wchar_t *directory, const wchar_t *file)
{
    tests->fixture_directory = directory;
    tests->fixture_file = file;
}

static bool finish_test(test_run *tests, bool passed)
{
    if (tests->fixture_file) DeleteFileW(tests->fixture_file);
    if (tests->fixture_directory) RemoveDirectoryW(tests->fixture_directory);
    if (*tests->registry_key) RegDeleteKeyW(HKEY_CURRENT_USER, tests->registry_key);
    while (tests->resources) {
        test_resource *entry = tests->resources;
        tests->resources = entry->next;
        entry->release(entry->value);
        free(entry);
    }
    return passed && !tests->failed;
}

static void free_layout(void *layout) { xui_destroy(layout); }

static xui_widget_id checked_widget(test_run *tests, xui_widget_id id)
{
    record_check(tests, id != XUI_INVALID_WIDGET, "xui widget operation failed");
    return id;
}

static uint32_t pixel_at(test_run *tests, test_pixels pixels, xui_point point)
{
    const UINT x = (UINT)(point.x * pixels.scale), y = (UINT)(point.y * pixels.scale);
    if (!record_check(tests, pixels.bgra && x < pixels.width && y < pixels.height, "Pixel sample is outside the target"))
        return 0;
    return pixels.bgra[(size_t)y * pixels.width + x] & 0x00ffffff;
}

static uint32_t rgb(xui_color color)
{
    return (color.r << 16) | (color.g << 8) | color.b;
}

static const char *utf8_text(test_run *tests, const wchar_t *wide)
{
    char *text = keep(tests, xui_utf16_to_utf8_alloc(wide, wcslen(wide)), free);
    return record_check(tests, text != NULL, "Could not encode UTF-16") ? text : "";
}

static const wchar_t *control_text(test_run *tests, HWND control)
{
    wchar_t *text = keep(tests, xui_win32_read_control_text(control), free);
    return record_check(tests, text != NULL, "Could not read control text") ? text : L"";
}

static void free_settings(void *data)
{
    xui_win32_settings_dispose(data);
    free(data);
}

static xui_win32_settings_reply settings_request(test_run *tests, const wchar_t *const *fields, size_t count)
{
    xui_win32_demo_state *demo = tests->state;
    xui_win32_settings_reply *reply = keep(tests, calloc(1, sizeof(*reply)), free_settings);
    if (!record_check(tests, reply != NULL, "Could not allocate a settings reply"))
        return (xui_win32_settings_reply){0};
    xui_win32_settings_request(demo->settings_port, demo->paths ? demo->paths->route : L"",
        demo->embedded ? demo->settings : NULL, demo->settings_context, fields, count, reply);
    return *reply;
}

#define SETTINGS(...) settings_request(tests, (const wchar_t *const[]){__VA_ARGS__}, \
    (sizeof((const wchar_t *const[]){__VA_ARGS__}) / sizeof(const wchar_t *)))

static bool settings_contains(xui_win32_settings_reply reply, const wchar_t *field)
{
    for (size_t i = 0; i < reply.count; ++i) if (wcscmp(reply.fields[i], field) == 0) return true;
    return false;
}

static bool settings_equal(xui_win32_settings_reply left, xui_win32_settings_reply right)
{
    if (left.count != right.count) return false;
    for (size_t i = 0; i < left.count; ++i) if (wcscmp(left.fields[i], right.fields[i])) return false;
    return true;
}

static xui_win32_form_field form_field(const wchar_t *label, const wchar_t *value, DWORD style, int height)
{
    return (xui_win32_form_field){.label = label, .value = value, .style = style, .height = height};
}

static xui_win32_form settings_dialog(const wchar_t *title, xui_win32_form_field *fields, size_t count)
{
    return (xui_win32_form){.title = title, .fields = fields, .field_count = count, .accept = L"保存", .cancel = L"取消"};
}

static bool paint_combo(DRAWITEMSTRUCT *row, HWND combo)
{
    row->hwndItem = combo;
    return SendMessageW(GetParent(combo), WM_DRAWITEM, row->CtlID, (LPARAM)row) == TRUE;
}

typedef struct {
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ previous;
} test_surface;

static void close_surface(test_surface *surface)
{
    if (surface->previous) SelectObject(surface->dc, surface->previous);
    if (surface->bitmap) DeleteObject(surface->bitmap);
    if (surface->dc) DeleteDC(surface->dc);
}

static bool open_surface(test_surface *surface, HWND owner, int width, int height)
{
    HDC screen = GetDC(owner);
    if (!screen) return false;
    surface->dc = CreateCompatibleDC(screen);
    surface->bitmap = CreateCompatibleBitmap(screen, width, height);
    ReleaseDC(owner, screen);
    if (surface->dc && surface->bitmap) {
        surface->previous = SelectObject(surface->dc, surface->bitmap);
        if (surface->previous) return true;
    }
    close_surface(surface);
    *surface = (test_surface){0};
    return false;
}

static bool window_visible(HWND window)
{
    return (GetWindowLongW(window, GWL_STYLE) & WS_VISIBLE) != 0;
}

static bool palette_stored(const wchar_t *key, codua_chat_theme theme, const xui_win32_palette *expected)
{
    const xui_win32_palette actual = xui_win32_load_palette(theme, key);
    return xui_win32_palette_equal(&actual, expected);
}

static LONG max_long(LONG a, LONG b) { return a > b ? a : b; }
static LONG min_long(LONG a, LONG b) { return a < b ? a : b; }

static bool has_folder_fill(HDC surface, RECT text, int width)
{
    for (LONG y = text.top; y < text.bottom; ++y) {
        for (LONG x = max_long(0, text.left - width); x < text.left; ++x) {
            if (GetPixel(surface, x, y) == RGB(244, 184, 72)) return true;
        }
    }
    return false;
}

static void mark_rect(void *context, xui_rect rect) { *(xui_rect *)context = rect; }

static void select_probe_node(void *context, const char *id, const char *label)
{
    (void)label;
    xui_win32_demo_set_selected_node(context, id);
}

static void count_probe_click(void *context)
{
    ++((xui_win32_demo_state *)context)->selections;
}

static bool record_probe_text(void *context, const xui_input_event *event)
{
    if (event->type != XUI_INPUT_TEXT) return false;
    char *output = context;
    const size_t length = strlen(event->data.text), used = strlen(output);
    if (length + used < 8) memcpy(output + used, event->data.text, length + 1);
    return true;
}

static bool edit_palette(test_run *tests, const wchar_t *key, UINT_PTR action);
static uint32_t capture_pixel(test_run *tests, xui_point point);
static const wchar_t *workspace_path(test_run *tests, const wchar_t *name);
static bool named_edit_has_frame(HWND edit, xui_win32_edit_frame frame);
enum { DEFAULT_DELETE_ANSWER = 3 };


static bool selected_node_is(test_run *tests, const char *id);
static HWND popup(test_run *tests);
static bool step(test_run *tests);
static bool run_self_test(test_run *tests);
static bool verify_native_combos(test_run *tests);
static bool verify_native_form(test_run *tests);
static bool verify_native_slot(test_run *tests);
static bool start_history_self_test(test_run *tests);
static bool cancel_pending(test_run *tests);
static bool dispatch_chat_shortcut(test_run *tests, const MSG* message);
static bool verify_frame_hit_test(test_run *tests);
static bool verify_history_splitter(test_run *tests);
static bool send_pointer(test_run *tests, UINT message, xui_point position);
static bool click(test_run *tests, xui_point position);
static bool sync_model_tab(test_run *tests);
static bool refresh_workspace(test_run *tests);
static bool activate_inspector_item(test_run *tests, HTREEITEM item, bool mouse);
static bool set_inspector(test_run *tests, xui_win32_inspector_page panel);
static bool update_controls_font(test_run *tests, UINT dpi);
static bool apply_chat_theme(test_run *tests, codua_chat_theme theme);
static bool check_edit_field(test_run *tests,  HWND edit, xui_color expected, xui_color ink);
static bool verify_chat_theme(test_run *tests, const codua_chat_palette colors);
static bool verify_personal_palette(test_run *tests);
static bool verify_classic_controls(test_run *tests);
static bool verify_model_list_outline(test_run *tests, HWND list, const RECT popup);
static bool verify_popup_outline(test_run *tests, HWND popup, const RECT bounds);
static bool verify_rounded_chat_menu(test_run *tests, test_menu menu);
static bool confirm_history_delete(test_run *tests);
static bool show_rename(test_run *tests, bool editing);
static bool chat_request(test_run *tests, codua_chat_action action, const char *value);
static bool verify_stream_preview(test_run *tests, const codua_chat_reply reply);
static bool verify_markdown_preview(test_run *tests, const codua_chat_reply reply);
static bool verify_transcript_copy(test_run *tests, const codua_chat_reply reply);
static bool test_editor_shortcut(test_run *tests, unsigned modifiers, WPARAM key, LPARAM flags);
static bool verify_workspace(test_run *tests);
static bool answer_history_delete_for_test(test_run *tests, bool accept);
static bool advance_test_tools(test_run *tests);
static bool verify_history_preview(test_run *tests, const codua_chat_reply reply);
static bool send_wheel(test_run *tests, xui_point position, int delta);
static bool run_tree_self_test(test_run *tests);
static bool run_capture_self_test(test_run *tests);
static bool run_input_self_test(test_run *tests);
static bool verify_swap_target_retry(test_run *tests);
static bool draw_frame(test_run *tests, bool present);
static test_pixels capture(test_run *tests);

static bool verify_form_edit_fill(HWND dialog, HWND edit)
{
    RECT bounds;
    test_surface surface = {0};
    if (!edit || !GetClientRect(edit, &bounds) || !open_surface(&surface, dialog, bounds.right, bounds.bottom))
        return false;
    const xui_win32_form_style style = xui_win32_settings_form_style(codua_chat_colors(CODUA_THEME_DARK));
    SendMessageW(edit, WM_PRINTCLIENT, (WPARAM)surface.dc, PRF_CLIENT);
    const COLORREF fill = GetPixel(surface.dc, bounds.right - 10, bounds.bottom / 2);
    close_surface(&surface);
    return fill == xui_win32_color(style.edit_frame.fill);
}

static bool verify_form_dropdown_colors(HWND dialog, HWND combo)
{
    RECT bounds;
    test_surface surface = {0};
    if (!GetClientRect(combo, &bounds) || !open_surface(&surface, dialog, bounds.right, bounds.bottom))
        return false;

    const xui_win32_form_style style = xui_win32_settings_form_style(codua_chat_colors(CODUA_THEME_DARK));
    SendMessageW(combo, WM_PRINTCLIENT, (WPARAM)surface.dc, PRF_CLIENT);
    const int x = bounds.right / 2, y = bounds.bottom / 2;
    const bool field_themed = GetPixel(surface.dc, x, y) == xui_win32_color(style.edit_frame.fill);

    SendMessageW(combo, CB_SHOWDROPDOWN, TRUE, 0);
    const bool opened = SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0) != 0;
    DRAWITEMSTRUCT row = {.CtlType = ODT_COMBOBOX, .CtlID = 102, .itemID = 1, .itemAction = ODA_DRAWENTIRE,
        .hwndItem = combo, .hDC = surface.dc, .rcItem = bounds};
    SendMessageW(dialog, WM_DRAWITEM, row.CtlID, (LPARAM)&row);
    const bool row_themed = GetPixel(surface.dc, x, y) == xui_win32_color(style.edit_frame.fill);
    row.itemState = ODS_SELECTED;
    SendMessageW(dialog, WM_DRAWITEM, row.CtlID, (LPARAM)&row);
    const bool selection_themed = GetPixel(surface.dc, x, y) == xui_win32_color(style.button_pressed);
    SendMessageW(combo, CB_SHOWDROPDOWN, FALSE, 0);
    close_surface(&surface);
    return field_themed && opened && row_themed && selection_themed;
}

static void CALLBACK answer_native_form(HWND owner, UINT message, UINT_PTR id, DWORD time)
{
    (void)message;
    (void)time;
    const HWND dialog = GetLastActivePopup(owner);
    if (dialog == owner) return;
    KillTimer(owner, id);
    const HWND edit = xui_win32_edit_find(dialog, L"Editable");
    const HWND read_only = xui_win32_edit_find(dialog, L"Read-only");
    const HWND combo = GetDlgItem(dialog, 102);
    wchar_t value[32] = {0};
    if (read_only) GetWindowTextW(read_only, value, (int)(COUNT(value)));
    const bool valid = edit && SendMessageW(edit, EM_GETLIMITTEXT, 0, 0) == 40 &&
        verify_form_edit_fill(dialog, edit) && verify_form_edit_fill(dialog, read_only) &&
        (GetWindowLongW(edit, GWL_STYLE) & ES_PASSWORD) &&
        wcscmp(value, L"第一行\r\n第二行") == 0 && SetWindowTextW(edit, L"更新") &&
        combo && SendMessageW(combo, CB_GETCURSEL, 0, 0) == 1 &&
        verify_form_dropdown_colors(dialog, combo) &&
        SendMessageW(combo, CB_SETCURSEL, 0, 0) == 0;
    SendMessageW(dialog, WM_COMMAND, valid ? IDOK : IDCANCEL, 0);
}

static void CALLBACK answer_palette(HWND owner, UINT message, UINT_PTR id, DWORD time)
{
    (void)message;
    (void)time;
    const HWND dialog = GetLastActivePopup(owner);
    if (dialog == owner || !GetDlgItem(dialog, 100)) return;
    KillTimer(owner, id);
    const xui_win32_demo_state *state = xui_win32_host_context(owner);
    const HWND edit = xui_win32_edit_find(dialog, xui_win32_palette_label(0));
    if (edit != GetDlgItem(dialog, 100) ||
            !named_edit_has_frame(edit, xui_win32_chat_sidebar_frame(&state->controls.colors))) {
        SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
        return;
    }
    wchar_t initial[16] = {0}, sidebar[16] = {0};
    GetDlgItemTextW(dialog, 100, initial, (int)(COUNT(initial)));
    GetDlgItemTextW(dialog, 101, sidebar, (int)(COUNT(sidebar)));
    if (wcscmp(initial, id == 12 ? L"#214365" : L"#FDFDFD") != 0 ||
            wcscmp(sidebar, L"#F8F6F6") != 0) {
        SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
        return;
    }
    if (id == 12) {
        SendMessageW(dialog, WM_COMMAND, IDRETRY, 0);
        wchar_t restored[16] = {0};
        GetDlgItemTextW(dialog, 100, restored, (int)(COUNT(restored)));
        if (wcscmp(restored, L"#FDFDFD") != 0) {
            SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
            return;
        }
    } else {
        SetDlgItemTextW(dialog, 100, L"#214365");
        SetDlgItemTextW(dialog, 102, L"#123456");
        SetDlgItemTextW(dialog, 105, L"#E8EEFF");
    }
    const xui_color background = id == 12 ? codua_chat_colors(state->controls.theme)->background :
        (xui_color){0x21, 0x43, 0x65, 255};
    const bool previewed = xui_win32_color(state->controls.colors.background) == xui_win32_color(background);
    SendMessageW(dialog, WM_COMMAND, previewed && id != 10 ? IDOK : IDCANCEL, 0);
}

static void CALLBACK answer_delete(HWND owner, UINT message, UINT_PTR id, DWORD time)
{
    (void)message;
    (void)time;
    const HWND dialog = GetLastActivePopup(owner);
    if (dialog == owner) return;
    const WORD default_button = LOWORD(SendMessageW(dialog, DM_GETDEFID, 0, 0));
    const bool cancel = id == DEFAULT_DELETE_ANSWER && default_button == IDCANCEL &&
        GetFocus() == GetDlgItem(dialog, IDCANCEL);
    SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(cancel ? IDCANCEL : IDOK, BN_CLICKED), 0);
}

static bool selected_node_is(test_run *tests, const char *id)
{
    xui_win32_demo_state *demo = tests->state;
    return demo->selected_node && strcmp(demo->selected_node, id) == 0;
}

static HWND popup(test_run *tests)
{
    COMBOBOXINFO models = {0};
    models.cbSize = sizeof(models);
    const HWND combo = tests->state->controls.items[CODUA_MODELS];
    return combo && GetComboBoxInfo(combo, &models) ? models.hwndList : NULL;
}

static bool step(test_run *tests)
{
    xui_chat_error error = {0};
    VERIFY(xui_win32_host_step(&tests->state->host, popup(tests), &error), error.message);
    return true;
}

static bool run_self_test(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    const xui_button_style button_style = xui_default_button_style();
    const wchar_t lines[] = L"中文\n\n第二行\r\n最后一行\r";
    size_t normalized_length;
    const wchar_t *normalized = keep(tests, xui_win32_copy_crlf(lines, COUNT(lines) - 1, &normalized_length), free);
    VERIFY(normalized && wcslen(L"中文\r\n\r\n第二行\r\n最后一行\r") == normalized_length && wcscmp(normalized, L"中文\r\n\r\n第二行\r\n最后一行\r") == 0,
        "Native text must preserve Unicode and existing CRLF while expanding bare LF");
    VERIFY(xui_win32_pick_path(demo->host.window, NULL, NULL, false, NULL) == E_POINTER &&
        !xui_win32_write_clipboard(demo->host.window, NULL), "Native services must reject missing arguments");
    VERIFY(xui_win32_copy_tree_selection(demo->host.window, demo->ui, XUI_ROOT) == S_FALSE &&
        xui_win32_copy_tree_selection(NULL, demo->ui, XUI_ROOT) == E_INVALIDARG,
        "Tree copy must handle an empty selection and reject a missing owner");
    const xui_point button = {48, 136};
    const xui_point outside = {16, 12};
    const xui_widget_id clip = checked_widget(tests, xui_add_panel(demo->ui, XUI_ROOT, (xui_rect){30, 218, 24, 24}, (xui_color){24, 64, 31, 255}));
    checked_widget(tests, xui_add_panel(demo->ui, clip, (xui_rect){16, 0, 30, 24}, (xui_color){178, 52, 48, 255}));

    test_pixels before = capture(tests);
    VERIFY(pixel_at(tests, before, outside) == rgb(background), "Background pixel mismatch");
    VERIFY(pixel_at(tests, before, button) == rgb(button_style.normal), "Button was not rendered");
    VERIFY(pixel_at(tests, before, (xui_point){50, 222}) == 0xB23430 && pixel_at(tests, before, (xui_point){58, 222}) == rgb(background),
        "Child painting escaped its parent clip");
    unsigned text_pixels = 0;
    for (int y = 43; y < 68; ++y) {
        // Sample past the Latin prefix so it cannot satisfy the heading check.
        for (int x = 94; x < 225; ++x) {
            const uint32_t color = pixel_at(tests, before, (xui_point){(float)(x), (float)(y)});
            text_pixels += (color & 0x00FF0000) >= 0x00900000;
        }
    }
    VERIFY(text_pixels > 100, "UTF-8 heading did not produce visible glyphs");

    RUN(send_pointer(tests, WM_MOUSEMOVE, button));
    VERIFY(capture_pixel(tests, button) == rgb(button_style.hover), "Hover color mismatch");
    RUN(send_pointer(tests, WM_LBUTTONDOWN, button));
    VERIFY(capture_pixel(tests, button) == rgb(button_style.pressed), "Pressed color mismatch");
    RUN(send_pointer(tests, WM_MOUSEMOVE, outside));
    VERIFY(capture_pixel(tests, button) == rgb(button_style.normal), "Dragging outside left the button pressed");
    RUN(send_pointer(tests, WM_LBUTTONUP, outside));
    VERIFY(demo->clicks == 0, "Releasing outside triggered the button");
    RUN(send_pointer(tests, WM_LBUTTONDOWN, button));
    RUN(send_pointer(tests, WM_LBUTTONUP, button));
    VERIFY(demo->clicks == 1, "Button click was not dispatched");

    const test_pixels updated = capture(tests);
    bool counter_changed = false;
    for (int y = 84; y < 111 && !counter_changed; ++y) {
        for (int x = 44; x < 170 && !counter_changed; ++x) {
            const xui_point sample = {(float)(x), (float)(y)};
            counter_changed = pixel_at(tests, before, sample) != pixel_at(tests, updated, sample);
        }
    }
    VERIFY(counter_changed, "The updated counter did not reach the render target");

    RECT size = {0};
    GetWindowRect(demo->host.window, &size);
    VERIFY(SetWindowPos(demo->host.window, NULL, 0, 0, size.right - size.left + 48, size.bottom - size.top,
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE), "Resize test window");
    const test_pixels resized = capture(tests);
    VERIFY(resized.width == before.width + 48 && pixel_at(tests, resized, button) == rgb(button_style.hover),
        "Drawing did not survive swap chain resize");
    RUN(check(tests, xui_win32_host_present(&demo->host, 0), "Present resized swap chain"));
    RUN(verify_swap_target_retry(tests));
    RUN(run_tree_self_test(tests));
    RUN(run_input_self_test(tests));
    RUN(run_capture_self_test(tests));
    RUN(verify_native_slot(tests));
    RUN(verify_native_form(tests));
    RUN(verify_native_combos(tests));
    return true;
}

static bool verify_native_combos(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    bool ok = false;
    test_surface surface = {0};
    xui_win32_combo_style light = xui_win32_chat_model_style(codua_chat_colors(CODUA_THEME_LIGHT));
    const xui_win32_combo_style dark = xui_win32_chat_model_style(codua_chat_colors(CODUA_THEME_DARK));
    const HWND parent = demo->host.window;
    const HINSTANCE instance = GetModuleHandleW(NULL);
    const RECT bounds = {10, 10, 130, 110};
    HWND first = xui_win32_combo_create(parent, instance, bounds, 0, 0, true, light);
    const HWND second = xui_win32_combo_create(parent, instance, bounds, 0, 0, true, dark);
    if (!record_check(tests, first && second, "Could not create combo boxes for the test")) goto done;
    if (!record_check(tests, open_surface(&surface, demo->host.window, 80, 30),
            "Could not create a combo box drawing surface")) goto done;
    const HDC dc = surface.dc;
    DRAWITEMSTRUCT row = {0};
    row.CtlType = ODT_COMBOBOX;
    row.itemID = (UINT)(-1);
    row.itemState = ODS_SELECTED;
    row.hDC = dc;
    row.rcItem = (RECT){0, 0, 80, 30};

    if (!record_check(tests, paint_combo(&row, first) && GetPixel(dc, 40, 15) == xui_win32_color(light.selection) &&
        paint_combo(&row, second) && GetPixel(dc, 40, 15) == xui_win32_color(dark.selection), "Combo boxes must own independent styles")) goto done;
    light.selection = (xui_color){10, 120, 30, 255};
    light.radius = 0;
    if (!record_check(tests, xui_win32_combo_set_style(first, light) && paint_combo(&row, first) &&
        GetPixel(dc, 40, 15) == xui_win32_color(light.selection), "Updating a combo box must redraw it with its new style")) goto done;
    DestroyWindow(first);
    first = NULL;
    if (!record_check(tests, paint_combo(&row, second) && GetPixel(dc, 40, 15) == xui_win32_color(dark.selection),
        "Destroying one combo box must leave the other's style valid")) goto done;
    ok = true;
done:
    if (first) DestroyWindow(first);
    if (second) DestroyWindow(second);
    close_surface(&surface);
    return ok;
}

static bool verify_native_form(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    const xui_win32_form_option protocols[] = {{L"自动识别", L""}, {L"OpenAI", L"openai"}};
    xui_win32_form_field fields[] = {
        form_field(L"Editable", L"初始", ES_PASSWORD | ES_AUTOHSCROLL, 27),
        form_field(L"Read-only", L"第一行\n第二行", ES_READONLY | ES_MULTILINE, 55),
        {.label = L"协议", .value = L"openai", .height = 27, .options = protocols, .option_count = COUNT(protocols)},
    };
    fields[0].text_limit = 40;
    const xui_win32_form form = settings_dialog(L"xui form self-test", fields, COUNT(fields));
    const xui_win32_form_style style = xui_win32_settings_form_style(codua_chat_colors(CODUA_THEME_DARK));
    const UINT_PTR timer = 19;
    VERIFY(SetTimer(demo->host.window, timer, USER_TIMER_MINIMUM, answer_native_form) != 0, "Could not time the native form test");
    const INT_PTR result = xui_win32_form_show(demo->host.window, &form, &style);
    KillTimer(demo->host.window, timer);
    keep(tests, fields[0].result, free);
    keep(tests, fields[1].result, free);
    keep(tests, fields[2].result, free);
    VERIFY(result == IDOK && fields[0].result && wcscmp(fields[0].result, L"更新") == 0 &&
        !fields[1].result && fields[2].result && !*fields[2].result &&
        !fields[0].control && !fields[1].control && !fields[2].control,
        "A native form must theme its dropdown, return edited values and release its control handles");
    return true;
}

static bool verify_native_slot(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    xui_ui *layout = keep(tests, xui_create(background), free_layout);
    VERIFY(layout != NULL, "Could not create test layout");
    xui_resize(layout, 100, 100);
    const xui_widget_id panel = checked_widget(tests, xui_add_panel(layout, XUI_ROOT, (xui_rect){10, 12, 20, 24}, background));
    const xui_widget_id slot = checked_widget(tests, xui_add_panel(layout, panel, (xui_rect){5, 6, 25, 30}, background));
    const HWND input = CreateWindowExW(0, L"EDIT", L"", WS_CHILD, 0, 0, 0, 0,
        demo->host.window, NULL, GetModuleHandleW(NULL), NULL);
    VERIFY(input != NULL, "Could not create an edit control for the layout slot");
    const HWND focused = GetFocus();
    VERIFY(xui_win32_sync_slot(input, layout, slot, 144), "Could not sync a visible slot");
    RECT bounds = {0};
    VERIFY(GetWindowRect(input, &bounds), "Could not read the native control bounds");
    MapWindowPoints(NULL, demo->host.window, (POINT *)(&bounds), 2);
    VERIFY(bounds.left == 23 && bounds.top == 27 && bounds.right == 46 && bounds.bottom == 54,
        "Native slot must apply clipping and DPI scaling");
    VERIFY((GetWindowLongW(input, GWL_STYLE) & WS_VISIBLE) && GetFocus() == focused,
        "A visible slot must show its control without changing focus");
    VERIFY(xui_set_visible(layout, panel, false) &&
        xui_win32_sync_slot(input, layout, slot, 144) &&
        !(GetWindowLongW(input, GWL_STYLE) & WS_VISIBLE), "Hiding a parent slot must hide its control");
    VERIFY(xui_set_visible(layout, panel, true) &&
        xui_win32_sync_slot(input, layout, slot, 144) &&
        (GetWindowLongW(input, GWL_STYLE) & WS_VISIBLE), "Showing a slot must restore its control");
    DestroyWindow(input);
    return true;
}

static bool start_history_self_test(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    DXGI_SWAP_CHAIN_DESC1 desc = {0};
    RUN(check(tests, xui_win32_host_describe_swap_chain(&demo->host, &desc), "Get chat swap chain description"));
    VERIFY(desc.SwapEffect == DXGI_SWAP_EFFECT_DISCARD && (GetWindowLongW(demo->host.window, GWL_STYLE) & WS_CLIPCHILDREN),
        "Chat rendering must preserve native child controls");
    VERIFY(IsWindowEnabled(demo->controls.items[CODUA_EDITOR]) && IsWindowEnabled(demo->controls.items[CODUA_SEND]),
        "New chats must allow typing and sending before opening history");
    const HWND editor = demo->controls.items[CODUA_EDITOR];
    const HWND bar = xui_win32_edit_scrollbar_window(demo->controls.scrollbar);
    VERIFY(!window_visible(bar), "An empty editor must hide the scrollbar");
    wchar_t long_draft[32 * 4 + 1] = {0};
    for (size_t line = 0; line < 32; ++line) wmemcpy(long_draft + line * 4, L"草稿\r\n", 4);
    SendMessageW(editor, EM_REPLACESEL, FALSE, (LPARAM)(long_draft));
    VERIFY(window_visible(bar), "The editor must show its scrollbar when the text overflows");
    VERIFY(!(GetWindowLongW(editor, GWL_STYLE) & WS_VSCROLL), "The editor must use only its themed scrollbar");
    SendMessageW(editor, EM_LINESCROLL, 0, -Edit_GetFirstVisibleLine(editor));
    RECT gutter = {0};
    GetClientRect(bar, &gutter);
    SendMessageW(bar, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(gutter.right / 2, gutter.bottom - 1));
    VERIFY(Edit_GetFirstVisibleLine(editor) > 0, "Clicking the scrollbar track must scroll the editor");
    const int first_line = Edit_GetFirstVisibleLine(editor);
    SendMessageW(editor, EM_SETSEL, 1, 4);
    const LRESULT selection = SendMessageW(editor, EM_GETSEL, 0, 0);
    RECT initial_bounds[CODUA_CONTROL_COUNT] = {0};
    LONG initial_styles[CODUA_CONTROL_COUNT] = {0};
    for (size_t i = 0; i < CODUA_CONTROL_COUNT; ++i) {
        VERIFY(GetWindowRect(demo->controls.items[i], &initial_bounds[i]), "Could not read the control layout");
        initial_styles[i] = GetWindowLongW(demo->controls.items[i], GWL_STYLE);
    }
    const codua_chat_theme theme_values[] = {CODUA_THEME_LIGHT, CODUA_THEME_CLASSIC, CODUA_THEME_DARK};
    for (size_t theme_index = 0; theme_index < COUNT(theme_values); ++theme_index) {
        const codua_chat_theme theme = theme_values[theme_index];
        RUN(apply_chat_theme(tests, theme));
        RUN(verify_chat_theme(tests, *codua_chat_colors(theme)));
        for (size_t i = 0; i < CODUA_CONTROL_COUNT; ++i) {
            RECT bounds = {0};
            VERIFY(GetWindowRect(demo->controls.items[i], &bounds) && EqualRect(&bounds, &initial_bounds[i]) &&
                GetWindowLongW(demo->controls.items[i], GWL_STYLE) == initial_styles[i],
                "Switching themes must preserve control positions and styles");
        }
        VERIFY(wcscmp(control_text(tests, editor), long_draft) == 0 && SendMessageW(editor, EM_GETSEL, 0, 0) == selection &&
            Edit_GetFirstVisibleLine(editor) == first_line && window_visible(bar),
            "Switching themes must preserve the composer text, selection and scroll");
    }
    RUN(verify_personal_palette(tests));
    SetWindowTextW(editor, L"");
    VERIFY(!window_visible(bar), "Clearing the editor must hide the scrollbar");
    if (demo->conversation_test) {
        const codua_chat_theme theme_values[] = {CODUA_THEME_LIGHT, CODUA_THEME_DARK, CODUA_THEME_CLASSIC};
        for (size_t theme_index = 0; theme_index < COUNT(theme_values); ++theme_index) {
            const codua_chat_theme theme = theme_values[theme_index];
            RUN(apply_chat_theme(tests, theme));
            RUN(verify_classic_controls(tests));
        }
        RUN(verify_rounded_chat_menu(tests, TEST_MENU_SETTINGS));
        RUN(verify_rounded_chat_menu(tests, TEST_MENU_THEME));
    }
    VERIFY(wcscmp(control_text(tests, demo->controls.items[CODUA_CLASSIC_TAB]), control_text(tests, demo->controls.items[CODUA_MODELS])) == 0, "The active tab must display the selected model");
    SendMessageW(demo->controls.items[CODUA_CLASSIC_SIDEBAR], BM_CLICK, 0, 0);
    VERIFY(!demo->sidebar_visible && !(GetWindowLongW(demo->controls.items[CODUA_SEARCH], GWL_STYLE) & WS_VISIBLE),
        "The title bar button must hide the history sidebar");
    SendMessageW(demo->controls.items[CODUA_CLASSIC_SIDEBAR], BM_CLICK, 0, 0);
    VERIFY(demo->sidebar_visible && (GetWindowLongW(demo->controls.items[CODUA_SEARCH], GWL_STYLE) & WS_VISIBLE),
        "The title bar button must restore the history sidebar");
    RUN(verify_frame_hit_test(tests));
    RUN(verify_history_splitter(tests));
    SendMessageW(demo->controls.items[CODUA_CLASSIC_COLLAPSE], BM_CLICK, 0, 0);
    VERIFY(demo->history_collapsed, "The history disclosure button must collapse the groups");
    SendMessageW(demo->controls.items[CODUA_CLASSIC_COLLAPSE], BM_CLICK, 0, 0);
    VERIFY(!demo->history_collapsed, "The history disclosure button must expand the groups");
    VERIFY(demo->welcome_visible && (GetWindowLongW(demo->controls.items[CODUA_START_PROJECT], GWL_STYLE) & WS_VISIBLE) &&
        !(GetWindowLongW(editor, GWL_STYLE) & WS_BORDER), "Classic layout must show the openers and a borderless editor");
    VERIFY(named_edit_has_frame(demo->controls.items[CODUA_SEARCH], xui_win32_chat_sidebar_frame(&demo->controls.colors)),
        "Classic search must show the common rounded edit frame");
    SendMessageW(demo->controls.items[CODUA_START_PROJECT], BM_CLICK, 0, 0);
    VERIFY(wcscmp(control_text(tests, editor), L"请介绍当前项目的结构、主要模块和运行方式。") == 0 &&
        !*codua_chat_get_state(demo->session).pending_id, "The starter must fill the draft without sending");
    RUN(apply_chat_theme(tests, CODUA_THEME_DARK));
    VERIFY(demo->welcome_visible && (GetWindowLongW(demo->controls.items[CODUA_START_PROJECT], GWL_STYLE) & WS_VISIBLE) &&
        !(GetWindowLongW(editor, GWL_STYLE) & WS_BORDER), "The welcome layout must stay visible across themes");
    VERIFY(named_edit_has_frame(demo->controls.items[CODUA_SEARCH], xui_win32_chat_sidebar_frame(&demo->controls.colors)),
        "The search frame must stay rounded across themes");
    SetWindowTextW(editor, L"");
    VERIFY(codua_chat_history_session_count(demo->history) && draw_frame(tests, false), "History test needs a saved conversation");
    if (demo->conversation_test) {
        RUN(apply_chat_theme(tests, CODUA_THEME_CLASSIC));
        VERIFY(xui_tree_expand_all(demo->ui, demo->view.history, false), "Could not collapse test history");
        const xui_point folder_label = {120, CODUA_HISTORY_TOP + 15};
        RUN(click(tests, folder_label));
        RUN(send_pointer(tests, WM_LBUTTONDBLCLK, folder_label));
        RUN(send_pointer(tests, WM_LBUTTONUP, folder_label));
        RUN(click(tests, (xui_point){120, CODUA_HISTORY_TOP + 45}));
    } else {
        RUN(click(tests, (xui_point){120, CODUA_HISTORY_TOP + 36}));
    }
    VERIFY(*codua_chat_get_state(demo->session).pending_id, "History window did not request a conversation");
    return true;
}

static bool cancel_pending(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    return demo->embedded ? demo->host.cancel_requested : GetFileAttributesW(demo->paths->cancel) != INVALID_FILE_ATTRIBUTES;
}

static bool dispatch_chat_shortcut(test_run *tests, const MSG* message)
{
    bool handled = false;
    xui_chat_error error = {0};
    record_check(tests, xui_win32_demo_shortcut(tests->state, message, &handled, &error), error.message);
    return handled;
}

float window_dpi(test_run *tests) { return (float)(GetDpiForWindow(tests->state->host.window)); }

static LRESULT window_hit(HWND window, POINT point)
{
    if (!ClientToScreen(window, &point)) return HTERROR;
    return SendMessageW(window, WM_NCHITTEST, 0, MAKELPARAM(point.x, point.y));
}

static bool verify_frame_hit_test(test_run *tests)
{
    const xui_win32_demo_state *demo = tests->state;
    const HWND window = demo->host.window;
    RECT client;
    xui_rect workspace, menu;
    VERIFY(GetClientRect(window, &client) &&
        xui_get_visible_bounds(demo->ui, demo->view.workspace, &workspace) &&
        xui_get_visible_bounds(demo->ui, demo->view.control_slots[CODUA_CLASSIC_MENU], &menu),
        "Frame hit test needs the visible title bar controls");
    const UINT dpi = GetDpiForWindow(window);
    const float scale = dpi / 96.0f;
    const int edge = MulDiv(6, dpi, 96);
    const float workspace_right = workspace.x + workspace.width;
    const LONG caption_x = lroundf((workspace_right + (menu.x - workspace_right) / 2) * scale);
    const LONG title_y = lroundf((workspace.y + workspace.height / 2) * scale);
    const POINT workspace_center = {lroundf((workspace.x + workspace.width / 2) * scale), title_y};
    VERIFY(window_hit(window, (POINT){caption_x, title_y}) == HTCAPTION &&
        window_hit(window, workspace_center) == HTCLIENT &&
        window_hit(window, (POINT){lroundf((menu.x + menu.width / 2) * scale), title_y}) == HTCLIENT,
        "The title bar must drag while workspace and menu controls stay clickable");

    const POINT top = {caption_x, edge - 1};
    VERIFY(edge > 0 && window_hit(window, top) == HTTOP &&
        window_hit(window, (POINT){caption_x, edge}) == HTCAPTION &&
        window_hit(window, (POINT){0, 0}) == HTTOPLEFT &&
        window_hit(window, (POINT){client.right - 1, client.bottom / 2}) == HTRIGHT &&
        window_hit(window, (POINT){client.right - 1, client.bottom - 1}) == HTBOTTOMRIGHT,
        "Resize edges must use the window DPI and take priority over dragging");

    const LONG style = GetWindowLongW(window, GWL_STYLE);
    SetWindowLongW(window, GWL_STYLE, style | WS_MAXIMIZE);
    const bool maximized_drag = IsZoomed(window) && window_hit(window, top) == HTCAPTION &&
        window_hit(window, workspace_center) == HTCLIENT;
    SetWindowLongW(window, GWL_STYLE, style);
    VERIFY(maximized_drag, "Maximized windows must preserve title dragging and suppress resize hits");
    return true;
}

static bool verify_history_splitter(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    xui_rect splitter = {0}, moved = {0};
    xui_ui * ui = demo->ui;
    VERIFY(codua_chat_history_splitter(&demo->view, ui, &splitter), "The history divider must be visible");
    const float initial = demo->view.history_width;
    RECT search_before = {0}, editor_before = {0}, search_after = {0}, editor_after = {0};
    GetWindowRect(demo->controls.items[CODUA_SEARCH], &search_before);
    GetWindowRect(demo->controls.items[CODUA_EDITOR], &editor_before);
    const xui_point press = {splitter.x + splitter.width / 2, splitter.y + 20};
    RUN(send_pointer(tests, WM_LBUTTONDOWN, press));
    VERIFY(GetCapture() == demo->host.window && demo->view.history_splitter.dragging, "The history divider must capture the mouse");
    RUN(send_pointer(tests, WM_MOUSEMOVE, (xui_point){press.x + 45, press.y - 50}));
    RUN(send_pointer(tests, WM_LBUTTONUP, (xui_point){press.x + 45, press.y - 50}));
    GetWindowRect(demo->controls.items[CODUA_SEARCH], &search_after);
    GetWindowRect(demo->controls.items[CODUA_EDITOR], &editor_after);
    VERIFY(GetCapture() != demo->host.window && !demo->view.history_splitter.dragging &&
        codua_chat_history_splitter(&demo->view, ui, &moved) && moved.x > splitter.x + 40 &&
        search_after.right > search_before.right && editor_after.left > editor_before.left,
        "Dragging history must move the divider and reflow native controls");
    RUN(send_pointer(tests, WM_LBUTTONDOWN, (xui_point){moved.x + moved.width / 2, press.y}));
    SendMessageW(demo->host.window, WM_CANCELMODE, 0, 0);
    VERIFY(GetCapture() != demo->host.window && !demo->view.history_splitter.dragging, "Cancel must release the divider capture");
    RUN(send_pointer(tests, WM_LBUTTONDOWN, (xui_point){moved.x + moved.width / 2, press.y}));
    SendMessageW(demo->host.window, WM_ACTIVATE, WA_INACTIVE, 0);
    VERIFY(GetCapture() != demo->host.window && !demo->view.history_splitter.dragging,
        "Deactivation must release the divider capture");
    RUN(send_pointer(tests, WM_LBUTTONDOWN, (xui_point){moved.x + moved.width / 2, press.y}));
    demo->sidebar_visible = false;
    xui_win32_demo_layout_window(demo);
    VERIFY(GetCapture() != demo->host.window && !demo->view.history_splitter.dragging,
        "Hiding the divider must release its capture");
    demo->sidebar_visible = true;
    xui_win32_demo_layout_window(demo);
    codua_chat_resize_history(&demo->view, ui, initial);
    xui_win32_demo_layout_window(demo);
    return true;
}

static bool send_pointer(test_run *tests, UINT message, xui_point position)
{
    xui_win32_demo_state *demo = tests->state;
    const float scale = window_dpi(tests) / 96.0f;
    SendMessageW(demo->host.window, message, 0,
        MAKELPARAM(lround(position.x * scale), lround(position.y * scale)));
    VERIFY(!demo->host.failed, "Window message failed");
    return true;
}

static bool click(test_run *tests, xui_point position)
{
    RUN(send_pointer(tests, WM_LBUTTONDOWN, position));
    RUN(send_pointer(tests, WM_LBUTTONUP, position));
    return true;
}

static bool sync_model_tab(test_run *tests)
{
    VERIFY(xui_win32_inspector_update_model_tab(tests->state->settings_inspector), "Could not update the model title");
    return true;
}

static const wchar_t *workspace_path(test_run *tests, const wchar_t *name)
{
    const wchar_t *path = keep(tests, xui_win32_workspace_join(tests->state->workspace_root, name), free);
    return record_check(tests, path != NULL, "Could not allocate a workspace path") ? path : L"";
}
static bool refresh_workspace(test_run *tests)
{
    xui_chat_error error = {0};
    VERIFY(xui_win32_demo_refresh_workspace(tests->state, &error), error.message);
    return true;
}

static bool activate_inspector_item(test_run *tests, HTREEITEM item, bool mouse)
{
    xui_chat_error error = {0};
    VERIFY(xui_win32_demo_activate_inspector(tests->state, item, mouse, &error), error.message);
    return true;
}

static bool set_inspector(test_run *tests, xui_win32_inspector_page panel)
{
    xui_chat_error error = {0};
    VERIFY(xui_win32_demo_set_inspector(tests->state, panel, &error), error.message);
    return true;
}

static bool update_controls_font(test_run *tests, UINT dpi)
{
    xui_win32_demo_state *demo = tests->state;
    return xui_win32_chat_controls_set_font(&demo->controls, dpi, demo->inspector == XUI_INSPECTOR_WORKSPACE);
}

static bool apply_chat_theme(test_run *tests, codua_chat_theme theme)
{
    xui_win32_demo_state *demo = tests->state;
    xui_chat_error error = {0};
    VERIFY(xui_win32_chat_controls_set_theme(&demo->controls, demo->host.window, demo->ui, &demo->view,
        theme, &demo->palette_overrides[theme], &error), error.message);
    return true;
}

static bool check_edit_field(test_run *tests,  HWND edit, xui_color expected, xui_color ink)
{
    const HDC dc = GetDC(edit);
    VERIFY(dc != NULL, "Could not inspect the edit colors");
    const HBRUSH brush = (HBRUSH)SendMessageW(tests->state->host.window, WM_CTLCOLOREDIT,
        (WPARAM)dc, (LPARAM)edit);
    const COLORREF text = GetTextColor(dc);
    const COLORREF fill = GetBkColor(dc);
    ReleaseDC(edit, dc);
    LOGBRUSH info = {0};
    VERIFY(GetObjectW(brush, sizeof(info), &info) && info.lbColor == xui_win32_color(expected) &&
        fill == xui_win32_color(expected) && text == xui_win32_color(ink),
        "Native edit must use the selected theme");
    return true;
}

static bool verify_chat_theme(test_run *tests, const codua_chat_palette colors)
{
    xui_win32_demo_state *demo = tests->state;
    const test_pixels frame = capture(tests);
    VERIFY(pixel_at(tests, frame, (xui_point){280, 18}) == rgb(colors.title) &&
        pixel_at(tests, frame, (xui_point){4, 84}) == rgb(colors.sidebar) &&
        pixel_at(tests, frame, (xui_point){322, CODUA_TRANSCRIPT_TOP + 2.0f}) == rgb(colors.background),
        "xui background and transcript must use the selected theme");
    RUN(check_edit_field(tests, demo->controls.items[CODUA_EDITOR], colors.field, colors.theme.tree.text));
    RUN(check_edit_field(tests, demo->controls.items[CODUA_SEARCH], colors.sidebar, colors.theme.tree.text));
    return true;
}

static bool named_edit_has_frame(HWND edit, xui_win32_edit_frame frame)
{
    if (!edit || (GetWindowLongW(edit, GWL_STYLE) & WS_BORDER) ||
            (GetWindowLongW(edit, GWL_EXSTYLE) & WS_EX_CLIENTEDGE)) return false;
    RECT bounds = {0};
    if (!GetWindowRect(edit, &bounds)) return false;
    const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    const HDC screen = GetDC(edit);
    if (!screen) return false;
    const HDC dc = CreateCompatibleDC(screen);
    const HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
    ReleaseDC(edit, screen);
    bool matches = false;
    if (dc && bitmap) {
        const HGDIOBJ previous = SelectObject(dc, bitmap);
        SendMessageW(edit, WM_PRINT, (WPARAM)(dc), PRF_NONCLIENT);
        matches = GetPixel(dc, 0, 0) == xui_win32_color(frame.surround) &&
            GetPixel(dc, width / 2, 0) == xui_win32_color(frame.outline) &&
            GetPixel(dc, width / 2, 2) == xui_win32_color(frame.fill);
        SelectObject(dc, previous);
    }
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    return matches;
}

static bool verify_personal_palette(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    const codua_chat_theme saved_theme = demo->controls.theme;
    const codua_chat_theme theme = CODUA_THEME_CLASSIC;
    const xui_win32_palette defaults = demo->palette_overrides[theme];
    xui_win32_palette overrides = defaults;
    DWORD parsed;
    VERIFY(xui_win32_parse_palette_color(L"#aAbB00", &parsed) && parsed == 0xaabb00 &&
        xui_win32_parse_palette_color(L"", &parsed) && parsed == XUI_WIN32_PALETTE_DEFAULT &&
        !xui_win32_parse_palette_color(L"#3456", &parsed) && !xui_win32_parse_palette_color(L"#12x456", &parsed),
        "Palette input must accept RGB colors or a blank default");
    VERIFY(xui_win32_edit_find(demo->host.window, L"search") == demo->controls.items[CODUA_SEARCH] &&
        xui_win32_edit_find(demo->host.window, L"editor") == demo->controls.items[CODUA_EDITOR] &&
        xui_win32_edit_find(demo->host.window, L"rename") == demo->controls.items[CODUA_RENAME],
        "Chat edits must be created and found by their layout names");
    overrides.values[0] = 0x214365;
    overrides.values[2] = 0x123456;
    overrides.values[5] = 0xe8eeff;
    wchar_t *key = tests->registry_key;
    VERIFY(swprintf(key, COUNT(tests->registry_key), L"Software\\CoduaXuiPaletteTest-%lu-%llu",
        (unsigned long)GetCurrentProcessId(), (unsigned long long)GetTickCount64()) >= 0,
        "Could not create a temporary palette registry key");
    RUN(apply_chat_theme(tests, theme));
    edit_palette(tests, key, 10);
    VERIFY(palette_stored(key, theme, &defaults),
        "Cancel must leave personal preferences unchanged");
    RUN(verify_chat_theme(tests, *codua_chat_colors(theme)));
    edit_palette(tests, key, 11);
    VERIFY(palette_stored(key, theme, &overrides) &&
        palette_stored(key, CODUA_THEME_DARK, &defaults),
        "Personal colors must persist separately for each theme");
    codua_chat_palette expected = *codua_chat_colors(theme);
    expected.background = (xui_color){0x21, 0x43, 0x65, 255};
    expected.field = (xui_color){0x12, 0x34, 0x56, 255};
    expected.theme.tree.text = (xui_color){0xe8, 0xee, 0xff, 255};
    RUN(apply_chat_theme(tests, CODUA_THEME_DARK));
    RUN(verify_chat_theme(tests, *codua_chat_colors(CODUA_THEME_DARK)));
    RUN(apply_chat_theme(tests, theme));
    RUN(verify_chat_theme(tests, expected));
    edit_palette(tests, key, 12);
    VERIFY(palette_stored(key, theme, &defaults),
        "Restoring defaults must clear personal colors");
    RUN(verify_chat_theme(tests, *codua_chat_colors(theme)));
    RUN(apply_chat_theme(tests, saved_theme));
    return true;
}

static bool verify_classic_controls(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    const HWND combo = demo->controls.items[CODUA_MODELS];
    COMBOBOXINFO info = {0};
    info.cbSize = sizeof(info);
    VERIFY(GetComboBoxInfo(combo, &info), "Could not find the model list");
    SendMessageW(combo, CB_SHOWDROPDOWN, TRUE, 0);
    RECT client = {0}, field = {0}, popup = {0};
    const bool opened = SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0) &&
        GetClientRect(demo->host.window, &client) && GetWindowRect(combo, &field) && GetWindowRect(info.hwndList, &popup);
    const HRGN region = CreateRectRgn(0, 0, 0, 0);
    const bool rounded = region && GetWindowRgn(info.hwndList, region) == COMPLEXREGION &&
        !PtInRegion(region, 0, 0) && PtInRegion(region, (popup.right - popup.left) / 2, 0);
    VERIFY(SetWindowRgn(info.hwndList, NULL, FALSE), "Could not simulate lost popup clipping");
    RedrawWindow(info.hwndList, NULL, NULL, RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
    const int right = popup.right - popup.left - 1, bottom = popup.bottom - popup.top - 1;
    const bool restored = region && GetWindowRgn(info.hwndList, region) == COMPLEXREGION &&
        !PtInRegion(region, 0, 0) && !PtInRegion(region, right, 0) &&
        !PtInRegion(region, 0, bottom) && !PtInRegion(region, right, bottom) &&
        PtInRegion(region, right / 2, bottom);
    if (region) DeleteObject(region);
    VERIFY(restored, "Repainting the model list must restore all four clipped corners");
    if (opened && rounded) RUN(verify_model_list_outline(tests, info.hwndList, popup));
    MapWindowPoints(demo->host.window, NULL, (POINT *)(&client), 2);
    SendMessageW(combo, CB_SHOWDROPDOWN, FALSE, 0);
    VERIFY(rounded, "The classic model list must clip its outer corners");
    VERIFY(opened && popup.bottom == field.top && popup.top >= client.top && popup.bottom <= client.bottom,
        "The bottom model selector must open above the field within the chat window");
    SendMessageW(combo, CB_SHOWDROPDOWN, TRUE, 0);
    RECT reopened = {0};
    const bool stable = GetWindowRect(info.hwndList, &reopened) && EqualRect(&popup, &reopened);
    if (demo->embedded) {
        VERIFY(InvalidateRect(info.hwndList, NULL, FALSE), "Could not invalidate the model list");
        RUN(step(tests));
        VERIFY(!GetUpdateRect(info.hwndList, NULL, FALSE), "The embedded message pump must paint the model list");
        const LRESULT previous = SendMessageW(combo, CB_GETCURSEL, 0, 0);
        const int next = previous == 0 ? 1 : 0;
        RECT row = {0};
        VERIFY(SendMessageW(info.hwndList, LB_GETITEMRECT, next, (LPARAM)(&row)) != LB_ERR,
            "Could not find the alternate model row");
        const LPARAM point = MAKELPARAM((row.left + row.right) / 2, (row.top + row.bottom) / 2);
        VERIFY(PostMessageW(info.hwndList, WM_MOUSEMOVE, 0, point) &&
            PostMessageW(info.hwndList, WM_LBUTTONDOWN, MK_LBUTTON, point) &&
            PostMessageW(info.hwndList, WM_LBUTTONUP, 0, point), "Could not queue a model row click");
        RUN(step(tests));
        VERIFY(SendMessageW(combo, CB_GETCURSEL, 0, 0) == next &&
            !SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0) &&
            wcscmp(control_text(tests, demo->controls.items[CODUA_CLASSIC_TAB]), control_text(tests, combo)) == 0,
            "Clicking a model row must select it, update the tab and close the list");
        SendMessageW(combo, CB_SETCURSEL, previous, 0);
        RUN(sync_model_tab(tests));
    }
    SendMessageW(combo, CB_SHOWDROPDOWN, FALSE, 0);
    VERIFY(stable, "Reopening the model list must keep the same bounds");

    const UINT dpi = GetDpiForWindow(combo);
    const int width = MulDiv(90, dpi, 96), height = MulDiv(26, dpi, 96);
    test_surface surface = {0};
    VERIFY(open_surface(&surface, combo, width, height), "Could not create the model row drawing surface");
    const HDC dc = surface.dc;
    DRAWITEMSTRUCT row = {0};
    row.CtlType = ODT_COMBOBOX;
    row.itemID = (UINT)(-1);
    row.itemState = ODS_SELECTED;
    row.hwndItem = combo;
    row.hDC = dc;
    row.rcItem = (RECT){0, 0, width, height};
    const bool painted = SendMessageW(demo->host.window, WM_DRAWITEM, 0, (LPARAM)(&row)) == TRUE;
    const COLORREF corner = GetPixel(dc, MulDiv(3, dpi, 96), MulDiv(2, dpi, 96));
    const COLORREF center = GetPixel(dc, width / 2, height / 2);
    row.CtlType = ODT_BUTTON;
    row.itemState = ODS_SELECTED | ODS_FOCUS;
    row.hwndItem = demo->controls.items[CODUA_CLASSIC_TAB];
    const bool tab_painted = SendMessageW(demo->host.window, WM_DRAWITEM, 0, (LPARAM)(&row)) == TRUE;
    const COLORREF tab_corner = GetPixel(dc, 0, 0);
    row.hwndItem = demo->controls.items[CODUA_ACTIONS];
    row.itemState = 0;
    const bool actions_painted = SendMessageW(demo->host.window, WM_DRAWITEM, 0, (LPARAM)(&row)) == TRUE;
    const codua_chat_palette colors = demo->controls.colors;
    const int step = MulDiv(5, dpi, 96);
    const int dot_size = MulDiv(2, dpi, 96);
    bool has_dots = true;
    for (int i = -1; i <= 1; ++i) {
        has_dots &= GetPixel(dc, width / 2, height / 2 + i * step) == xui_win32_color(colors.heading);
    }
    has_dots &= GetPixel(dc, width / 2, height / 2 + step / 2) == xui_win32_color(colors.background);
    has_dots &= GetPixel(dc, width / 2 + dot_size - dot_size / 2, height / 2) == xui_win32_color(colors.background);
    const COLORREF actions_idle_edge = GetPixel(dc, width / 2, 0);
    row.itemState = ODS_SELECTED;
    const bool pressed_painted = SendMessageW(demo->host.window, WM_DRAWITEM, 0, (LPARAM)(&row)) == TRUE;
    const COLORREF actions_pressed_edge = GetPixel(dc, width / 2, 0);
    row.hwndItem = demo->controls.items[CODUA_CLASSIC_MENU];
    const bool menu_pressed_painted = SendMessageW(demo->host.window, WM_DRAWITEM, 0, (LPARAM)(&row)) == TRUE;
    const COLORREF menu_pressed_edge = GetPixel(dc, width / 2, 0);

    row.hwndItem = demo->controls.items[CODUA_CLASSIC_CLOSE];
    row.itemState = 0;
    SendMessageW(row.hwndItem, WM_MOUSEMOVE, 0, MAKELPARAM(1, 1));
    const bool close_hover_painted = SendMessageW(demo->host.window, WM_DRAWITEM, 0, (LPARAM)(&row)) == TRUE;
    const COLORREF close_hover_fill = GetPixel(dc, 0, 0);
    SendMessageW(row.hwndItem, WM_MOUSELEAVE, 0, 0);
    const bool close_normal_painted = SendMessageW(demo->host.window, WM_DRAWITEM, 0, (LPARAM)(&row)) == TRUE;
    const COLORREF close_normal_fill = GetPixel(dc, 0, 0);
    close_surface(&surface);
    VERIFY(painted && corner == xui_win32_color(colors.field) && center == xui_win32_color(colors.theme.tree.selected),
        "The selected model must have a rounded highlight");
    VERIFY(tab_painted && tab_corner == xui_win32_color(colors.field),
        "The pressed and focused tab must keep its corners clear");
    VERIFY(actions_painted && has_dots && wcscmp(control_text(tests, demo->controls.items[CODUA_ACTIONS]), L"会话操作") == 0,
        "The conversation actions button must show three dots and retain its label");
    VERIFY(actions_idle_edge == xui_win32_color(colors.background) && pressed_painted && menu_pressed_painted &&
        actions_pressed_edge == xui_win32_color(colors.theme.tree.indicator) && actions_pressed_edge == menu_pressed_edge,
        "The menu buttons must share the outline that appears when pressed");
    VERIFY(close_hover_painted && close_hover_fill == RGB(196, 43, 28) &&
        close_normal_painted && close_normal_fill == xui_win32_color(colors.title),
        "The main close button must turn red on hover and restore the title color on leave");
    return true;
}

static bool verify_model_list_outline(test_run *tests, HWND list, const RECT popup)
{
    RECT list_client = {0}, last_row = {0};
    const LRESULT last_item = SendMessageW(list, LB_GETCOUNT, 0, 0) - 1;
    VERIFY(last_item >= 0 && GetClientRect(list, &list_client) &&
        SendMessageW(list, LB_GETITEMRECT, last_item, (LPARAM)(&last_row)) != LB_ERR &&
        last_row.bottom <= list_client.bottom, "The frame must leave room for the model rows");
    RUN(verify_popup_outline(tests, list, popup));
    return true;
}

static bool verify_popup_outline(test_run *tests, HWND popup, const RECT bounds)
{
    const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    test_surface surface = {0};
    VERIFY(open_surface(&surface, popup, width, height), "Could not create the popup drawing surface");
    const HDC dc = surface.dc;
    SendMessageW(popup, WM_PRINT, (WPARAM)(dc), PRF_NONCLIENT | PRF_CLIENT | PRF_ERASEBKGND);
    const COLORREF outline = xui_win32_color(tests->state->controls.colors.outline);
    const int corner = MulDiv(6, GetDpiForWindow(popup), 96);
    bool continuous = true;
    for (int x = corner; x < width - corner; ++x) {
        continuous &= GetPixel(dc, x, 0) == outline && GetPixel(dc, x, height - 1) == outline;
    }
    for (int y = corner; y < height - corner; ++y) {
        continuous &= GetPixel(dc, 0, y) == outline && GetPixel(dc, width - 1, y) == outline;
    }
    close_surface(&surface);
    VERIFY(continuous, "The popup outline must stay continuous on all four edges");
    return true;
}

static bool verify_rounded_chat_menu(test_run *tests, test_menu menu)
{
    xui_win32_demo_state *demo = tests->state;
    demo->test_rounded_menu = true;
    demo->rounded_menu_verified = false;
    if (!SetTimer(demo->host.window, 2, 600, NULL)) {
        demo->test_rounded_menu = false;
        VERIFY(false, "Could not time the chat menu test");
    }
    xui_chat_error error = {0};
    bool opened = true;
    switch (menu) {
    case TEST_MENU_SETTINGS:
        SendMessageW(demo->controls.items[CODUA_CLASSIC_MENU], BM_CLICK, 0, 0);
        break;
    case TEST_MENU_THEME:
        opened = xui_win32_demo_choose_theme(demo, &error);
        break;
    case TEST_MENU_ACTIONS:
        SendMessageW(demo->controls.items[CODUA_ACTIONS], BM_CLICK, 0, 0);
        break;
    case TEST_MENU_TRANSCRIPT:
        SendMessageW(demo->host.window, WM_CONTEXTMENU, (WPARAM)demo->host.window, -1);
        break;
    }
    KillTimer(demo->host.window, 2);
    demo->test_rounded_menu = false;
    VERIFY(opened, error.message);
    VERIFY(demo->rounded_menu_verified, "The chat menu must open with rounded corners");
    return true;
}

static bool confirm_history_delete(test_run *tests)
{
    xui_chat_error error = {0};
    VERIFY(xui_win32_demo_confirm_delete(tests->state, &error), error.message);
    return true;
}

static bool show_rename(test_run *tests, bool editing)
{
    VERIFY(xui_win32_demo_show_rename(tests->state, editing), "Could not decode the conversation title");
    return true;
}

static bool chat_request(test_run *tests, codua_chat_action action, const char *value)
{
    xui_chat_error error = {0};
    VERIFY(xui_win32_demo_request_chat(tests->state, action, value, &error), error.message);
    return true;
}

static bool verify_stream_preview(test_run *tests, const codua_chat_reply reply)
{
    xui_win32_demo_state *demo = tests->state;
    RUN(verify_markdown_preview(tests, reply));
    UpdateWindow(demo->host.window);
    const xui_win32_settings_reply log = SETTINGS(L"logs");
    VERIFY(log.count == 6 && wcscmp(log.fields[1], L"pending") == 0 &&
        wcscmp(log.fields[2], L"2") == 0 && wcscmp(log.fields[4], L"1") == 0,
        "API requests must appear in newest-first order while streaming");
    VERIFY(test_editor_shortcut(tests, XUI_MOD_CONTROL, VK_RETURN, 0), "Ctrl+Enter must be consumed while generating");
    VERIFY(codua_chat_get_state(demo->session).send == CODUA_CHAT_SEND_STOP &&
        !cancel_pending(tests), "Ctrl+Enter must not stop generation");
    SendMessageW(demo->controls.items[CODUA_SEND], BM_CLICK, 0, 0);
    VERIFY(codua_chat_get_state(demo->session).send == CODUA_CHAT_SEND_STOPPING,
        "The Stop button must still stop generation");
    demo->test_stream_seen = true;
    return true;
}

static bool verify_markdown_preview(test_run *tests, const codua_chat_reply reply)
{
    for (size_t i = 0; i + 3 < reply.row_count; ++i) {
        if (strcmp(reply.rows[i].label, "模拟流式片段") != 0) continue;
        const xui_text_style * styles = reply.styles + i;
        VERIFY(styles[0].kind == XUI_TEXT_HEADING && styles[0].heading == 2,
            "The streamed heading must keep its level");
        VERIFY(strcmp(reply.rows[i + 1].label, "A 中😀") == 0 && styles[1].bold_count == 1 &&
            styles[1].bold[0].start == 2 && styles[1].bold[0].end == 9,
            "Chinese text and emoji must retain the bold byte range");
        VERIFY(styles[3].kind == XUI_TEXT_CODE && strcmp(styles[3].language, "lua") == 0 &&
            strcmp(reply.rows[i + 3].label, "\tlocal 中文 =  1\n\n  return 中文") == 0,
            "An unclosed code fence must preserve whitespace in the original code");
        return true;
    }
    VERIFY(false, "The transcript must contain the Markdown fixture");
    return true;
}

static bool verify_transcript_copy(test_run *tests, const codua_chat_reply reply)
{
    xui_win32_demo_state *demo = tests->state;
    const char fixture_text[] = "之前的会话内容";
    size_t row = 0;
    while (row < reply.row_count && strncmp(reply.rows[row].label, fixture_text, sizeof(fixture_text) - 1) != 0) {
        ++row;
    }
    VERIFY(row < reply.row_count, "The copy test needs the fixture transcript");
    xui_rect bounds = {0};
    VERIFY(xui_get_visible_bounds(demo->ui, demo->view.transcript, &bounds), "Read transcript test viewport");
    const xui_tree_style style = xui_get_theme(demo->ui).tree;
    const xui_text_layout layout = xui_d3d11_wrapped_text_layout(demo->host.renderer);
    const xui_text_geometry geometry = layout.geometry;
    const float width = bounds.width - 36;
    float top = bounds.y;
    for (size_t i = 0; i < row; ++i) top += fmaxf(style.row_height, layout.height(geometry.context, reply.rows[i].label, style.text_size, width));
    VERIFY(strncmp(reply.rows[row].id, "u:", 2) == 0,
        "The Lua transcript must identify the user message as a bubble");
    xui_rect first = {0}, last = {0};
    const char *text = reply.rows[row].label;
    const float cap = fminf(640.0f, (bounds.width - XUI_SCROLLBAR_GUTTER - 16) * 0.74f) - 32;
    const float text_width = fminf(cap, fmaxf(12.0f, layout.width(geometry.context, text, style.text_size)));
    const xui_rect text_bounds = {bounds.x + bounds.width - XUI_SCROLLBAR_GUTTER - 24 - text_width, top + 12,
        text_width, layout.height(geometry.context, text, style.text_size, text_width)};
    const test_pixels frame = capture(tests);
    const xui_color color = demo->controls.colors.user_bubble;
    VERIFY(text_bounds.x > bounds.x + bounds.width / 2 || strlen(text) > (sizeof(fixture_text) - 1),
        "Short user messages must appear on the right");
    VERIFY(pixel_at(tests, frame, (xui_point){text_bounds.x - 8, text_bounds.y + text_bounds.height / 2}) ==
        rgb(color), "The user message must show its bubble color");
    VERIFY(geometry.range(geometry.context, text, style.text_size, text_bounds, 9, 12, mark_rect, &first) &&
        geometry.range(geometry.context, text, style.text_size, text_bounds, 12, 15, mark_rect, &last),
        "Could not locate the Chinese copy test characters");
    const char *expected = "会话";
    size_t expected_length = strlen(expected);
    const char *newline = strchr(text, '\n');
    if (newline) {
        const size_t offset = (size_t)(newline + 1 - text);
        VERIFY(strncmp(newline + 1, "第二", 6) == 0 &&
            geometry.range(geometry.context, text, style.text_size, text_bounds, offset + 3, offset + 6, mark_rect, &last),
            "Could not locate the second line in the user bubble");
        expected = text + 9;
        expected_length = offset + 6 - 9;
    }
    const HWND editor = demo->controls.items[CODUA_EDITOR];
    SetFocus(editor);
    VERIFY(GetFocus() == editor, "Could not focus the test editor");
    RUN(send_pointer(tests, WM_LBUTTONDOWN, (xui_point){first.x + first.width / 4, first.y + first.height / 2}));
    const xui_point end = {last.x + last.width * 0.75f, last.y + last.height / 2};
    RUN(send_pointer(tests, WM_MOUSEMOVE, end));
    RUN(send_pointer(tests, WM_LBUTTONUP, end));
    VERIFY(GetFocus() == editor && xui_focused_widget(demo->ui) != demo->view.transcript,
        "Selecting transcript text must leave focus in the editor");
    RUN(verify_rounded_chat_menu(tests, TEST_MENU_TRANSCRIPT));
    VERIFY(test_editor_shortcut(tests, XUI_MOD_CONTROL, 'C', 0) && demo->test_copied_text && strlen(demo->test_copied_text) == expected_length &&
        memcmp(expected, demo->test_copied_text, expected_length) == 0,
        "The copy shortcut did not return the selected transcript text");
    return true;
}

static bool test_editor_shortcut(test_run *tests, unsigned modifiers, WPARAM key, LPARAM flags)
{
    BYTE original[256] = {0}, keys[256] = {0};
    VERIFY(GetKeyboardState(original), "Could not read the test keyboard state");
    if (modifiers & XUI_MOD_CONTROL) keys[VK_CONTROL] = 0x80;
    if (modifiers & XUI_MOD_SHIFT) keys[VK_SHIFT] = 0x80;
    VERIFY(SetKeyboardState(keys), "Could not set the test keyboard state");
    const MSG message = {.hwnd = tests->state->controls.items[CODUA_EDITOR], .message = WM_KEYDOWN, .wParam = key, .lParam = flags};
    const bool handled = dispatch_chat_shortcut(tests, &message);
    VERIFY(SetKeyboardState(original), "Could not restore the test keyboard state");
    return handled;
}

static bool verify_workspace(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    // The offline Lua fixture supplies a session rooted outside the executable's working directory.
    const wchar_t *current = keep(tests, xui_win32_workspace_absolute(NULL), free);
    const DWORD fixture = GetFileAttributesW(workspace_path(tests, L"fixture.json"));
    VERIFY(current && wcscmp(demo->workspace_root, current) != 0 &&
        fixture != INVALID_FILE_ATTRIBUTES && !(fixture & FILE_ATTRIBUTE_DIRECTORY),
        "The workspace must follow the session");
    const wchar_t * folder = workspace_path(tests, L"工作区测试");
    const wchar_t *file = keep(tests, xui_win32_workspace_join(folder, L"测试 文件.txt"), free);
    VERIFY(file && CreateDirectoryW(folder, NULL), "Could not create the workspace test directory");
    track_workspace_fixture(tests, folder, file);
    demo->inspector = XUI_INSPECTOR_WORKSPACE;
    xui_win32_demo_layout_window(demo);
    RUN(refresh_workspace(tests));
    const HTREEITEM root = TreeView_GetRoot(demo->controls.tree);
    bool directory = false;
    VERIFY(root && xui_win32_workspace_entry(demo->workspace, 1, &directory, NULL) && directory &&
        !TreeView_GetChild(demo->controls.tree, root),
        "Directories must appear first and load lazily");
    VERIFY(xui_write_file_atomic(file, NULL, 0), "Could not create the workspace test file");
    RUN(activate_inspector_item(tests, root, false));
    HTREEITEM child = TreeView_GetChild(demo->controls.tree, root);
    VERIFY(child != NULL, "Expanding must load the directory entries");
    VERIFY(!(GetWindowLongW(demo->controls.action, GWL_STYLE) & WS_VISIBLE) && test_editor_shortcut(tests, 0, VK_F5, 0),
        "The workspace must refresh via F5 without a toolbar button");
    const HTREEITEM refreshed_root = TreeView_GetRoot(demo->controls.tree);
    child = TreeView_GetChild(demo->controls.tree, refreshed_root);
    VERIFY(child && (TreeView_GetItemState(demo->controls.tree, refreshed_root, TVIS_EXPANDED) & TVIS_EXPANDED),
        "Refreshing must preserve expanded directories");
    const HWND editor = demo->controls.items[CODUA_EDITOR];
    SetWindowTextW(editor, L"查阅");
    TreeView_SelectItem(demo->controls.tree, child);
    NMTVKEYDOWN key = {0};
    key.hdr.hwndFrom = demo->controls.tree;
    key.hdr.code = TVN_KEYDOWN;
    key.wVKey = VK_RETURN;
    SendMessageW(demo->host.window, WM_NOTIFY, 0, (LPARAM)(&key));
    VERIFY(wcscmp(control_text(tests, editor), L"查阅 @\"工作区测试/测试 文件.txt\" ") == 0 && GetFocus() == editor,
        "The workspace reference must append to the input and focus it");
    SetFocus(demo->controls.tree);
    RUN(activate_inspector_item(tests, child, true));
    MSG deferred = {0};
    VERIFY(PeekMessageW(&deferred, demo->host.window, XUI_WIN32_FOCUS_COMPOSER, XUI_WIN32_FOCUS_COMPOSER, PM_REMOVE),
        "Mouse activation must defer editor focus until the tree handles the click");
    DispatchMessageW(&deferred);
    VERIFY(GetFocus() == editor, "Clicking a workspace file must return keyboard focus to the editor");
    const wchar_t * contents = control_text(tests, editor);
    const codua_chat_theme previous_theme = demo->controls.theme;
    const codua_chat_theme theme_values[] = {CODUA_THEME_DARK, CODUA_THEME_LIGHT, CODUA_THEME_CLASSIC};
    for (size_t theme_index = 0; theme_index < COUNT(theme_values); ++theme_index) {
        const codua_chat_theme theme = theme_values[theme_index];
        RUN(apply_chat_theme(tests, theme));
        RECT area = {0}, row = {0}, label = {0}, folder = {0};
        VERIFY(GetClientRect(demo->controls.tree, &area) && TreeView_GetItemRect(demo->controls.tree, child, &row, FALSE) &&
            TreeView_GetItemRect(demo->controls.tree, child, &label, TRUE) &&
            TreeView_GetItemRect(demo->controls.tree, refreshed_root, &folder, TRUE),
            "Could not read the inspector row bounds");
        test_surface drawing = {0};
        VERIFY(open_surface(&drawing, demo->controls.tree, area.right, area.bottom),
            "Could not create the inspector drawing surface");
        const HDC surface = drawing.dc;
        SendMessageW(demo->controls.tree, WM_PRINTCLIENT, (WPARAM)(surface), PRF_CLIENT | PRF_ERASEBKGND);
        const COLORREF selected = GetPixel(surface, area.right - 8, (row.top + row.bottom) / 2);
        const COLORREF background = GetPixel(surface, area.right - 8, area.bottom - 8);
        bool has_ink = false, has_color_fringes = false;
        bool has_folder_icon = false, file_has_folder_icon = false;
        const int icon_width = MulDiv(XUI_FOLDER_ICON_WIDTH + 5, GetDpiForWindow(demo->host.window), 96);
        if (theme == CODUA_THEME_CLASSIC) {
            has_folder_icon = has_folder_fill(surface, folder, icon_width);
            file_has_folder_icon = has_folder_fill(surface, label, icon_width);
        }
        if (theme == CODUA_THEME_CLASSIC) {
            for (LONG y = label.top; y < label.bottom; ++y) {
                for (LONG x = label.left; x < min_long(label.right, area.right); ++x) {
                    const COLORREF pixel = GetPixel(surface, x, y);
                    has_ink |= GetRValue(pixel) < 160;
                    has_color_fringes |= abs(GetRValue(pixel) - GetGValue(pixel)) > 4 ||
                        abs(GetGValue(pixel) - GetBValue(pixel)) > 4;
                }
            }
        }
        close_surface(&drawing);
        const codua_chat_palette colors = *codua_chat_colors(theme);
        VERIFY(background == xui_win32_color(colors.sidebar) && selected == xui_win32_color(colors.theme.tree.selected),
            "The inspector background and selected row must match the history palette");
        if (theme == CODUA_THEME_CLASSIC) {
            VERIFY(has_ink && !has_color_fringes, "Inspector text must render without ClearType color fringes");
            VERIFY(has_folder_icon && !file_has_folder_icon,
                "The workspace tree must paint the history folder icon on directories only");
        }
    }
    RUN(apply_chat_theme(tests, previous_theme));
    SendMessageW(demo->controls.close, BM_CLICK, 0, 0);
    VERIFY(demo->inspector == XUI_INSPECTOR_CLOSED && !(GetWindowLongW(demo->controls.tree, GWL_STYLE) & WS_VISIBLE) &&
        !(GetWindowLongW(demo->controls.close, GWL_STYLE) & WS_VISIBLE) &&
        wcscmp(control_text(tests, editor), contents) == 0 && GetFocus() == editor,
        "Closing the inspector must hide it and leave the draft focused");
    SetWindowTextW(editor, L"");
    return true;
}

static bool answer_history_delete_for_test(test_run *tests, bool accept)
{
    xui_win32_demo_state *demo = tests->state;
    const UINT_PTR timer = accept ? 4 : DEFAULT_DELETE_ANSWER;
    VERIFY(SetTimer(demo->host.window, timer, USER_TIMER_MINIMUM, answer_delete) != 0, "Could not time the conversation deletion dialog test");
    const bool confirmed = confirm_history_delete(tests);
    KillTimer(demo->host.window, timer);
    return confirmed;
}

static bool advance_test_tools(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    const xui_win32_settings_reply tools = SETTINGS(L"tools");
    if (tools.count <= 2 || wcscmp(tools.fields[1], L"ready") != 0) {
        VERIFY(GetTickCount64() < demo->test_tools_deadline, "The MCP fixture did not finish connecting");
        return true;
    }
    if (demo->test_tools_phase == 1) {
        VERIFY(settings_contains(tools, L"mcp__fixture_project__inspect"),
            "The tool catalog must show tools discovered over HTTP");
        const xui_win32_settings_reply removed = SETTINGS(L"mcp-delete", L"fixture_user");
        VERIFY(!!removed.count && wcscmp(removed.fields[0], L"ok") == 0, "Could not remove the user MCP server");
        demo->test_tools_phase = 2;
        demo->test_tools_deadline = GetTickCount64() + 3000;
        return true;
    }
    VERIFY(!settings_contains(tools, L"fixture_user"),
        "The deleted user MCP server must be absent");
    demo->test_tools_phase = 0;
    const xui_win32_inspector_page panel_values[] = {XUI_INSPECTOR_MODELS, XUI_INSPECTOR_TOOLS, XUI_INSPECTOR_LOGS};
    for (size_t panel_index = 0; panel_index < COUNT(panel_values); ++panel_index) {
        const xui_win32_inspector_page panel = panel_values[panel_index];
        RUN(set_inspector(tests, panel));
        VERIFY((GetWindowLongW(demo->controls.close, GWL_STYLE) & WS_VISIBLE) && wcscmp(control_text(tests, demo->controls.close), L"×") == 0,
            "Each inspector panel must show an X close button");
        const bool show_action = (GetWindowLongW(demo->controls.action, GWL_STYLE) & WS_VISIBLE) != 0;
        VERIFY(show_action == (panel != XUI_INSPECTOR_MODELS),
            "Only the MCP and API panels should show a secondary action");
        SendMessageW(demo->controls.close, BM_CLICK, 0, 0);
        VERIFY(demo->inspector == XUI_INSPECTOR_CLOSED && !(GetWindowLongW(demo->controls.close, GWL_STYLE) & WS_VISIBLE),
            "Each inspector panel must close via its button");
    }
    VERIFY(SendMessageW(demo->controls.items[CODUA_MODELS], CB_SETCURSEL, 1, 0) == 1, "Could not select the second model");
    const HWND editor = demo->controls.items[CODUA_EDITOR];
    SetWindowTextW(editor, L"");
    VERIFY(!test_editor_shortcut(tests, 0, VK_RETURN, 0), "Plain Enter must pass through to the editor");
    SendMessageW(editor, WM_CHAR, L'\r', 0);
    VERIFY(wcscmp(control_text(tests, editor), L"\r\n") == 0, "Plain Enter must insert a newline");
    SetWindowTextW(editor, L"继续聊天测试");
    VERIFY(!test_editor_shortcut(tests, XUI_MOD_CONTROL | XUI_MOD_SHIFT, VK_RETURN, 0), "Shortcut modifiers must match exactly");
    SendMessageW(editor, WM_IME_STARTCOMPOSITION, 0, 0);
    VERIFY(!test_editor_shortcut(tests, XUI_MOD_CONTROL, VK_RETURN, 0), "Ctrl+Enter must reach the IME during composition");
    SendMessageW(editor, WM_IME_ENDCOMPOSITION, 0, 0);
    VERIFY(!test_editor_shortcut(tests, XUI_MOD_CONTROL, VK_PROCESSKEY, 0), "IME-owned keys must pass through");
    VERIFY(test_editor_shortcut(tests, XUI_MOD_CONTROL, VK_RETURN, 1L << 30) &&
        codua_chat_get_state(demo->session).send == CODUA_CHAT_SEND_READY,
        "Holding Enter must not send a message");
    VERIFY(test_editor_shortcut(tests, XUI_MOD_CONTROL, VK_RETURN, 0), "Ctrl+Enter was not recognized");
    VERIFY(codua_chat_get_state(demo->session).send == CODUA_CHAT_SEND_STOP, "Composer did not submit the message");
    return true;
}

static bool verify_history_preview(test_run *tests, const codua_chat_reply reply)
{
    xui_win32_demo_state *demo = tests->state;
    if (demo->conversation_test) {
        const codua_chat_reply_kind kind = reply.kind;
        const char *status = reply.status;
        const codua_chat_state state = codua_chat_get_state(demo->session);
        if (demo->test_chat_stage == 0) {
            ++demo->test_chat_stage;
            const UINT dpi = GetDpiForWindow(demo->host.window);
            const UINT test_dpi_values[] = {96u, 120u, dpi};
            for (size_t test_dpi_index = 0; test_dpi_index < COUNT(test_dpi_values); ++test_dpi_index) {
                const UINT test_dpi = test_dpi_values[test_dpi_index];
                VERIFY(update_controls_font(tests, test_dpi), "Could not update the chat control font");
                const codua_chat_control control_values[] = {CODUA_EDITOR, CODUA_SEARCH, CODUA_MODELS};
                for (size_t control_index = 0; control_index < COUNT(control_values); ++control_index) {
                    const codua_chat_control control = control_values[control_index];
                    const HFONT font = (HFONT)(SendMessageW(demo->controls.items[control], WM_GETFONT, 0, 0));
                    LOGFONTW metrics = {0};
                    VERIFY(font == demo->controls.font && GetObjectW(font, sizeof(metrics), &metrics) == sizeof(metrics) &&
                        metrics.lfHeight == -MulDiv(14, test_dpi, 96) && wcscmp(metrics.lfFaceName, L"Segoe UI") == 0,
                        "The native control font must match the current DPI and UI face");
                }
                const HFONT font = GetWindowFont(demo->controls.tree);
                LOGFONTW metrics = {0};
                VERIFY(font == demo->controls.inspector_font && GetObjectW(font, sizeof(metrics), &metrics) == sizeof(metrics) &&
                    metrics.lfHeight == -MulDiv(14, test_dpi, 96) && metrics.lfQuality == ANTIALIASED_QUALITY,
                    "The inspector font must keep grayscale antialiasing at each DPI");
            }
            xui_win32_demo_layout_window(demo);
            RUN(apply_chat_theme(tests, CODUA_THEME_CLASSIC));
            VERIFY(!demo->welcome_visible, "The classic layout must display existing conversations");
            RUN(verify_rounded_chat_menu(tests, TEST_MENU_ACTIONS));
            RUN(verify_transcript_copy(tests, reply));
            RUN(verify_workspace(tests));
            const xui_win32_settings_reply catalog = SETTINGS(L"models", L"2");
            VERIFY(catalog.count == 6 && wcscmp(catalog.fields[0], L"ok") == 0 && wcscmp(catalog.fields[1], L"2") == 0 && wcscmp(catalog.fields[4], L"离线模型") == 0,
                "The settings catalog must retain model order and selection");
            const xui_win32_settings_reply profile = SETTINGS(L"model-read", L"2");
            VERIFY(profile.count == 11 && wcscmp(profile.fields[3], L"second") == 0 && wcscmp(profile.fields[10], L"1") == 0 &&
                !settings_contains(profile, L"offline"),
                "Model inspection must indicate credential status without returning the token");
            const xui_win32_settings_reply added = SETTINGS(L"model-add", L"", L"测试模型",
                L"http://127.0.0.1/v1", L"fixture", L"openai", L"test-only-key", L"", L"2");
            VERIFY(added.count == 8 && wcscmp(added.fields[1], L"3") == 0 && wcscmp(added.fields[6], L"测试模型") == 0, "Could not add a local model");
            const xui_win32_settings_reply edited = SETTINGS(L"model-save", added.fields[7], L"改名",
                L"http://127.0.0.1/v1", L"fixture", L"openai", L"", L"", L"2");
            VERIFY(edited.count == 8 && wcscmp(edited.fields[1], L"2") == 0 && wcscmp(edited.fields[6], L"改名") == 0, "Could not edit the local model");
            const xui_win32_settings_reply deleted = SETTINGS(L"model-delete", added.fields[7],
                L"", L"", L"", L"", L"", L"", L"2");
            VERIFY(settings_equal(deleted, catalog), "Deleting the local model must preserve the active selection");
            const xui_win32_settings_reply tools = SETTINGS(L"tools");
            VERIFY(!!tools.count && wcscmp(tools.fields[0], L"ok") == 0 &&
                settings_contains(tools, L"Read") &&
                settings_contains(tools, L"fixture_project"),
                "The tools panel must list built-in tools and project MCP servers");
            const xui_win32_settings_reply project = SETTINGS(L"mcp-read", L"fixture_project");
            VERIFY(project.count == 7 && wcscmp(project.fields[5], L"project") == 0, "Could not inspect the project server");
            const xui_win32_settings_reply rejected = SETTINGS(L"mcp-delete", L"fixture_project");
            VERIFY(!!rejected.count && wcscmp(rejected.fields[0], L"error") == 0,
                "Project MCP configuration must remain workspace-owned");
            const xui_win32_settings_reply mcp = SETTINGS(L"mcp-save", L"", L"fixture_user",
                L"http", project.fields[3], L"[]", L"{\"Authorization\":\"fixture-only\"}", L"2");
            VERIFY(!!mcp.count && wcscmp(mcp.fields[0], L"ok") == 0 &&
                settings_contains(mcp, L"fixture_user"), "Could not save and reload user MCP");
            const xui_win32_settings_reply user = SETTINGS(L"mcp-read", L"fixture_user");
            VERIFY(user.count == 7 && wcscmp(user.fields[5], L"user") == 0 && wcscmp(user.fields[6], L"1") == 0, "MCP settings must mask headers");
            demo->test_tools_phase = 1;
            demo->test_tools_deadline = GetTickCount64() + 3000;
            return true;
        }
        if (demo->test_chat_stage == 6) {
            ++demo->test_chat_stage;
            VERIFY(strcmp(state.current_id, "new") == 0 && strcmp(state.title, "新对话") == 0 &&
                strcmp(status, "会话已删除。") == 0 && reply.row_count == 0 && demo->welcome_visible &&
                codua_chat_history_session_count(demo->history) == 0 &&
                !*control_text(tests, demo->controls.items[CODUA_EDITOR]), "Delete must replace the conversation with an empty one");
            SetWindowTextW(demo->controls.items[CODUA_EDITOR], L"切换前的草稿");
            RUN(chat_request(tests, CODUA_CHAT_WORKSPACE, utf8_text(tests, workspace_path(tests, L"missing"))));
            return true;
        }
        if (demo->test_chat_stage == 7) {
            ++demo->test_chat_stage;
            VERIFY(strcmp(status, "无法打开所选目录。") == 0 && wcscmp(control_text(tests, demo->controls.items[CODUA_EDITOR]), L"切换前的草稿") == 0,
                "An invalid workspace must preserve the current draft");
            RUN(chat_request(tests, CODUA_CHAT_WORKSPACE, utf8_text(tests, workspace_path(tests, L"选择 工作区"))));
            return true;
        }
        if (demo->test_chat_stage == 8) {
            ++demo->test_chat_stage;
            VERIFY(kind == CODUA_CHAT_IDLE && strcmp(state.current_id, "new") == 0 &&
                !*status && reply.row_count == 0 && wcscmp(xui_win32_path_name(demo->workspace_root), L"选择 工作区") == 0 &&
                !*control_text(tests, demo->controls.items[CODUA_EDITOR]), "The selected workspace must open a fresh conversation");
            SetWindowTextW(demo->controls.items[CODUA_EDITOR], L"新增会话测试");
            SendMessageW(demo->controls.items[CODUA_SEND], BM_CLICK, 0, 0);
            VERIFY(codua_chat_get_state(demo->session).send == CODUA_CHAT_SEND_STOP,
                "Clicking Send must submit the message");
            return true;
        }
        const unsigned flags = codua_chat_history_flags(demo->history, state.current_id);
        if (demo->test_chat_stage == 1) {
            ++demo->test_chat_stage;
            RUN(verify_markdown_preview(tests, reply));
            VERIFY(demo->test_stream_seen && kind == CODUA_CHAT_SENT && strstr(status, "已停止"),
                "The streamed turn did not stop and finish correctly");
            VERIFY(!*control_text(tests, demo->controls.items[CODUA_EDITOR]), "The streamed turn did not clear the composer");
            const xui_win32_settings_reply detail = SETTINGS(L"log-read", L"2");
            VERIFY(detail.count == 4 && wcsstr(detail.fields[1], L"缓存命中 75%") &&
                wcslen(detail.fields[3]) < 7100, "Request details must include usage and a bounded preview");
            const xui_win32_settings_reply request = SETTINGS(L"log-request", L"2");
            VERIFY(request.count == 2 && wcsstr(request.fields[1], L"Authorization: ***redacted***") &&
                !wcsstr(request.fields[1], L"fixture-authorization") &&
                wcsstr(request.fields[1], L"{\"prompt\":\"中文\"}"), "Request copy data must mask credentials");
            const xui_win32_settings_reply response = SETTINGS(L"log-response", L"2");
            const wchar_t truncated[] = L"\n…[原始响应已截断]";
            VERIFY(response.count == 2 && wcslen(response.fields[1]) == 4000000 + COUNT(truncated) - 1 &&
                wcsncmp(response.fields[1], L"data: ", 6) == 0, "Response copy data must retain the capped raw body");
            const xui_win32_settings_reply cleared = SETTINGS(L"log-clear");
            const xui_win32_settings_reply empty = SETTINGS(L"logs");
            VERIFY(cleared.count == 2 && wcscmp(cleared.fields[0], L"ok") == 0 &&
                wcscmp(cleared.fields[1], L"ready") == 0 && settings_equal(cleared, empty),
                "Clearing API records must leave an empty log");
            RUN(apply_chat_theme(tests, CODUA_THEME_DARK));
            RUN(show_rename(tests, true));
            SetWindowTextW(demo->controls.items[CODUA_RENAME], L"重命名后的离线会话");
            SendMessageW(demo->host.window, WM_COMMAND, MAKEWPARAM(0, BN_CLICKED), (LPARAM)(demo->controls.items[CODUA_RENAME_SAVE]));
            return true;
        }
        if (demo->test_chat_stage == 2) {
            ++demo->test_chat_stage;
            RUN(verify_markdown_preview(tests, reply));
            VERIFY(strcmp(state.title, "重命名后的离线会话") == 0, "Rename did not update the title");
            RUN(chat_request(tests, CODUA_CHAT_PIN, NULL));
            return true;
        }
        if (demo->test_chat_stage == 3) {
            ++demo->test_chat_stage;
            VERIFY(flags & CODUA_HISTORY_PINNED, "Pin did not refresh the history catalog");
            SetWindowTextW(demo->controls.items[CODUA_SEARCH], L"missing");
            RUN(click(tests, (xui_point){120, CODUA_HISTORY_TOP + 36}));
            VERIFY(!*codua_chat_get_state(demo->session).pending_id, "An unmatched search still had an interactive row");
            SetWindowTextW(demo->controls.items[CODUA_SEARCH], L"离线");
            RUN(click(tests, (xui_point){120, CODUA_HISTORY_TOP + 36}));
            VERIFY(*codua_chat_get_state(demo->session).pending_id, "Matching conversation could not be opened");
            return true;
        }
        if (demo->test_chat_stage == 4) {
            ++demo->test_chat_stage;
            SetWindowTextW(demo->controls.items[CODUA_SEARCH], L"");
            SetWindowTextW(demo->controls.items[CODUA_EDITOR], L"删除前的草稿");
            RUN(answer_history_delete_for_test(tests, false));
            VERIFY(!*codua_chat_get_state(demo->session).pending_id &&
                wcscmp(control_text(tests, demo->controls.items[CODUA_EDITOR]), L"删除前的草稿") == 0,
                "Cancel must be the default and preserve the draft without requesting deletion");
            RUN(answer_history_delete_for_test(tests, true));
            return true;
        }
        if (demo->test_chat_stage == 5) {
            ++demo->test_chat_stage;
            VERIFY(flags & CODUA_HISTORY_PINNED && strcmp(status, "会话删除失败。") == 0 && reply.row_count > 0 &&
                wcscmp(control_text(tests, demo->controls.items[CODUA_EDITOR]), L"删除前的草稿") == 0, "A failed delete must keep the conversation and draft");
            RUN(answer_history_delete_for_test(tests, true));
            return true;
        }
        VERIFY(kind == CODUA_CHAT_SENT && strcmp(state.current_id, "new") != 0 &&
            (flags & CODUA_HISTORY_SESSION) && codua_chat_history_session_count(demo->history) == 1,
            "The new conversation did not enter the live history catalog");
    } else {
        const test_pixels pixels = capture(tests);
        xui_rect bounds;
        VERIFY(xui_get_visible_bounds(demo->ui, demo->view.transcript, &bounds),
            "Read the visible conversation viewport");
        const uint32_t user_text = rgb(demo->controls.colors.user_text);
        const uint32_t assistant_text = rgb(demo->controls.colors.theme.tree.text);
        unsigned text_pixels = 0;
        for (float y = bounds.y; y < bounds.y + fminf(bounds.height, 96) && text_pixels <= 20; ++y) {
            for (float x = bounds.x; x < bounds.x + bounds.width; ++x) {
                const uint32_t color = pixel_at(tests, pixels, (xui_point){x, y});
                text_pixels += color == user_text || color == assistant_text;
            }
        }
        VERIFY(text_pixels > 20, "Conversation text was not rendered");
    }
    demo->host.test_passed = true;
    if (!demo->embedded) {
        puts("XUI_PREVIEW_READY");
        fflush(stdout);
    }
    PostMessageW(demo->host.window, WM_CLOSE, 0, 0);
    return true;
}

static bool send_wheel(test_run *tests, xui_point position, int delta)
{
    xui_win32_demo_state *demo = tests->state;
    const float scale = window_dpi(tests) / 96.0f;
    POINT point = {lround(position.x * scale), lround(position.y * scale)};
    VERIFY(ClientToScreen(demo->host.window, &point), "Convert wheel coordinates");
    SendMessageW(demo->host.window, WM_MOUSEWHEEL, MAKEWPARAM(0, (short)(delta)),
        MAKELPARAM(point.x, point.y));
    VERIFY(!demo->host.failed, "Wheel message failed");
    return true;
}

static bool run_tree_self_test(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    const xui_tree_style tree_style = xui_default_tree_style();
    const xui_point planning_disclosure = {364, 108};
    const xui_point third_row = {440, 132};
    const xui_point selected_pixel = {612, 126};
    const xui_point top_row = {440, 84};
    const xui_point bottom_row = {440, 252};

    RUN(click(tests, third_row));
    VERIFY(selected_node_is(tests, "debug") && demo->selections == 1, "A collapsed branch exposed its children");

    RUN(send_pointer(tests, WM_LBUTTONDOWN, planning_disclosure));
    RUN(send_pointer(tests, WM_LBUTTONUP, (xui_point){400, planning_disclosure.y}));
    VERIFY(selected_node_is(tests, "debug") && demo->selections == 1, "A drag from disclosure selected a node");
    RUN(click(tests, planning_disclosure));
    VERIFY(demo->selections == 1, "Expanding a node emitted a selection");
    RUN(click(tests, third_row));
    VERIFY(selected_node_is(tests, "requirements") && demo->selections == 2, "Expanded node did not select its child");
    VERIFY(capture_pixel(tests, selected_pixel) == rgb(tree_style.selected), "Selection highlight was not rendered");

    RUN(click(tests, planning_disclosure));
    VERIFY(demo->selections == 2 && capture_pixel(tests, selected_pixel) == rgb(tree_style.background),
        "Collapsing a branch left its child's highlight visible");

    RUN(send_wheel(tests, (xui_point){312, 108}, -WHEEL_DELTA * 20));
    RUN(click(tests, top_row));
    VERIFY(selected_node_is(tests, "work"), "Wheel outside the tree scrolled it");
    RUN(send_wheel(tests, top_row, -WHEEL_DELTA * 20));
    RUN(click(tests, bottom_row));
    VERIFY(selected_node_is(tests, "personal"), "Wheel did not reach the last visible root");

    RUN(click(tests, (xui_point){348, bottom_row.y}));
    RUN(send_wheel(tests, bottom_row, -WHEEL_DELTA * 20));
    RUN(click(tests, bottom_row));
    VERIFY(selected_node_is(tests, "reading"), "Wheel did not reach the last expanded child");
    RUN(click(tests, (xui_point){348, 204}));
    RUN(click(tests, bottom_row));
    VERIFY(selected_node_is(tests, "personal"), "Collapsing a scrolled branch did not clamp the scroll position");
    RUN(send_wheel(tests, top_row, WHEEL_DELTA * 20));
    RUN(click(tests, top_row));
    VERIFY(selected_node_is(tests, "work"), "Wheel did not return to the first row");

    const int selections_before_scroll = demo->selections;
    RUN(send_pointer(tests, WM_LBUTTONDOWN, (xui_point){626, 90}));
    VERIFY(GetCapture() == demo->host.window, "Scrollbar did not capture the pointer");
    RUN(send_pointer(tests, WM_MOUSEMOVE, (xui_point){680, 320}));
    RUN(send_pointer(tests, WM_LBUTTONUP, (xui_point){680, 320}));
    VERIFY(demo->selections == selections_before_scroll, "Dragging the scrollbar selected a row");
    RUN(click(tests, bottom_row));
    VERIFY(selected_node_is(tests, "personal"), "Dragging outside did not scroll to the last row");
    RUN(send_pointer(tests, WM_LBUTTONDOWN, (xui_point){626, 252}));
    RUN(send_pointer(tests, WM_MOUSEMOVE, (xui_point){680, 36}));
    RUN(send_pointer(tests, WM_LBUTTONUP, (xui_point){680, 36}));
    RUN(click(tests, top_row));
    VERIFY(selected_node_is(tests, "work"), "Dragging outside did not return to the first row");

    const xui_widget_id holder = checked_widget(tests, xui_add_panel(demo->ui, XUI_ROOT, (xui_rect){102, 264, 148, 24}, background));
    const xui_tree_node nodes[] = {{"first", "可见", 0, false}, {"clipped", "裁剪", 0, false}};
    checked_widget(tests, xui_add_tree(demo->ui, holder, (xui_rect){0, 0, 148, 72}, nodes, COUNT(nodes),
        select_probe_node, demo, &tree_style));
    RUN(send_wheel(tests, (xui_point){160, 296}, -WHEEL_DELTA));
    RUN(click(tests, (xui_point){160, 296}));
    VERIFY(selected_node_is(tests, "work") && capture_pixel(tests, (xui_point){108, 296}) == rgb(background),
        "A tree row escaped its parent clip");
    RUN(click(tests, (xui_point){160, 276}));
    VERIFY(selected_node_is(tests, "first"), "The visible portion of a clipped tree was not interactive");
    RUN(send_wheel(tests, (xui_point){160, 276}, -WHEEL_DELTA));
    RUN(click(tests, (xui_point){160, 276}));
    VERIFY(selected_node_is(tests, "clipped"), "The clipped viewport could not scroll to its last node");
    return true;
}

static bool run_capture_self_test(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    const xui_button_style style = xui_default_button_style();
    checked_widget(tests, xui_add_button(demo->ui, XUI_ROOT, (xui_rect){218, 230, 86, 35}, "另一个",
        count_probe_click, demo, &style));
    const xui_point first = {48, 136}, second = {240, 244};
    const int first_clicks = demo->clicks, second_clicks = demo->selections;
    RUN(send_pointer(tests, WM_LBUTTONDOWN, first));
    VERIFY(GetCapture() == demo->host.window, "Win32 did not capture the press");
    RUN(send_pointer(tests, WM_MOUSEMOVE, second));
    RUN(send_pointer(tests, WM_LBUTTONUP, second));
    VERIFY(demo->clicks == first_clicks && demo->selections == second_clicks && GetCapture() != demo->host.window,
        "Releasing over another button activated a button or kept capture");
    RUN(send_pointer(tests, WM_LBUTTONDOWN, first));
    SendMessageW(demo->host.window, WM_CANCELMODE, 0, 0);
    RUN(send_pointer(tests, WM_LBUTTONUP, first));
    VERIFY(demo->clicks == first_clicks && GetCapture() != demo->host.window, "Cancelled press activated a button");
    RUN(click(tests, second));
    VERIFY(demo->selections == second_clicks + 1, "The other button did not accept a new click");
    return true;
}

static bool run_input_self_test(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    RUN(click(tests, (xui_point){440, 84}));
    const int before = demo->selections;
    const WPARAM key_values[] = {VK_HOME, VK_RIGHT, VK_RIGHT, VK_RIGHT, VK_RETURN};
    for (size_t key_index = 0; key_index < COUNT(key_values); ++key_index) {
        const WPARAM key = key_values[key_index];
        SendMessageW(demo->host.window, WM_KEYDOWN, key, 0);
        SendMessageW(demo->host.window, WM_KEYUP, key, 0);
    }
    VERIFY(demo->selections == before + 1 && selected_node_is(tests, "requirements"),
        "Win32 keyboard events did not expand and select the tree row");
    SendMessageW(demo->host.window, WM_KEYDOWN, VK_RETURN, 1L << 30);
    VERIFY(demo->selections == before + 1, "Repeated Enter selected a tree row again");

    char committed[8] = {0};
    xui_ui *const ui = demo->ui;
    VERIFY(xui_set_input_handler(ui, demo->counter, record_probe_text, committed), "Could not install the UTF-8 input probe");
    const bool focused = xui_focus(ui, demo->counter);
    if (focused) {
        SendMessageW(demo->host.window, WM_CHAR, 0x4f60, 0);
        SendMessageW(demo->host.window, WM_CHAR, 0xd83d, 0);
        SendMessageW(demo->host.window, WM_CHAR, 0xde00, 0);
    }
    xui_set_input_handler(ui, demo->counter, NULL, NULL);
    VERIFY(focused, "Could not focus the UTF-8 input probe");
    VERIFY(strcmp(committed, "你😀") == 0, "Committed Win32 Unicode text was not delivered as UTF-8");
    VERIFY(!demo->host.failed, "A translated input message failed");
    return true;
}

static bool verify_swap_target_retry(test_run *tests)
{
    xui_chat_error error = {0};
    VERIFY(xui_win32_host_verify_swap_retry(&tests->state->host, &error), error.message);
    VERIFY(draw_frame(tests, false), "Restore the window's swap chain viewport");
    return true;
}

static bool draw_frame(test_run *tests, bool present)
{
    bool rendered = false;
    xui_chat_error error = {0};
    record_check(tests, xui_win32_demo_draw_frame(tests->state, present, &rendered, &error), error.message);
    return rendered;
}

static test_pixels capture(test_run *tests)
{
    xui_win32_demo_state *demo = tests->state;
    if (!record_check(tests, draw_frame(tests, false), "Test window has an empty client area"))
        return (test_pixels){0};
    UINT width, height;
    uint32_t *pixels;
    if (!check(tests, xui_d3d11_readback((IDXGISwapChain *)demo->host.swap_chain, &pixels, &width, &height),
            "Read rendered pixels")) return (test_pixels){0};
    return (test_pixels){width, height, demo->dpi / 96.0f, keep(tests, pixels, free)};
}


static bool edit_palette(test_run *tests, const wchar_t *key, UINT_PTR action)
{
    xui_win32_demo_state *demo = tests->state;
    VERIFY(SetTimer(demo->host.window, action, USER_TIMER_MINIMUM, answer_palette) != 0,
        "Could not time the personal palette dialog test");
    xui_chat_error error = {0};
    const bool edited = xui_win32_demo_edit_palette(demo, key, &error);
    KillTimer(demo->host.window, action);
    VERIFY(edited, error.message);
    return true;
}

static uint32_t capture_pixel(test_run *tests, xui_point point)
{
    return pixel_at(tests, capture(tests), point);
}

static bool check_preview(void *context, const codua_chat_reply *reply, bool streaming, xui_chat_error *error)
{
    test_run tests = {.state = context, .error = error};
    bool passed = streaming ? verify_stream_preview(&tests, *reply)
                            : verify_history_preview(&tests, *reply);
    return finish_test(&tests, passed);
}

static bool check_tools(void *context, xui_chat_error *error)
{
    test_run tests = {.state = context, .error = error};
    bool passed = advance_test_tools(&tests);
    return finish_test(&tests, passed);
}

static bool check_menu(void *context, HWND popup, xui_chat_error *error)
{
    test_run tests = {.state = context, .error = error};
    RECT bounds = {0};
    if (!record_check(&tests, GetWindowRect(popup, &bounds), "Could not inspect the chat menu")) return false;
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    tests.state->rounded_menu_verified = region && GetWindowRgn(popup, region) == COMPLEXREGION &&
        !PtInRegion(region, 0, 0) && PtInRegion(region, (bounds.right - bounds.left) / 2, 0);
    if (region) DeleteObject(region);
    bool passed = verify_popup_outline(&tests, popup, bounds);
    return finish_test(&tests, passed);
}

void xui_win32_demo_tests_attach(xui_win32_demo_state *state)
{
    state->checks = (xui_win32_demo_checks){state, check_preview, check_tools, check_menu};
}

bool xui_win32_demo_tests_run(xui_win32_demo_state *state, bool history, xui_chat_error *error)
{
    test_run tests = {.state = state, .error = error};
    bool passed = history ? start_history_self_test(&tests) : run_self_test(&tests);
    return finish_test(&tests, passed);
}
