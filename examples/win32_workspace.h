#ifndef XUI_WIN32_WORKSPACE_H
#define XUI_WIN32_WORKSPACE_H

#include <stdbool.h>
#include <windows.h>
#include <commctrl.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xui_win32_workspace xui_win32_workspace;

xui_win32_workspace *xui_win32_workspace_create(void);
void xui_win32_workspace_destroy(xui_win32_workspace *workspace);
/* The window owns the tree, description and image list. */
bool xui_win32_workspace_refresh(xui_win32_workspace *workspace, HWND tree, HWND description,
    HIMAGELIST images, const wchar_t *root);
/* A positive item token is the TreeView item's lParam. The path is borrowed
 * until the next refresh. Paths use backslashes. */
const wchar_t *xui_win32_workspace_entry(const xui_win32_workspace *workspace,
    LPARAM token, bool *directory, bool *expandable);
bool xui_win32_workspace_toggle(xui_win32_workspace *workspace, HTREEITEM item, LPARAM token);
LRESULT xui_win32_workspace_notify(xui_win32_workspace *workspace, const NMTREEVIEWW *event);
HIMAGELIST xui_win32_workspace_folder_images(UINT dpi);

/* Results are owned by the caller. A relative attachment path is available
 * only when the selected file and the workspace share a volume. */
wchar_t *xui_win32_workspace_absolute(const wchar_t *path);
wchar_t *xui_win32_workspace_join(const wchar_t *parent, const wchar_t *name);
wchar_t *xui_win32_workspace_relative(const wchar_t *path, const wchar_t *base);
const wchar_t *xui_win32_path_name(const wchar_t *path);

#ifdef __cplusplus
}
#endif
#endif
