#include "win32_inspector.h"
#include "win32_settings.h"

#include <commctrl.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

struct xui_win32_inspector {
    xui_win32_inspector_config config;
    xui_win32_settings_reply models, tools, logs;
    ULONGLONG tools_refresh_at, log_refresh_at;
};

xui_win32_inspector *xui_win32_inspector_create(const xui_win32_inspector_config *config)
{
    xui_win32_inspector *inspector = calloc(1, sizeof(*inspector));
    if (inspector) inspector->config = *config;
    return inspector;
}

static xui_win32_settings_reply request_fields(const xui_win32_inspector *inspector,
    const wchar_t *const *fields, size_t count, bool warn)
{
    xui_win32_settings_reply reply = {0};
    xui_win32_settings_request(inspector->config.port, inspector->config.route, inspector->config.settings,
        inspector->config.settings_context, fields, count, &reply);
    if (warn && (!reply.count || wcscmp(reply.fields[0], L"ok"))) {
        MessageBoxW(inspector->config.owner, reply.count > 1 ? reply.fields[1] : L"无法连接 xui 设置服务。",
            L"Codua", MB_OK | MB_ICONWARNING);
        xui_win32_settings_dispose(&reply);
    }
    return reply;
}

static void retain_reply(xui_win32_settings_reply *out, xui_win32_settings_reply *reply)
{
    xui_win32_settings_dispose(out);
    *out = *reply;
    *reply = (xui_win32_settings_reply){0};
}

static wchar_t *copy_text(const wchar_t *text)
{
    size_t size = (wcslen(text) + 1) * sizeof(wchar_t);
    wchar_t *copy = malloc(size);
    if (copy) memcpy(copy, text, size);
    return copy;
}

void xui_win32_inspector_destroy(xui_win32_inspector *inspector)
{
    if (!inspector) return;
    xui_win32_settings_dispose(&inspector->models);
    xui_win32_settings_dispose(&inspector->tools);
    xui_win32_settings_dispose(&inspector->logs);
    free(inspector);
}

void xui_win32_inspector_reset_logs(xui_win32_inspector *inspector)
{
    xui_win32_settings_dispose(&inspector->logs);
}

void xui_win32_inspector_schedule_logs(xui_win32_inspector *inspector)
{
    inspector->log_refresh_at = GetTickCount64() + 250;
}

bool xui_win32_inspector_update_model_tab(const xui_win32_inspector *inspector)
{
    wchar_t *name = xui_win32_read_control_text(inspector->config.combo);
    if (!name) return false;
    SetWindowTextW(inspector->config.model_tab, *name ? name : L"选择模型");
    InvalidateRect(inspector->config.model_tab, NULL, FALSE);
    free(name);
    return true;
}

static HTREEITEM add_item(HWND tree, HTREEITEM parent, const wchar_t *label, LPARAM token)
{
    TVINSERTSTRUCTW insert = {0};
    insert.hParent = parent;
    insert.hInsertAfter = TVI_LAST;
    insert.item.mask = TVIF_TEXT | TVIF_PARAM;
    insert.item.pszText = (wchar_t *)label;
    insert.item.lParam = token;
    return (HTREEITEM)SendMessageW(tree, TVM_INSERTITEMW, 0, (LPARAM)&insert);
}

static unsigned selected_profile(const xui_win32_inspector *inspector)
{
    LRESULT index = SendMessageW(inspector->config.combo, CB_GETCURSEL, 0, 0);
    return index == CB_ERR ? 0 : (unsigned)index + 1;
}

static const wchar_t *model_key(const xui_win32_inspector *inspector)
{
    size_t index = (size_t)selected_profile(inspector) * 2 + 1;
    return index >= 3 && index < inspector->models.count ? inspector->models.fields[index] : L"";
}

static void show_models(xui_win32_inspector *inspector, xui_win32_settings_reply *reply, bool update_combo)
{
    if (reply->count < 2 || reply->count % 2) return;
    TreeView_DeleteAllItems(inspector->config.tree);
    add_item(inspector->config.tree, TVI_ROOT, L"+ 添加模型", 1);
    if (update_combo) SendMessageW(inspector->config.combo, CB_RESETCONTENT, 0, 0);
    for (size_t i = 2; i < reply->count; i += 2) {
        add_item(inspector->config.tree, TVI_ROOT, reply->fields[i], (LPARAM)(i / 2 + 1));
        if (update_combo) SendMessageW(inspector->config.combo, CB_ADDSTRING, 0, (LPARAM)reply->fields[i]);
    }
    retain_reply(&inspector->models, reply);
    if (update_combo) {
        long selected = wcstol(inspector->models.fields[1], NULL, 10);
        SendMessageW(inspector->config.combo, CB_SETCURSEL, selected > 0 ? selected - 1 : 0, 0);
        xui_win32_inspector_update_model_tab(inspector);
    }
}

static xui_win32_form_field form_field(const wchar_t *label, const wchar_t *value, DWORD style, int height)
{
    return (xui_win32_form_field){.label = label, .value = value, .style = style, .height = height};
}

static xui_win32_form settings_form(const wchar_t *title, xui_win32_form_field *fields, size_t count)
{
    return (xui_win32_form){.title = title, .fields = fields, .field_count = count, .accept = L"保存", .cancel = L"取消"};
}

static INT_PTR show_form(const xui_win32_inspector *inspector, xui_win32_form *form)
{
    const xui_win32_form_style style = xui_win32_settings_form_style(inspector->config.palette);
    return xui_win32_form_show(inspector->config.owner, form, &style);
}

static void edit_model(xui_win32_inspector *inspector, const wchar_t *key)
{
    bool adding = !*key;
    const wchar_t *read[] = {L"model-read", key};
    xui_win32_settings_reply current = {0};
    const wchar_t *fields[11] = {L"", L"", L"", L"", L"", L"", L"", L"", L"", L"", L""};
    if (!adding) {
        current = request_fields(inspector, read, COUNT(read), true);
        if (current.count != COUNT(fields)) goto done;
        for (size_t i = 0; i < COUNT(fields); ++i) fields[i] = current.fields[i];
    }
    bool remove = wcscmp(fields[8], L"delete") == 0, restore = wcscmp(fields[8], L"restore") == 0;
    size_t units = wcslen(fields[7]) + wcslen(fields[5]) + wcslen(fields[6]) + 5;
    wchar_t *details = malloc(units * sizeof(*details));
    if (!details) goto done;
    if (adding) *details = L'\0';
    else swprintf(details, units, L"%ls · %ls %ls", fields[7], fields[5], fields[6]);
    xui_win32_form_field input[] = {
        form_field(L"显示名称", fields[1], ES_AUTOHSCROLL, 27),
        form_field(L"服务地址", fields[2], ES_AUTOHSCROLL, 27),
        form_field(L"模型名称", fields[3], ES_AUTOHSCROLL, 27),
        form_field(L"协议（空则自动）", fields[4], ES_AUTOHSCROLL, 27),
        form_field(wcscmp(fields[10], L"1") == 0 ? L"Token（已设置）" : L"Token", L"", ES_PASSWORD | ES_AUTOHSCROLL, 27),
        form_field(*fields[9] ? L"代理（空则保留）" : L"代理", L"", ES_AUTOHSCROLL, 27),
        form_field(L"来源 / 鉴权", details, ES_READONLY | ES_AUTOHSCROLL, 27),
    };
    xui_win32_form form = settings_form(adding ? L"添加模型" : L"模型配置", input, COUNT(input));
    form.alternate = remove ? L"删除模型" : restore ? L"恢复配置文件" : NULL;
    if (!adding) form.apply = L"在当前会话使用";
    INT_PTR result = show_form(inspector, &form);
    if (result == IDYES && IsWindowEnabled(inspector->config.combo)) {
        for (size_t i = 3; i < inspector->models.count; i += 2) {
            if (wcscmp(inspector->models.fields[i], key)) continue;
            SendMessageW(inspector->config.combo, CB_SETCURSEL, (i - 3) / 2, 0);
            xui_win32_inspector_update_model_tab(inspector);
            break;
        }
    } else if (result == IDOK || (result == IDRETRY &&
        MessageBoxW(inspector->config.owner, remove ? L"删除此模型配置？" : L"清除对此模型的覆盖设置？",
            L"模型设置", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)) {
        const wchar_t *operation = result == IDOK ? (adding ? L"model-add" : L"model-save")
            : (remove ? L"model-delete" : L"model-restore");
        const wchar_t *request[] = {operation, key, L"", L"", L"", L"", L"", L"", model_key(inspector)};
        if (result == IDOK) for (size_t i = 0; i < 6; ++i) request[i + 2] = input[i].result;
        xui_win32_settings_reply reply = request_fields(inspector, request, COUNT(request), true);
        show_models(inspector, &reply, true);
        xui_win32_settings_dispose(&reply);
    }
    for (size_t i = 0; i < COUNT(input); ++i) free(input[i].result);
    free(details);

done:
    xui_win32_settings_dispose(&current);
}

static void show_tools(xui_win32_inspector *inspector, xui_win32_settings_reply *reply)
{
    if (reply->count < 2 || (reply->count - 2) % 3 || wcscmp(reply->fields[0], L"ok")) {
        inspector->tools_refresh_at = 0;
        EnableWindow(inspector->config.action, TRUE);
        return;
    }
    bool connecting = wcscmp(reply->fields[1], L"connecting") == 0;
    inspector->tools_refresh_at = connecting ? GetTickCount64() + 750 : 0;
    EnableWindow(inspector->config.action, !connecting);
    SetWindowTextW(inspector->config.description, connecting ? L"正在连接 MCP 服务器…" : L"点击查看工具和服务器");
    TreeView_DeleteAllItems(inspector->config.tree);
    add_item(inspector->config.tree, TVI_ROOT, L"+ 添加 MCP 服务器", 1);
    HTREEITEM servers = add_item(inspector->config.tree, TVI_ROOT, L"MCP 服务器", 0);
    HTREEITEM builtin = add_item(inspector->config.tree, TVI_ROOT, L"内置工具", 0);
    HTREEITEM last_server = NULL;
    for (size_t i = 2; i < reply->count; i += 3) {
        const wchar_t *kind = reply->fields[i], *name = reply->fields[i + 1], *label = reply->fields[i + 2];
        if (wcscmp(kind, L"remote") == 0) {
            if (last_server) add_item(inspector->config.tree, last_server, label, 0);
        } else if (wcscmp(kind, L"builtin") == 0) {
            add_item(inspector->config.tree, builtin, name, (LPARAM)i);
        } else if (wcscmp(kind, L"mcp") == 0) {
            last_server = add_item(inspector->config.tree, servers, label, (LPARAM)i);
        } else {
            add_item(inspector->config.tree, TVI_ROOT, label, (LPARAM)i);
        }
    }
    retain_reply(&inspector->tools, reply);
    TreeView_Expand(inspector->config.tree, servers, TVE_EXPAND);
    TreeView_Expand(inspector->config.tree, builtin, TVE_EXPAND);
}

static void edit_mcp(xui_win32_inspector *inspector, const wchar_t *name)
{
    const wchar_t *fields[] = {L"ok", L"", L"http", L"", L"[]", L"user", L"0"};
    xui_win32_settings_reply current = {0};
    if (*name) {
        const wchar_t *read[] = {L"mcp-read", name};
        current = request_fields(inspector, read, COUNT(read), true);
        if (current.count != COUNT(fields)) goto done;
        for (size_t i = 0; i < COUNT(fields); ++i) fields[i] = current.fields[i];
    }
    bool project = wcscmp(fields[5], L"project") == 0;
    DWORD style = ES_AUTOHSCROLL | (project ? ES_READONLY : 0);
    xui_win32_form_field input[] = {
        form_field(L"名称", fields[1], style, 27), form_field(L"http / sse / stdio", fields[2], style, 27),
        form_field(L"服务地址或命令", fields[3], style, 27), form_field(L"命令参数 JSON", fields[4], style, 27),
        form_field(wcscmp(fields[6], L"1") == 0 ? L"变量/请求头（已配置）" : L"变量 / 请求头 JSON", L"", style, 27),
    };
    xui_win32_form form = settings_form(project ? L"项目 MCP 服务器（.mcp.json）" : L"MCP 服务器", input, COUNT(input));
    form.alternate = !project && *name ? L"删除服务器" : NULL;
    form.accept = project ? L"关闭" : L"保存并加载";
    INT_PTR result = show_form(inspector, &form);
    if (!project && (result == IDOK || (result == IDRETRY &&
        MessageBoxW(inspector->config.owner, L"删除此 MCP 服务器？", L"工具与 MCP",
            MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES))) {
        wchar_t profile[16];
        swprintf(profile, COUNT(profile), L"%u", selected_profile(inspector));
        const wchar_t *request[] = {result == IDOK ? L"mcp-save" : L"mcp-delete", name,
            L"", L"", L"", L"", L"", profile};
        if (result == IDOK) for (size_t i = 0; i < COUNT(input); ++i) request[i + 2] = input[i].result;
        xui_win32_settings_reply reply = request_fields(inspector, request, COUNT(request), true);
        show_tools(inspector, &reply);
        xui_win32_settings_dispose(&reply);
    }
    for (size_t i = 0; i < COUNT(input); ++i) free(input[i].result);

done:
    xui_win32_settings_dispose(&current);
}

static void inspect_tool(xui_win32_inspector *inspector, const wchar_t *kind,
    const wchar_t *name, const wchar_t *text)
{
    if (wcscmp(kind, L"mcp") == 0) {
        edit_mcp(inspector, name);
        return;
    }
    const DWORD style = ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL;
    xui_win32_form_field field = form_field(L"详情", text, style, 240);
    xui_win32_form form = settings_form(*name ? name : L"MCP 配置", &field, 1);
    form.accept = L"关闭";
    show_form(inspector, &form);
}

static bool same_fields(const xui_win32_settings_reply *left, const xui_win32_settings_reply *right)
{
    if (left->count != right->count) return false;
    for (size_t i = 0; i < left->count; ++i) {
        if (wcscmp(left->fields[i], right->fields[i])) return false;
    }
    return true;
}

static void show_logs(xui_win32_inspector *inspector, xui_win32_settings_reply *reply, bool waiting)
{
    if (reply->count < 2 || reply->count % 2 || wcscmp(reply->fields[0], L"ok")) {
        inspector->log_refresh_at = waiting ? GetTickCount64() + 800 : 0;
        SetWindowTextW(inspector->config.description, L"无法读取请求记录");
        return;
    }
    inspector->log_refresh_at = waiting || wcscmp(reply->fields[1], L"pending") == 0 ? GetTickCount64() + 800 : 0;
    SetWindowTextW(inspector->config.description, L"点击查看请求和响应");
    EnableWindow(inspector->config.action, reply->count > 2);
    if (same_fields(reply, &inspector->logs)) return;
    TreeView_DeleteAllItems(inspector->config.tree);
    for (size_t i = 2; i < reply->count; i += 2) {
        add_item(inspector->config.tree, TVI_ROOT, reply->fields[i + 1], (LPARAM)i);
    }
    if (reply->count == 2) add_item(inspector->config.tree, TVI_ROOT, L"（暂无请求记录）", 0);
    retain_reply(&inspector->logs, reply);
}

typedef struct {
    const xui_win32_inspector *inspector;
    const wchar_t *id;
} log_dialog;

static void copy_log(void *opaque, WORD button)
{
    const log_dialog *state = opaque;
    const wchar_t *read[] = {button == IDRETRY ? L"log-request" : L"log-response", state->id};
    xui_win32_settings_reply data = request_fields(state->inspector, read, COUNT(read), true);
    if (data.count == 2 && !xui_win32_write_clipboard(state->inspector->config.owner, data.fields[1])) MessageBeep(MB_ICONWARNING);
    xui_win32_settings_dispose(&data);
}

static void inspect_log(xui_win32_inspector *inspector, const wchar_t *id)
{
    const wchar_t *read[] = {L"log-read", id};
    xui_win32_settings_reply data = request_fields(inspector, read, COUNT(read), true);
    if (data.count == 4) {
        const DWORD style = ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL;
        xui_win32_form_field fields[] = {
            form_field(L"概要", data.fields[1], style, 108), form_field(L"请求预览", data.fields[2], style, 144),
            form_field(L"响应预览", data.fields[3], style, 144),
        };
        log_dialog context = {inspector, id};
        xui_win32_form form = settings_form(L"API 请求详情", fields, COUNT(fields));
        form.accept = L"关闭";
        form.alternate = L"复制请求";
        form.apply = L"复制响应";
        form.context = &context;
        form.accessory = copy_log;
        show_form(inspector, &form);
    }
    xui_win32_settings_dispose(&data);
}

static void refresh_tools(xui_win32_inspector *inspector, bool reload, bool warn)
{
    wchar_t profile[16];
    swprintf(profile, COUNT(profile), L"%u", selected_profile(inspector));
    const wchar_t *fields[] = {reload ? L"mcp-reload" : L"tools", L"", L"", L"", L"", L"", L"", profile};
    xui_win32_settings_reply reply = request_fields(inspector, fields, reload ? COUNT(fields) : 1, warn);
    show_tools(inspector, &reply);
    xui_win32_settings_dispose(&reply);
}

static void refresh_logs(xui_win32_inspector *inspector, bool clear, bool waiting)
{
    const wchar_t *fields[] = {clear ? L"log-clear" : L"logs"};
    xui_win32_settings_reply reply = request_fields(inspector, fields, COUNT(fields), clear);
    show_logs(inspector, &reply, waiting);
    xui_win32_settings_dispose(&reply);
}

void xui_win32_inspector_refresh(xui_win32_inspector *inspector, xui_win32_inspector_page page,
    bool from_button, bool waiting)
{
    switch (page) {
    case XUI_INSPECTOR_MODELS: {
        SetWindowTextW(inspector->config.title, L"模型设置");
        SetWindowTextW(inspector->config.description, L"选择模型查看或修改配置");
        const wchar_t *fields[] = {L"models", model_key(inspector)};
        xui_win32_settings_reply reply = request_fields(inspector, fields, COUNT(fields), true);
        show_models(inspector, &reply, false);
        xui_win32_settings_dispose(&reply);
        break;
    }
    case XUI_INSPECTOR_TOOLS:
        SetWindowTextW(inspector->config.action, L"重连");
        SetWindowTextW(inspector->config.title, L"工具与 MCP");
        refresh_tools(inspector, from_button, true);
        break;
    case XUI_INSPECTOR_LOGS:
        SetWindowTextW(inspector->config.action, L"清空");
        SetWindowTextW(inspector->config.title, L"API 请求记录");
        SetWindowTextW(inspector->config.description, L"点击查看请求和响应");
        if (!from_button || MessageBoxW(inspector->config.owner, L"清空本次运行的 API 请求记录？", L"API 请求记录",
                MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
            refresh_logs(inspector, from_button, waiting);
        }
        break;
    default:
        break;
    }
}

void xui_win32_inspector_activate(xui_win32_inspector *inspector, xui_win32_inspector_page page, LPARAM token)
{
    if (token <= 0) return;
    const xui_win32_settings_reply *catalog;
    size_t field;
    switch (page) {
    case XUI_INSPECTOR_MODELS:
        catalog = &inspector->models;
        field = token > 1 ? (size_t)token * 2 - 1 : 0;
        if (token == 1) edit_model(inspector, L"");
        else if (field < catalog->count) edit_model(inspector, catalog->fields[field]);
        break;
    case XUI_INSPECTOR_TOOLS:
        catalog = &inspector->tools;
        field = (size_t)token;
        if (token == 1) edit_mcp(inspector, L"");
        else if (field < catalog->count && catalog->count - field >= 3) {
            /* The modal dialog pumps timers that can refresh this catalog. */
            wchar_t *kind = copy_text(catalog->fields[field]);
            wchar_t *name = copy_text(catalog->fields[field + 1]);
            wchar_t *text = copy_text(catalog->fields[field + 2]);
            if (kind && name && text) inspect_tool(inspector, kind, name, text);
            free(text);
            free(name);
            free(kind);
        }
        break;
    case XUI_INSPECTOR_LOGS:
        catalog = &inspector->logs;
        field = (size_t)token;
        if (field < catalog->count) {
            /* The modal dialog pumps timers, which may replace the catalog. */
            wchar_t *id = copy_text(catalog->fields[field]);
            if (!id) break;
            inspect_log(inspector, id);
            free(id);
        }
        break;
    default:
        break;
    }
}

void xui_win32_inspector_poll(xui_win32_inspector *inspector, xui_win32_inspector_page page, bool waiting)
{
    ULONGLONG now = GetTickCount64();
    if (page == XUI_INSPECTOR_TOOLS && inspector->tools_refresh_at && now >= inspector->tools_refresh_at)
        refresh_tools(inspector, false, false);
    if (page == XUI_INSPECTOR_LOGS && inspector->log_refresh_at && now >= inspector->log_refresh_at)
        refresh_logs(inspector, false, waiting);
}
