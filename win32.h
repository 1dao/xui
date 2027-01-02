#ifndef XUI_WIN32_H
#define XUI_WIN32_H

#include "ui.h"
#include <windows.h>
#include "xui.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Input and message dispatch */

/* The edit HWND is borrowed on the window's UI thread. */
HWND xui_window_win32_edit(xui_window *window, xui_widget_id slot);
/* Returns an owned texture. Release it with xui_d3d11_destroy_texture. */
xui_texture xui_window_win32_create_texture(xui_window *window, const void *rgba, size_t length,
    uint32_t width, uint32_t height, uint32_t pitch);

typedef struct xui_win32_input xui_win32_input;

/* Keep one input state per window and destroy it after message dispatch ends. */
xui_win32_input *xui_win32_input_create(void);
void xui_win32_input_destroy(xui_win32_input *input);

typedef unsigned (*xui_win32_input_sink)(void *context, const xui_input_event *event);

/* Decode a key message before TranslateMessage. IME-owned VK_PROCESSKEY
 * messages have no xui key and stay in the normal Win32 message path. */
bool xui_win32_key_event(UINT message, WPARAM wparam, LPARAM lparam, xui_input_event *event);

/* Call from the host window procedure. Set preserve_pointer_focus for
 * read-only targets that keep native keyboard focus on a primary press.
 * Native text controls keep their own messages. A false result lets the host
 * handle the original message. */
bool xui_win32_input_message(xui_win32_input *input, HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                             bool preserve_pointer_focus, xui_win32_input_sink sink, void *context, LRESULT *result);

typedef bool (*xui_win32_message_filter)(void *context, const MSG *message);
/* Enable only when the application owns message dispatch on this thread. */
void xui_win32_enable_thread_message_pump(void);
/* Dispatch a bounded batch for the window, its children, and an optional native popup
 * on the owning thread. Owned top-level popups are not children of the window. */
void xui_win32_step_messages(HWND window, HWND popup, xui_win32_message_filter filter, void *context);

/* Handle WM_NCHITTEST for a custom frame. The message position is in screen
 * pixels. The resize border and caption rectangles use 96-DPI client units.
 * Pass a zero border to disable resize hits, or an empty caption for no drag area. */
LRESULT xui_win32_frame_hit_test(HWND window, LPARAM position, int resize_border,
    xui_rect caption, const xui_rect *caption_exclusions, size_t exclusion_count);

/* Native controls */

/* Shows title as the prompt. Cancel is the default. The callback runs on the
 * calling UI thread before this function returns, only after confirmation. */
void xui_win32_confirm(HWND owner, const wchar_t *title, xui_click_fn on_confirm, void *context);

/* Bounds are logical coordinates relative to the native control's parent.
 * Pass the parent's DPI. If sync_visibility is true, empty bounds hide the
 * control and visible bounds show it without activating it. */
bool xui_win32_place_control(HWND control, xui_rect bounds, UINT dpi, bool sync_visibility);
/* Apply the slot's clipped bounds. The caller owns the control and syncs
 * it after layout changes. The control must be a child of the xui host. */
bool xui_win32_sync_slot(HWND control, const xui_ui *ui, xui_widget_id slot, UINT dpi);

typedef void (*xui_win32_splitter_drag_fn)(void *context, xui_point point);
/* Bounds and drag points use logical client coordinates. Forward messages before
 * normal pointer dispatch. A handled WM_SETCURSOR requires a TRUE result. */
bool xui_win32_splitter_message(HWND window, xui_splitter *splitter, xui_rect bounds,
    UINT message, WPARAM wparam, LPARAM lparam, xui_win32_splitter_drag_fn on_drag, void *context);
/* Call when layout hides the divider during a drag, to release native capture. */
void xui_win32_splitter_cancel(HWND window, xui_splitter *splitter);

/* The drawing functions take device-pixel coordinates. GDI ignores alpha. */
COLORREF xui_win32_color(xui_color color);
/* NULL restores the system default for that attribute. */
bool xui_win32_set_frame_colors(HWND window, const xui_color *caption, const xui_color *text, const xui_color *border);
void xui_win32_paint_rect(HDC dc, RECT bounds, xui_color fill, xui_color outline);
void xui_win32_paint_rounded_rect(HDC dc, RECT bounds, int diameter, xui_color fill, xui_color outline);
void xui_win32_paint_control_text(HDC dc, HWND control, RECT bounds, const wchar_t *text, int length,
                                  xui_color color, UINT alignment);
void xui_win32_paint_three_marks(HDC dc, POINT center, int width, int height, int step, xui_color color);
void xui_win32_paint_chevron(HDC dc, POINT center, int half_width, bool up, xui_color color);

typedef struct {
    xui_color surround, fill, outline;
} xui_win32_edit_frame;

typedef struct {
    const wchar_t *name, *text, *placeholder;
    DWORD style;
    UINT id, text_limit;
    const xui_win32_edit_frame *frame;
} xui_win32_edit_spec;

/* Names are unique among the parent's edits. The native EDIT remains the input
 * control. Its parent supplies client colors via the usual WM_CTLCOLOR messages. */
HWND xui_win32_edit_create(HWND parent, HINSTANCE instance, RECT bounds, const xui_win32_edit_spec *spec);
HWND xui_win32_edit_find(HWND parent, const wchar_t *name);
void xui_win32_edit_set_frame(HWND edit, xui_win32_edit_frame frame);
/* For a multiline control created by xui_win32_edit_create. The text is
 * borrowed until replaced or the edit is destroyed. NULL clears it. The line
 * height is in logical pixels and the left inset follows the edit's margin. */
void xui_win32_edit_set_multiline_placeholder(HWND edit, const wchar_t *text, xui_color color, int line_height);
/* Opt in by polling. Results are WM_MOUSEHOVER, WM_LBUTTONDOWN with Ctrl,
   WM_MOUSELEAVE to dismiss, or zero. Offsets use normalized UTF-8 bytes. */
UINT xui_win32_poll_edit_pointer(HWND edit, size_t *offset);
bool xui_win32_edit_is_composing(HWND edit);

typedef struct {
    xui_color background, pressed, outline;
} xui_win32_icon_button_style;

/* Paint the button surface before drawing its icon. Inactive buttons blend into the parent. */
void xui_win32_paint_icon_button(const DRAWITEMSTRUCT *item, xui_win32_icon_button_style style);

typedef struct {
    xui_color background, pressed, text, disabled_text;
} xui_win32_close_button_style;

/* Attach to a BS_OWNERDRAW button. Forward its WM_DRAWITEM to the painter. */
bool xui_win32_attach_close_button(HWND button);
void xui_win32_paint_close_button(const DRAWITEMSTRUCT *item, xui_win32_close_button_style style);

typedef struct {
    int radius; /* Logical pixels at 96 DPI. */
    xui_color background, outline;
} xui_win32_popup_style;

typedef struct {
    xui_color background, disabled_background, outline, text, disabled_text, selection, focus;
    int radius; /* Logical pixels at 96 DPI. */
} xui_win32_combo_style;

/* Creates a themed drop-down list on the parent's thread and handles its drawing messages.
 * Bounds are in parent client pixels and the height includes the open list.
 * window_style accepts WS_VISIBLE and WS_VSCROLL. */
HWND xui_win32_combo_create(HWND parent, HINSTANCE instance, RECT bounds, UINT id,
    DWORD window_style, bool fit_to_parent, xui_win32_combo_style style);
bool xui_win32_combo_set_style(HWND combo, xui_win32_combo_style style);

typedef struct {
    UINT command;
    const wchar_t *label; /* NULL inserts a separator. */
    bool checked, disabled;
} xui_win32_popup_menu_item;

typedef struct {
    xui_win32_popup_style frame;
    xui_color selected, checked, text;
} xui_win32_popup_menu_style;

/* Show a native menu at a screen coordinate. The input is borrowed until dismissal.
 * Returns the selected nonzero command, or zero on dismissal or failure. */
UINT xui_win32_popup_menu_show(HWND owner, HWND font_source, POINT anchor, UINT alignment,
                              const xui_win32_popup_menu_item *items, size_t count,
                              xui_win32_popup_menu_style style);
bool _xui_win32_popup_menu_show(HWND owner, HWND font_source, POINT anchor, UINT flags,
    const POINT *field_top, const xui_win32_popup_menu_item *items, size_t count,
    xui_win32_popup_menu_style style, UINT *chosen);

/* The tooltip follows the owner's lifetime. Keep its text valid until then. */
HWND xui_win32_create_tooltip(HWND owner, HWND control, HINSTANCE instance, const wchar_t *text);

typedef struct xui_win32_edit_scrollbar xui_win32_edit_scrollbar;
typedef struct {
    xui_color track, thumb, disabled_thumb;
} xui_win32_scrollbar_colors;

/* For a multiline Win32 EDIT without WS_VSCROLL. The caller owns the handle
 * and reserves XUI_SCROLLBAR_GUTTER in the editor's right text margin. */
xui_win32_edit_scrollbar *xui_win32_edit_scrollbar_create(HWND editor, HINSTANCE instance,
                                                         xui_win32_scrollbar_colors colors);
/* Reuse the EDIT wheel scrolling without creating a visible scrollbar. */
xui_win32_edit_scrollbar *_xui_win32_edit_scrollbar_attach_wheel(HWND editor);
void xui_win32_edit_scrollbar_destroy(xui_win32_edit_scrollbar *scrollbar);
void xui_win32_edit_scrollbar_set_colors(xui_win32_edit_scrollbar *scrollbar, xui_win32_scrollbar_colors colors);
void xui_win32_edit_scrollbar_layout(xui_win32_edit_scrollbar *scrollbar);
void xui_win32_edit_scrollbar_sync(xui_win32_edit_scrollbar *scrollbar);
HWND xui_win32_edit_scrollbar_window(const xui_win32_edit_scrollbar *scrollbar);

/* Dialogs and clipboard */

/* Select one filesystem item on the UI thread. Title and initial directory
 * are optional. S_OK returns a path owned by the caller (CoTaskMemFree).
 * S_FALSE means cancel. Errors return a failing HRESULT. */
HRESULT xui_win32_pick_path(HWND owner, const wchar_t *title, const wchar_t *initial_directory,
                           bool directory, wchar_t **path);
/* Select a destination without opening it. The result follows xui_win32_pick_path. */
HRESULT xui_win32_save_path(HWND owner, const wchar_t *title, const wchar_t *initial_directory,
                           const wchar_t *initial_name, wchar_t **path);

/* Write NUL-terminated UTF-16 as CF_UNICODETEXT, normalizing LF to CRLF. */
bool xui_win32_write_clipboard(HWND owner, const wchar_t *text);
/* Read CF_UNICODETEXT. S_FALSE means no text. Free the returned text with free(). */
HRESULT xui_win32_read_clipboard(HWND owner, wchar_t **text);
/* Copy selected tree text to CF_UNICODETEXT. S_FALSE means no selection.
 * E_FAIL means the clipboard write failed. Call on the owning UI thread. */
HRESULT xui_win32_copy_tree_selection(HWND owner, const xui_ui *ui, xui_widget_id tree);

/* The caller frees returned strings with free(). Empty text is allocated. */
wchar_t *xui_win32_read_control_text(HWND control);
/* Normalize lone LF to CRLF, preserving existing CRLF. Output is NUL-terminated. */
wchar_t *xui_win32_copy_crlf(const wchar_t *text, size_t length, size_t *written);

typedef struct {
    xui_color background, text, heading, outline;
    xui_color button, button_pressed, focus;
    xui_win32_edit_frame edit_frame;
} xui_win32_form_style;

typedef struct {
    const wchar_t *label, *value;
} xui_win32_form_option;

typedef struct {
    const wchar_t *label, *value;
    DWORD style;
    int height; /* Logical pixels at 96 DPI. */
    HWND control; /* Borrowed during callbacks, cleared on return. */
    wchar_t *result; /* Caller frees when set. */
    const xui_win32_form_option *options; /* When supplied, use a drop-down list. */
    size_t option_count;
    const xui_color *swatch; /* Optional color drawn beside a text field. */
    HWND swatch_control; /* Borrowed during callbacks, cleared on return. */
    UINT text_limit; /* UTF-16 units. Zero retains the default edit limit. */
    int next_column; /* Top labels only. Offset of the next field in this row, or zero to end the row. */
} xui_win32_form_field;

/* Read an editable field during a form callback. Free the returned value. */
wchar_t *xui_win32_form_read_value(const xui_win32_form_field *field);

typedef void (*xui_win32_form_accessory_fn)(void *context, WORD button);
typedef bool (*xui_win32_form_preview_fn)(void *context, HWND dialog, bool saving);

typedef struct {
    const wchar_t *title;
    xui_win32_form_field *fields;
    size_t field_count;
    const wchar_t *accept, *cancel, *alternate, *apply;
    xui_win32_form_accessory_fn accessory;
    xui_win32_form_preview_fn preview;
    void *context;
    bool show_cancel; /* Also show Cancel on forms with no editable fields. */
    bool preview_on_enter; /* Preview single-line edits on Enter instead of on change. */
    bool alternate_closes;
    bool default_cancel; /* Focus Cancel initially when present. */
    int top_label_width; /* Nonzero sets the content width for text fields with labels above, in logical pixels. */
    const wchar_t *detail;
} xui_win32_form;

/* Fields and labels stay valid throughout the modal call. Result pointers are
 * set only on OK without a preview callback, for editable fields. A preview
 * returning false on OK keeps the form open. Returns a button ID or -1. */
INT_PTR xui_win32_form_show(HWND parent, const xui_win32_form *form, const xui_win32_form_style *style);

#ifdef __cplusplus
}
#endif
#endif
