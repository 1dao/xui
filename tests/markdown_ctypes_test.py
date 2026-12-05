"""Run with the path to the shared library produced by make markdown."""

import ctypes
import pathlib
import sys


class Text(ctypes.Structure):
    _fields_ = [("text", ctypes.c_void_p), ("length", ctypes.c_size_t)]

    def bytes(self):
        return ctypes.string_at(self.text, self.length) if self.length else b""


class Span(ctypes.Structure):
    _fields_ = [
        ("start", ctypes.c_size_t),
        ("end", ctypes.c_size_t),
        ("kind", ctypes.c_uint32),
    ]


class Row(ctypes.Structure):
    _fields_ = [
        ("text", Text),
        ("language", Text),
        ("info", Text),
        ("spans", ctypes.POINTER(Span)),
        ("span_count", ctypes.c_size_t),
        ("kind", ctypes.c_uint32),
        ("heading_level", ctypes.c_uint32),
        ("table_columns", ctypes.c_uint32),
        ("table_header", ctypes.c_uint32),
    ]


def verify(library_path):
    library = ctypes.CDLL(str(pathlib.Path(library_path).resolve()))
    compile_rows = library.xui_markdown_compile
    compile_rows.argtypes = (ctypes.c_void_p, ctypes.c_size_t)
    compile_rows.restype = ctypes.c_void_p
    row_count = library.xui_markdown_row_count
    row_count.argtypes = (ctypes.c_void_p,)
    row_count.restype = ctypes.c_size_t
    row_at = library.xui_markdown_row_at
    row_at.argtypes = (ctypes.c_void_p, ctypes.c_size_t)
    row_at.restype = ctypes.POINTER(Row)
    free = library.xui_markdown_free
    free.argtypes = (ctypes.c_void_p,)
    free.restype = None

    assert not compile_rows(None, 1)
    empty = compile_rows(None, 0)
    assert empty
    try:
        assert row_count(empty) == 0 and not row_at(empty, 0)
    finally:
        free(empty)

    data = (
        "# **中文🙂**\n"
        "链接 [x](link) 和 `y`\n"
        "| key | value |\n| --- | --- |\n| a | b |\n"
        "~~~python example=1\nprint(42)\n~~~\n---"
    ).encode()
    input_buffer = ctypes.create_string_buffer(data)
    document = compile_rows(input_buffer, len(data))
    assert document
    del input_buffer
    try:
        assert row_count(document) == 6 and not row_at(document, 6)
        rows = [row_at(document, i).contents for i in range(row_count(document))]
        assert rows[0].kind == 1 and rows[0].heading_level == 1
        assert rows[0].text.bytes().decode() == "中文🙂"
        assert rows[0].span_count == 1
        bold = rows[0].spans[0]
        assert (bold.kind, bold.start, bold.end) == (0, 0, len("中文🙂".encode()))
        assert rows[1].span_count == 2
        text = rows[1].text.bytes()
        assert [(s.kind, text[s.start:s.end]) for s in rows[1].spans[:2]] == [(2, b"x"), (1, b"y")]
        assert rows[2].table_columns == 2 and rows[2].table_header
        assert rows[2].text.bytes() == b"key\tvalue"
        assert rows[3].table_columns == 2 and not rows[3].table_header
        assert rows[3].text.bytes() == b"a\tb"
        assert rows[4].kind == 3 and rows[4].language.bytes() == b"python"
        assert rows[4].info.bytes() == b"python example=1" and rows[4].text.bytes() == b"print(42)"
        assert rows[5].kind == 2 and rows[5].text.bytes() == b""
    finally:
        free(document)


if __name__ == "__main__":
    verify(sys.argv[1])
    print("XUI_MARKDOWN_CTYPES_PASS")
