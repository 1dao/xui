#include "win32_workspace.h"
#include "utils.h"
#include "workspace_directory.h"
#include "win32.h"

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef struct {
    wchar_t *relative;
    bool directory, expandable, loaded;
} workspace_entry;

typedef struct expanded_entry {
    struct expanded_entry *next;
    wchar_t *root, *relative;
} expanded_entry;

struct xui_win32_workspace {
    HWND tree;
    wchar_t *root;
    workspace_entry *entries;
    size_t count, capacity;
    expanded_entry *expanded;
    bool allocation_failed;
};

static bool path_separator(wchar_t unit)
{
    return unit == L'\\' || unit == L'/';
}

const wchar_t *xui_win32_path_name(const wchar_t *path)
{
    const wchar_t *name = path;
    for (const wchar_t *unit = path; *unit; ++unit) {
        if (path_separator(*unit)) name = unit + 1;
    }
    return name;
}

wchar_t *xui_win32_workspace_join(const wchar_t *parent, const wchar_t *name)
{
    size_t prefix = wcslen(parent), suffix = wcslen(name);
    bool separator = prefix && suffix && !path_separator(parent[prefix - 1]);
    const size_t max_units = SIZE_MAX / sizeof(wchar_t) - 1;
    if (prefix > max_units || suffix > max_units - prefix ||
        separator > max_units - prefix - suffix) return NULL;
    wchar_t *path = malloc((prefix + suffix + separator + 1) * sizeof(*path));
    if (!path) return NULL;
    memcpy(path, parent, prefix * sizeof(*path));
    if (separator) path[prefix++] = L'\\';
    memcpy(path + prefix, name, (suffix + 1) * sizeof(*path));
    return path;
}

wchar_t *xui_win32_workspace_absolute(const wchar_t *path)
{
    if (!path || !*path) path = L".";
    DWORD capacity = GetFullPathNameW(path, 0, NULL, NULL);
    while (capacity) {
#if SIZE_MAX <= UINT32_MAX
        if (capacity > SIZE_MAX / sizeof(wchar_t)) return NULL;
#endif
        wchar_t *absolute = malloc((size_t)capacity * sizeof(*absolute));
        if (!absolute) return NULL;
        DWORD length = GetFullPathNameW(path, capacity, absolute, NULL);
        if (length && length < capacity) return absolute;
        free(absolute);
        if (length <= capacity) break;
        capacity = length;
    }
    return NULL;
}

static const wchar_t *next_component(const wchar_t *path)
{
    while (*path && !path_separator(*path)) ++path;
    return path;
}

static const wchar_t *skip_separators(const wchar_t *path)
{
    while (path_separator(*path)) ++path;
    return path;
}

static size_t volume_length(const wchar_t *path)
{
    const wchar_t *root = path;
    bool unc = path[0] == L'\\' && path[1] == L'\\';
    if (unc) {
        root += 2;
        if ((root[0] == L'?' || root[0] == L'.') && root[1] == L'\\') {
            root += 2;
            unc = wcslen(root) >= 4 && CompareStringOrdinal(root, 4, L"UNC\\", 4, TRUE) == CSTR_EQUAL;
            if (unc) root += 4;
        }
    }
    if (unc) {
        const wchar_t *share = skip_separators(next_component(root));
        return *share ? (size_t)(next_component(share) - path) : 0;
    }
    const wchar_t *end = next_component(root);
    return end - root >= 2 && path_separator(*end) ? (size_t)(end - path) : 0;
}

wchar_t *xui_win32_workspace_relative(const wchar_t *path, const wchar_t *base)
{
    size_t volume = volume_length(path);
    if (!volume || volume_length(base) != volume || wcsncmp(path, base, volume)) return NULL;
    path = skip_separators(path + volume);
    base = skip_separators(base + volume);
    while (*path && *base) {
        const wchar_t *path_end = next_component(path), *base_end = next_component(base);
        size_t length = (size_t)(path_end - path);
        if (length != (size_t)(base_end - base) || wcsncmp(path, base, length)) break;
        path = skip_separators(path_end);
        base = skip_separators(base_end);
    }
    if (!*base && !*path) return xui_win32_workspace_join(L"", L".");
    size_t parents = 0;
    while (*base) {
        ++parents;
        base = skip_separators(next_component(base));
    }
    size_t length = wcslen(path);
    const size_t max_units = SIZE_MAX / sizeof(wchar_t) - 1;
    if (length > max_units || parents > (max_units - length) / 3) return NULL;
    wchar_t *relative = malloc((parents * 3 + length + 1) * sizeof(*relative));
    if (!relative) return NULL;
    wchar_t *segment = relative;
    for (size_t i = 0; i < parents; ++i) {
        memcpy(segment, L"..\\", sizeof(wchar_t) * 3);
        segment += 3;
    }
    memcpy(segment, path, (length + 1) * sizeof(*relative));
    if (!length && parents) segment[-1] = L'\0';
    return relative;
}

static void clear_entries(xui_win32_workspace *workspace)
{
    for (size_t i = 0; i < workspace->count; ++i) free(workspace->entries[i].relative);
    workspace->count = 0;
}

xui_win32_workspace *xui_win32_workspace_create(void)
{
    return calloc(1, sizeof(xui_win32_workspace));
}

void xui_win32_workspace_destroy(xui_win32_workspace *workspace)
{
    if (!workspace) return;
    clear_entries(workspace);
    free(workspace->entries);
    while (workspace->expanded) {
        expanded_entry *entry = workspace->expanded;
        workspace->expanded = entry->next;
        free(entry->root);
        free(entry->relative);
        free(entry);
    }
    free(workspace->root);
    free(workspace);
}

static expanded_entry **find_expanded(xui_win32_workspace *workspace, const wchar_t *relative)
{
    expanded_entry **link = &workspace->expanded;
    while (*link && (wcscmp((*link)->root, workspace->root) || wcscmp((*link)->relative, relative))) {
        link = &(*link)->next;
    }
    return link;
}

static void remember_expanded(xui_win32_workspace *workspace, const wchar_t *relative, bool expanded)
{
    expanded_entry **link = find_expanded(workspace, relative);
    expanded_entry *entry = *link;
    if (expanded && !entry) {
        entry = calloc(1, sizeof(*entry));
        if (!entry) {
            workspace->allocation_failed = true;
            return;
        }
        entry->root = xui_win32_workspace_join(L"", workspace->root);
        entry->relative = xui_win32_workspace_join(L"", relative);
        if (entry->root && entry->relative) {
            *link = entry;
            return;
        }
        workspace->allocation_failed = true;
    } else if (!expanded && entry) {
        *link = entry->next;
    } else {
        return;
    }
    free(entry->root);
    free(entry->relative);
    free(entry);
}

static int compare_entries(const void *a, const void *b)
{
    const workspace_directory_entry *left = a, *right = b;
    if (left->directory != right->directory) return left->directory ? -1 : 1;
    int order = CompareStringOrdinal(left->name, -1, right->name, -1, TRUE);
    if (order == CSTR_LESS_THAN) return -1;
    if (order == CSTR_GREATER_THAN) return 1;
    return wcscmp(left->name, right->name);
}

static bool add_entry(xui_win32_workspace *workspace, HTREEITEM parent, const wchar_t *relative,
    const workspace_directory_entry *entry)
{
    if (workspace->count == workspace->capacity) {
        if (workspace->capacity > SIZE_MAX / sizeof(*workspace->entries) / 2) return false;
        size_t capacity = workspace->capacity ? workspace->capacity * 2 : 16;
        workspace_entry *grown = realloc(workspace->entries, capacity * sizeof(*grown));
        if (!grown) return false;
        workspace->entries = grown;
        workspace->capacity = capacity;
    }
    wchar_t *path = xui_win32_workspace_join(relative, entry->name);
    if (!path) return false;
    bool expandable = entry->directory && !entry->link;
    workspace->entries[workspace->count++] = (workspace_entry){path, entry->directory, expandable, false};
    TVINSERTSTRUCTW insert = {0};
    insert.hParent = parent;
    insert.hInsertAfter = TVI_LAST;
    insert.item.mask = TVIF_TEXT | TVIF_CHILDREN | TVIF_PARAM | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
    insert.item.pszText = entry->name;
    insert.item.cChildren = expandable ? 1 : 0;
    insert.item.lParam = (LPARAM)workspace->count;
    insert.item.iImage = insert.item.iSelectedImage = entry->directory ? 0 : I_IMAGENONE;
    HTREEITEM item = (HTREEITEM)SendMessageW(workspace->tree, TVM_INSERTITEMW, 0, (LPARAM)&insert);
    if (item && expandable && *find_expanded(workspace, path)) {
        TreeView_Expand(workspace->tree, item, TVE_EXPAND);
    }
    return true;
}

static bool add_children(xui_win32_workspace *workspace, HTREEITEM parent, const wchar_t *relative)
{
    wchar_t *path = xui_win32_workspace_join(workspace->root, relative);
    if (!path) {
        workspace->allocation_failed = true;
        return false;
    }
    workspace_directory listing = {0};
    int error = workspace_list_directory(path, &listing);
    free(path);
    if (error) return false;
    if (listing.count > 1) qsort(listing.entries, listing.count, sizeof(*listing.entries), compare_entries);
    for (size_t i = 0; i < listing.count; ++i) {
        if (add_entry(workspace, parent, relative, &listing.entries[i])) continue;
        workspace->allocation_failed = true;
        break;
    }
    workspace_free_directory(&listing);
    return true;
}

bool xui_win32_workspace_refresh(xui_win32_workspace *workspace, HWND tree, HWND description,
    HIMAGELIST images, const wchar_t *root)
{
    wchar_t *path = xui_win32_workspace_join(L"", root);
    if (!path) return false;
    workspace->tree = tree;
    workspace->allocation_failed = false;
    SendMessageW(tree, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(tree);
    TreeView_SetImageList(tree, images, TVSIL_NORMAL);
    clear_entries(workspace);
    free(workspace->root);
    workspace->root = path;
    SetWindowTextW(description, path);
    bool readable = add_children(workspace, TVI_ROOT, L"");
    if (!workspace->count) {
        TVINSERTSTRUCTW message = {0};
        wchar_t empty[] = L"（空目录）", unavailable[] = L"（无法读取工作区）";
        message.hParent = TVI_ROOT;
        message.hInsertAfter = TVI_LAST;
        message.item.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
        message.item.iImage = message.item.iSelectedImage = I_IMAGENONE;
        message.item.pszText = readable ? empty : unavailable;
        SendMessageW(tree, TVM_INSERTITEMW, 0, (LPARAM)&message);
    }
    SendMessageW(tree, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(tree, NULL, TRUE);
    return !workspace->allocation_failed;
}

const wchar_t *xui_win32_workspace_entry(const xui_win32_workspace *workspace,
    LPARAM token, bool *directory, bool *expandable)
{
    if (!workspace || token <= 0 || (size_t)token > workspace->count) return NULL;
    const workspace_entry *entry = &workspace->entries[token - 1];
    if (directory) *directory = entry->directory;
    if (expandable) *expandable = entry->expandable;
    return entry->relative;
}

bool xui_win32_workspace_toggle(xui_win32_workspace *workspace, HTREEITEM item, LPARAM token)
{
    bool expandable;
    const wchar_t *relative = xui_win32_workspace_entry(workspace, token, NULL, &expandable);
    if (!relative || !expandable) return true;
    workspace->allocation_failed = false;
    bool expanded = (TreeView_GetItemState(workspace->tree, item, TVIS_EXPANDED) & TVIS_EXPANDED) != 0;
    if (TreeView_Expand(workspace->tree, item, expanded ? TVE_COLLAPSE : TVE_EXPAND)) {
        remember_expanded(workspace, relative, !expanded);
    }
    return !workspace->allocation_failed;
}

LRESULT xui_win32_workspace_notify(xui_win32_workspace *workspace, const NMTREEVIEWW *event)
{
    LPARAM token = event->itemNew.lParam;
    const wchar_t *relative = xui_win32_workspace_entry(workspace, token, NULL, NULL);
    if (!relative) return 0;
    if (event->hdr.code == TVN_ITEMEXPANDINGW && event->action == TVE_EXPAND) {
        if (workspace->entries[token - 1].loaded) return 0;
        workspace->entries[token - 1].loaded = true;
        add_children(workspace, event->itemNew.hItem, relative);
        if (!TreeView_GetChild(workspace->tree, event->itemNew.hItem)) {
            TVITEMW empty = {0};
            empty.mask = TVIF_CHILDREN;
            empty.hItem = event->itemNew.hItem;
            SendMessageW(workspace->tree, TVM_SETITEMW, 0, (LPARAM)&empty);
            return TRUE;
        }
    } else if (event->hdr.code == TVN_ITEMEXPANDEDW) {
        if (event->action == TVE_EXPAND || event->action == TVE_COLLAPSE) {
            remember_expanded(workspace, relative, event->action == TVE_EXPAND);
        }
    }
    return 0;
}

typedef struct {
    HDC surface;
    UINT dpi;
} folder_paint;

static void paint_folder_rectangle(void *context, xui_rect box, xui_color color)
{
    const folder_paint *paint = context;
    RECT bounds = {MulDiv((int)box.x, paint->dpi, 96), MulDiv((int)box.y, paint->dpi, 96),
        MulDiv((int)(box.x + box.width), paint->dpi, 96), MulDiv((int)(box.y + box.height), paint->dpi, 96)};
    xui_win32_paint_rect(paint->surface, bounds, color, color);
}

HIMAGELIST xui_win32_workspace_folder_images(UINT dpi)
{
    const int width = MulDiv(XUI_FOLDER_ICON_WIDTH + 3, dpi, 96);
    const int height = MulDiv(XUI_FOLDER_ICON_HEIGHT, dpi, 96);
    HDC display = GetDC(NULL);
    if (!display) return NULL;
    HDC surface = CreateCompatibleDC(display);
    HBITMAP bitmap = CreateCompatibleBitmap(display, width, height);
    ReleaseDC(NULL, display);
    if (!surface || !bitmap) {
        if (surface) DeleteDC(surface);
        if (bitmap) DeleteObject(bitmap);
        return NULL;
    }
    HGDIOBJ previous = SelectObject(surface, bitmap);
    const xui_color transparent = {255, 0, 255, 255};
    xui_win32_paint_rect(surface, (RECT){0, 0, width, height}, transparent, transparent);
    folder_paint paint = {surface, dpi};
    const xui_renderer renderer = {.context = &paint, .fill_rectangle = paint_folder_rectangle};
    xui_paint_folder_icon(&renderer, 0, 0);
    SelectObject(surface, previous);
    DeleteDC(surface);
    HIMAGELIST images = ImageList_Create(width, height, ILC_COLOR32 | ILC_MASK, 1, 0);
    if (images && ImageList_AddMasked(images, bitmap, xui_win32_color(transparent)) < 0) {
        ImageList_Destroy(images);
        images = NULL;
    }
    DeleteObject(bitmap);
    return images;
}
