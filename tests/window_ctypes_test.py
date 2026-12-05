"""Exercise the standalone Win32 window DLL from CPython."""

import ctypes as c
from ctypes import wintypes as win
import json
from pathlib import Path
import sys
import tempfile
import time
import uuid


class Rect(c.Structure):
    _fields_ = [(name, c.c_float) for name in ("x", "y", "width", "height")]


class LayoutEvent(c.Structure):
    _fields_ = [
        ("type", c.c_int),
        ("source", c.c_int),
        ("name", c.c_char_p),
        ("widget", c.c_size_t),
        ("node_id", c.c_char_p),
        ("node_label", c.c_char_p),
        ("id", c.c_char_p),
        ("text", c.c_char_p),
        ("value_type", c.c_int),
        ("value", c.c_int),
    ]


class WindowEvent(c.Structure):
    _fields_ = [("kind", c.c_int), ("data", LayoutEvent), ("viewport", Rect)]


class TreeNode(c.Structure):
    _fields_ = [
        ("id", c.c_char_p),
        ("label", c.c_char_p),
        ("depth", c.c_size_t),
        ("expanded", c.c_bool),
    ]


class Color(c.Structure):
    _fields_ = [(name, c.c_uint8) for name in ("r", "g", "b", "a")]


class TextSpan(c.Structure):
    _fields_ = [("start", c.c_size_t), ("end", c.c_size_t)]


class TextColorSpan(c.Structure):
    _fields_ = [("range", TextSpan), ("color", Color)]


class TextStyle(c.Structure):
    _fields_ = [
        ("kind", c.c_int),
        ("heading", c.c_uint),
        ("language", c.c_char_p),
        ("bold", c.POINTER(TextSpan)),
        ("bold_count", c.c_size_t),
        ("bubble", c.c_bool),
        ("foreground", Color),
        ("background", Color),
        ("caption", Color),
        ("colors", c.POINTER(TextColorSpan)),
        ("color_count", c.c_size_t),
        ("table_columns", c.c_uint),
        ("table_border", Color),
        ("image", c.c_void_p),
        ("image_source", Rect),
    ]


def bind(library_path):
    library = c.CDLL(str(Path(library_path).resolve()))
    window, widget, string, flag = c.c_void_p, c.c_size_t, c.c_char_p, c.c_bool
    signatures = {
        "open": (window, [c.c_int, c.c_int, string]),
        "destroy": (None, [window]),
        "closed": (flag, [window]),
        "step": (flag, [window, c.c_int, string, c.c_size_t]),
        "poll_event": (flag, [window, c.POINTER(WindowEvent)]),
        "load_layout": (flag, [window, string, c.c_size_t, string, c.c_size_t]),
        "load_layout_file": (flag, [window, c.c_wchar_p, string, c.c_size_t]),
        "find": (widget, [window, string]),
        "bounds": (flag, [window, widget, c.POINTER(Rect)]),
        "set_text": (flag, [window, widget, string]),
        "get_text": (string, [window, widget]),
        "set_edit_text": (flag, [window, widget, string]),
        "get_edit_text": (c.c_void_p, [window, widget]),
        "free_text": (None, [c.c_void_p]),
        "set_items": (flag, [window, widget, c.POINTER(string), c.c_size_t, c.c_int]),
        "get_value": (flag, [window, widget, c.POINTER(c.c_int)]),
        "set_rich_nodes": (flag, [window, widget, c.POINTER(TreeNode), c.c_size_t, c.POINTER(TextStyle), c.c_int]),
        "set_tree_selection": (flag, [window, widget, string]),
        "get_tree_selection": (flag, [window, widget, c.POINTER(string), c.POINTER(string)]),
    }
    for name, (result, arguments) in signatures.items():
        function = getattr(library, f"xui_window_{name}")
        function.restype = result
        function.argtypes = arguments
    library.xui_win32_enable_thread_message_pump.restype = None
    library.xui_win32_enable_thread_message_pump.argtypes = ()
    return library


def drain_until(library, window, error, predicate):
    deadline = time.monotonic() + 3
    event = WindowEvent()
    while time.monotonic() < deadline:
        assert library.xui_window_step(window, 0, error, len(error)), error.value
        while library.xui_window_poll_event(window, c.byref(event)):
            if predicate(event):
                return
        time.sleep(0.005)
    raise AssertionError("Window event did not arrive")


def verify(library_path):
    library = bind(library_path)
    user32 = c.WinDLL("user32", use_last_error=True)
    user32.FindWindowW.argtypes = (win.LPCWSTR, win.LPCWSTR)
    user32.FindWindowW.restype = win.HWND
    user32.PostMessageW.argtypes = (win.HWND, win.UINT, win.WPARAM, win.LPARAM)
    user32.PostMessageW.restype = win.BOOL
    user32.SendMessageW.argtypes = (win.HWND, win.UINT, win.WPARAM, win.LPARAM)
    user32.SendMessageW.restype = win.LPARAM
    user32.GetDpiForWindow.argtypes = (win.HWND,)
    user32.GetDpiForWindow.restype = win.UINT

    layout = {
        "type": "panel", "id": "root", "left": 0, "top": 0, "right": 0, "bottom": 0,
        "children": [
            {"type": "edit", "id": "editor", "left": 12, "top": 12, "width": 220, "height": 34},
            {"type": "select", "id": "models", "left": 12, "top": 54, "width": 220, "height": 30},
            {"type": "button", "id": "apply", "left": 12, "top": 92, "width": 120, "height": 34,
             "text": "Apply", "on_click": "apply-text"},
            {"type": "tree", "id": "tree", "left": 12, "top": 137, "width": 220, "height": 90},
        ],
    }
    title = f"xui ctypes {uuid.uuid4()}"
    error = c.create_string_buffer(256)
    library.xui_win32_enable_thread_message_pump()
    window = library.xui_window_open(280, 260, title.encode())
    assert window
    try:
        bad = b'{"type":"unsupported"}'
        assert not library.xui_window_load_layout(window, bad, len(bad), error, len(error))
        assert error.value
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "布局🙂.json"
            path.write_text(json.dumps(layout, ensure_ascii=False), encoding="utf-8")
            assert library.xui_window_load_layout_file(window, str(path), error, len(error)), error.value

        editor, models, button, tree = [
            library.xui_window_find(window, name) for name in (b"editor", b"models", b"apply", b"tree")
        ]
        missing = c.c_size_t(-1).value
        assert missing not in (editor, models, button, tree)
        text = "中文🙂".encode()
        assert library.xui_window_set_edit_text(window, editor, text)
        owned = library.xui_window_get_edit_text(window, editor)
        assert owned
        try:
            assert c.string_at(owned) == text
        finally:
            library.xui_window_free_text(owned)
        assert library.xui_window_set_text(window, button, text)
        assert library.xui_window_get_text(window, button) == text

        items = (c.c_char_p * 2)(b"First", b"Second")
        assert library.xui_window_set_items(window, models, items, 2, 2)
        value = c.c_int()
        assert library.xui_window_get_value(window, models, c.byref(value)) and value.value == 2

        node = TreeNode(b"answer", text, 0, False)
        span = TextSpan(0, len(text))
        style = TextStyle(kind=1, heading=2, bold=c.pointer(span), bold_count=1)
        assert library.xui_window_set_rich_nodes(window, tree, c.byref(node), 1, c.byref(style), 0)
        assert library.xui_window_set_tree_selection(window, tree, b"answer")
        selected_id, selected_label = c.c_char_p(), c.c_char_p()
        assert library.xui_window_get_tree_selection(window, tree, c.byref(selected_id), c.byref(selected_label))
        assert (selected_id.value, selected_label.value) == (b"answer", text)

        hwnd = user32.FindWindowW(None, title)
        assert hwnd
        bounds = Rect()
        assert library.xui_window_bounds(window, button, c.byref(bounds))
        scale = user32.GetDpiForWindow(hwnd) / 96
        x = round((bounds.x + bounds.width / 2) * scale)
        y = round((bounds.y + bounds.height / 2) * scale)
        position = (y << 16) | (x & 0xFFFF)
        # Send coordinates already in physical pixels to the DPI-aware window.
        user32.SendMessageW(hwnd, 0x0201, 1, position)  # WM_LBUTTONDOWN
        user32.SendMessageW(hwnd, 0x0202, 0, position)  # WM_LBUTTONUP
        clicks = []

        def is_apply(event):
            if event.kind != 0 or event.data.type != 0 or event.data.name != b"apply-text":
                return False
            assert event.data.widget == button
            clicks.append((event.data.id, event.data.name))
            return True

        drain_until(library, window, error, is_apply)
        assert user32.PostMessageW(hwnd, 0x0010, 0, 0)  # WM_CLOSE
        drain_until(library, window, error, lambda event: event.kind == 2)
        assert library.xui_window_closed(window)
        assert clicks == [(b"apply", b"apply-text")]
    finally:
        library.xui_window_destroy(window)


if __name__ == "__main__":
    verify(sys.argv[1])
    print("XUI_WINDOW_CTYPES_PASS")
