#include "win32_settings.h"
#include "utils.h"

#include <winhttp.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef struct {
    char *data;
    size_t size;
} bytes;

static bool encode_fields(const wchar_t *const *fields, size_t count, bytes *out)
{
    size_t size = count ? count - 1 : 0;
    for (size_t i = 0; i < count; ++i) {
        size_t length;
        if (xui_utf16_to_utf8(fields[i], wcslen(fields[i]), NULL, 0, &length) ||
            length > SIZE_MAX - size) return false;
        size += length;
    }
    char *data = malloc(size ? size : 1);
    if (!data) return false;
    size_t offset = 0;
    for (size_t i = 0; i < count; ++i) {
        if (i) data[offset++] = '\0';
        size_t length;
        if (xui_utf16_to_utf8(fields[i], wcslen(fields[i]), data + offset, size - offset, &length)) {
            free(data);
            return false;
        }
        offset += length;
    }
    *out = (bytes){data, size};
    return true;
}

void xui_win32_settings_dispose(xui_win32_settings_reply *reply)
{
    for (size_t i = 0; i < reply->count; ++i) free(reply->fields[i]);
    free(reply->fields);
    *reply = (xui_win32_settings_reply){0};
}

static bool decode_fields(const bytes *response, xui_win32_settings_reply *reply)
{
    const char *data = response->data ? response->data : "";
    size_t count = 1;
    for (size_t i = 0; i < response->size; ++i) count += data[i] == '\0';
    if (count > SIZE_MAX / sizeof(*reply->fields)) return false;
    reply->fields = calloc(count, sizeof(*reply->fields));
    if (!reply->fields) return false;
    size_t start = 0;
    for (size_t i = 0; i <= response->size; ++i) {
        if (i != response->size && data[i] != '\0') continue;
        size_t units;
        if (xui_utf8_to_utf16(data + start, i - start, NULL, 0, &units) ||
            units >= SIZE_MAX / sizeof(wchar_t)) return false;
        wchar_t *field = malloc((units + 1) * sizeof(*field));
        if (!field) return false;
        reply->fields[reply->count++] = field;
        if (xui_utf8_to_utf16(data + start, i - start, field, units, &units)) return false;
        field[units] = L'\0';
        start = i + 1;
    }
    return true;
}

static bool collect_response(void *context, const char *data, size_t size)
{
    bytes *response = context;
    char *copy = size ? malloc(size) : NULL;
    if (size && !copy) return false;
    if (size) memcpy(copy, data, size);
    free(response->data);
    *response = (bytes){copy, size};
    return true;
}

static bool request_http(INTERNET_PORT port, const wchar_t *route, const bytes *body, bytes *response)
{
    if (body->size > MAXDWORD) return false;
    HINTERNET connection = NULL, request = NULL;
    HINTERNET session = WinHttpOpen(L"Codua xui", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    bool ok = false;
    if (!session || !WinHttpSetTimeouts(session, 1500, 1500, 1500, 1500)) goto done;
    connection = WinHttpConnect(session, L"127.0.0.1", port, 0);
    if (!connection) goto done;
    request = WinHttpOpenRequest(connection, L"POST", route, NULL,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!request) goto done;
    DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    DWORD size = (DWORD)body->size;
    if (!WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
        !WinHttpSendRequest(request, L"Content-Type: application/octet-stream\r\nX-Codua-Xui: 1",
            (DWORD)-1, body->data, size, size, 0) ||
        !WinHttpReceiveResponse(request, NULL)) goto done;
    DWORD status = 0, status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX) ||
        status != 200) goto done;
    const size_t limit = 16 * 1024 * 1024;
    size_t capacity = 0;
    char buffer[16384];
    DWORD read;
    do {
        if (!WinHttpReadData(request, buffer, sizeof(buffer), &read) || read > limit - response->size) goto done;
        if (!read) break;
        size_t needed = response->size + read;
        if (needed > capacity) {
            size_t next = capacity ? capacity * 2 : sizeof(buffer);
            if (next < needed) next = needed;
            char *grown = realloc(response->data, next);
            if (!grown) goto done;
            response->data = grown;
            capacity = next;
        }
        memcpy(response->data + response->size, buffer, read);
        response->size = needed;
    } while (read);
    ok = true;

done:
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    if (session) WinHttpCloseHandle(session);
    return ok;
}

bool xui_win32_settings_request(unsigned short port, const wchar_t *route,
    xui_chat_settings_fn callback, void *context, const wchar_t *const *fields, size_t count,
    xui_win32_settings_reply *reply)
{
    *reply = (xui_win32_settings_reply){0};
    bytes request = {0}, response = {0};
    if (!encode_fields(fields, count, &request)) return false;
    bool ok = callback ? callback(context, request.data, request.size, collect_response, &response)
        : request_http(port, route, &request, &response);
    if (ok) ok = decode_fields(&response, reply);
    if (!ok) xui_win32_settings_dispose(reply);
    free(response.data);
    free(request.data);
    return ok;
}

static const wchar_t settings_key[] = L"Software\\Codua\\xui";
static const wchar_t theme_value[] = L"Theme";
static const wchar_t *const palette_keys[] = {L"PaletteDark", L"PaletteLight", L"PaletteClassic"};

/* Order is part of the registry format. */
static const struct {
    const wchar_t *label;
    size_t offset;
} palette_fields[XUI_WIN32_PALETTE_FIELDS] = {
    {L"聊天背景", offsetof(codua_chat_palette, background)},
    {L"侧栏背景", offsetof(codua_chat_palette, sidebar)},
    {L"输入框背景", offsetof(codua_chat_palette, field)},
    {L"边框", offsetof(codua_chat_palette, outline)},
    {L"标题栏背景", offsetof(codua_chat_palette, title)},
    {L"主要文字", offsetof(codua_chat_palette, heading)},
    {L"发送按钮", offsetof(codua_chat_palette, send)},
    {L"发送按钮文字", offsetof(codua_chat_palette, send_text)},
    {L"用户消息气泡", offsetof(codua_chat_palette, user_bubble)},
    {L"用户消息文字", offsetof(codua_chat_palette, user_text)},
};

codua_chat_theme xui_win32_load_chat_theme(void)
{
    DWORD theme, size = sizeof(theme);
    if (RegGetValueW(HKEY_CURRENT_USER, settings_key, theme_value, RRF_RT_REG_DWORD, NULL, &theme, &size) == ERROR_SUCCESS
        && theme < CODUA_THEME_COUNT) return (codua_chat_theme)theme;
    return CODUA_THEME_CLASSIC;
}

void xui_win32_save_chat_theme(codua_chat_theme theme)
{
    DWORD value = (DWORD)theme;
    RegSetKeyValueW(HKEY_CURRENT_USER, settings_key, theme_value, REG_DWORD, &value, sizeof(value));
}

xui_win32_palette xui_win32_palette_default(void)
{
    xui_win32_palette palette;
    for (size_t i = 0; i < XUI_WIN32_PALETTE_FIELDS; ++i) palette.values[i] = XUI_WIN32_PALETTE_DEFAULT;
    return palette;
}

xui_win32_palette xui_win32_load_palette(codua_chat_theme theme, const wchar_t *key)
{
    xui_win32_palette palette;
    DWORD size = sizeof(palette.values);
    if (RegGetValueW(HKEY_CURRENT_USER, key ? key : settings_key, palette_keys[theme], RRF_RT_REG_BINARY,
            NULL, palette.values, &size) != ERROR_SUCCESS || size != sizeof(palette.values)) {
        palette = xui_win32_palette_default();
    }
    return palette;
}

bool xui_win32_palette_equal(const xui_win32_palette *left, const xui_win32_palette *right)
{
    return memcmp(left->values, right->values, sizeof(left->values)) == 0;
}

bool xui_win32_parse_palette_color(const wchar_t *text, DWORD *value)
{
    if (!*text) {
        *value = XUI_WIN32_PALETTE_DEFAULT;
        return true;
    }
    if (wcslen(text) != 7 || *text != L'#') return false;
    char digits[6];
    size_t length;
    uint32_t rgb;
    if (xui_utf16_to_utf8(text + 1, 6, digits, sizeof(digits), &length) ||
        length != sizeof(digits) || !xui_parse_hex(digits, length, &rgb)) return false;
    *value = rgb;
    return true;
}

const wchar_t *xui_win32_palette_label(size_t field)
{
    return palette_fields[field].label;
}

codua_chat_palette xui_win32_chat_palette(codua_chat_theme theme, const xui_win32_palette *palette)
{
    codua_chat_palette colors = *codua_chat_colors(theme);
    for (size_t i = 0; i < XUI_WIN32_PALETTE_FIELDS; ++i) {
        DWORD rgb = palette->values[i];
        if (rgb > 0xffffff) continue;
        size_t offset = palette_fields[i].offset;
        xui_color color = {(uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb, 255};
        memcpy((char *)&colors + offset, &color, sizeof(color));
        if (offset == offsetof(codua_chat_palette, heading)) colors.theme.tree.text = color;
        if (offset == offsetof(codua_chat_palette, send_text)) colors.theme.button.text = color;
    }
    return colors;
}

xui_win32_form_style xui_win32_settings_form_style(const codua_chat_palette *colors)
{
    return (xui_win32_form_style){colors->sidebar, colors->theme.tree.text, colors->heading, colors->outline,
        colors->theme.tree.hover, colors->theme.tree.selected, colors->theme.tree.indicator,
        {colors->sidebar, colors->sidebar, colors->outline}};
}

typedef struct {
    codua_chat_theme theme;
    const wchar_t *key;
    xui_win32_apply_palette_fn apply;
    void *context;
    xui_win32_form_field fields[XUI_WIN32_PALETTE_FIELDS];
    xui_win32_palette *overrides, previewed, defaults;
    bool resetting;
} palette_dialog;

static bool preview_palette(void *opaque, HWND dialog, bool saving)
{
    palette_dialog *state = opaque;
    if (state->resetting) return false;
    xui_win32_palette values;
    for (size_t i = 0; i < XUI_WIN32_PALETTE_FIELDS; ++i) {
        HWND edit = state->fields[i].control;
        wchar_t *text = xui_win32_read_control_text(edit);
        if (!text) goto failed;
        DWORD value;
        bool valid = xui_win32_parse_palette_color(text, &value);
        free(text);
        if (!valid) {
            if (saving) {
                MessageBoxW(dialog, L"请输入 #RRGGBB 格式的颜色，或留空使用默认值。", L"配色",
                    MB_OK | MB_ICONWARNING);
                SetFocus(edit);
                SendMessageW(edit, EM_SETSEL, 0, -1);
            }
            return false;
        }
        values.values[i] = value == state->defaults.values[i] ? XUI_WIN32_PALETTE_DEFAULT : value;
    }
    if (!xui_win32_palette_equal(&values, &state->previewed)) {
        if (!state->apply(state->context, state->theme, &values)) goto failed;
        state->previewed = values;
    }
    if (saving) {
        if (!xui_win32_palette_equal(&values, state->overrides) &&
            RegSetKeyValueW(HKEY_CURRENT_USER, state->key, palette_keys[state->theme], REG_BINARY,
                values.values, sizeof(values.values)) != ERROR_SUCCESS) {
            MessageBoxW(dialog, L"无法保存个人配色。", L"配色", MB_OK | MB_ICONERROR);
            return false;
        }
        *state->overrides = values;
    }
    return true;

failed:
    if (saving) EndDialog(dialog, -1);
    else MessageBeep(MB_ICONWARNING);
    return false;
}

static void reset_palette(void *opaque, WORD id)
{
    (void)id;
    palette_dialog *state = opaque;
    state->resetting = true;
    for (size_t i = 0; i < XUI_WIN32_PALETTE_FIELDS; ++i) {
        wchar_t text[8];
        swprintf(text, 8, L"#%06lX", (unsigned long)state->defaults.values[i]);
        SetWindowTextW(state->fields[i].control, text);
    }
    state->resetting = false;
    preview_palette(state, GetParent(state->fields[0].control), false);
}

bool xui_win32_edit_palette(HWND owner, codua_chat_theme theme, const wchar_t *key,
    const xui_win32_form_style *style, xui_win32_palette *overrides,
    xui_win32_apply_palette_fn apply, void *context)
{
    const codua_chat_palette *defaults = codua_chat_colors(theme);
    palette_dialog state = {.theme = theme, .key = key ? key : settings_key, .apply = apply,
        .context = context, .overrides = overrides, .previewed = *overrides};
    wchar_t initial[XUI_WIN32_PALETTE_FIELDS][8];
    for (size_t i = 0; i < XUI_WIN32_PALETTE_FIELDS; ++i) {
        xui_color color;
        memcpy(&color, (const char *)defaults + palette_fields[i].offset, sizeof(color));
        state.defaults.values[i] = (color.r << 16) | (color.g << 8) | color.b;
        DWORD value = overrides->values[i] <= 0xffffff ? overrides->values[i] : state.defaults.values[i];
        swprintf(initial[i], 8, L"#%06lX", (unsigned long)value);
        state.fields[i] = (xui_win32_form_field){palette_fields[i].label, initial[i], ES_AUTOHSCROLL, 27, NULL, NULL};
    }
    xui_win32_form form = {.title = L"编辑当前配色（留空使用默认）", .fields = state.fields,
        .field_count = XUI_WIN32_PALETTE_FIELDS, .accept = L"保存", .cancel = L"取消",
        .alternate = L"恢复默认配色", .context = &state, .preview = preview_palette, .accessory = reset_palette};
    if (xui_win32_form_show(owner, &form, style) == IDOK || xui_win32_palette_equal(&state.previewed, overrides)) {
        return true;
    }
    return apply(context, theme, overrides);
}
