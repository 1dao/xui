"""Check Win32 image APIs in either standalone xui_window.dll build."""

from base64 import b64decode
import ctypes as c
from pathlib import Path
import struct
import sys
import tempfile
import zlib

from window_ctypes_test import Rect, bind


class ImageData(c.Structure):
    _fields_ = [("data", c.c_void_p), ("length", c.c_size_t), ("media_type", c.c_char_p)]


class ImagePixels(c.Structure):
    _fields_ = [
        ("data", c.c_void_p),
        ("length", c.c_size_t),
        ("width", c.c_uint32),
        ("height", c.c_uint32),
        ("pitch", c.c_uint32),
    ]


JPEG = b64decode(
    "/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAgGBgcGBQgHBwcJCQgKDBQNDAsLDBkSEw8UHRofHh0a"
    "HBwgJC4nICIsIxwcKDcpLDAxNDQ0Hyc5PTgyPC4zNDL/2wBDAQkJCQwLDBgNDRgyIRwhMjIyMjIy"
    "MjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjL/wAARCAACAAMDASIA"
    "AhEBAxEB/8QAFQABAQAAAAAAAAAAAAAAAAAAAAb/xAAUEAEAAAAAAAAAAAAAAAAAAAAA/8QAFQEB"
    "AQAAAAAAAAAAAAAAAAAABgf/xAAUEQEAAAAAAAAAAAAAAAAAAAAA/9oADAMBAAIRAxEAPwCLAGVx"
    "f//Z"
)


def rgba_png():
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    row = b"\0" + bytes((255, 128, 0, 128)) * 4
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", 4, 2, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(row * 2))
        + chunk(b"IEND", b"")
    )


def bind_images(library_path):
    library = bind(library_path)
    ptr, size, uint = c.c_void_p, c.c_size_t, c.c_uint32
    signatures = {
        "xui_win32_read_image_file": (c.c_bool, [c.c_wchar_p, c.POINTER(ImageData)]),
        "xui_win32_decode_image": (c.c_bool, [ptr, size, uint, c.POINTER(ImagePixels)]),
        "xui_win32_free_image_data": (None, [c.POINTER(ImageData)]),
        "xui_win32_free_image_pixels": (None, [c.POINTER(ImagePixels)]),
        "xui_window_win32_create_texture": (ptr, [ptr, ptr, size, uint, uint, uint]),
        "xui_d3d11_destroy_texture": (None, [ptr]),
        "xui_window_set_image": (c.c_bool, [ptr, size, ptr, Rect]),
        "xui_window_win32_enable_image_paste": (c.c_bool, [ptr, size]),
        "xui_window_win32_take_image_paste": (c.c_int, [ptr, size, c.POINTER(ImageData)]),
    }
    for name, (result, arguments) in signatures.items():
        function = getattr(library, name)
        function.restype = result
        function.argtypes = arguments
    return library


def read_images(library, directory, png):
    for suffix, content, mime, dimensions in (
        ("png", png, b"image/png", (4, 2)),
        ("jpg", JPEG, b"image/jpeg", (3, 2)),
    ):
        path = Path(directory) / f"图片🙂.{suffix}"
        path.write_bytes(content)
        image = ImageData()
        assert library.xui_win32_read_image_file(str(path), c.byref(image))
        try:
            assert image.media_type == mime
            assert c.string_at(image.data, image.length) == content
            pixels = ImagePixels()
            assert library.xui_win32_decode_image(image.data, image.length, 0, c.byref(pixels))
            try:
                assert (pixels.width, pixels.height) == dimensions
                assert pixels.pitch == pixels.width * 4
                assert pixels.length == pixels.pitch * pixels.height
            finally:
                library.xui_win32_free_image_pixels(c.byref(pixels))
            assert not pixels.data and pixels.length == 0
        finally:
            library.xui_win32_free_image_data(c.byref(image))
        assert not image.data and image.length == 0


def verify(library_path):
    library = bind_images(library_path)
    png = rgba_png()
    with tempfile.TemporaryDirectory() as directory:
        read_images(library, directory, png)
        assert not library.xui_win32_read_image_file(directory, c.byref(ImageData()))

    pixels = ImagePixels()
    assert not library.xui_win32_decode_image(b"invalid", 7, 0, c.byref(pixels))
    assert not pixels.data and pixels.length == 0
    assert library.xui_win32_decode_image(png, len(png), 2, c.byref(pixels))
    assert (pixels.width, pixels.height, pixels.pitch, pixels.length) == (2, 1, 8, 8)
    assert c.string_at(pixels.data, pixels.length) == bytes((128, 64, 0, 128)) * 2

    window = None
    texture = None
    try:
        library.xui_win32_enable_thread_message_pump()
        window = library.xui_window_open(200, 145, b"xui image ctypes test")
        assert window
        layout = (
            b'{"type":"panel","id":"root","left":0,"top":0,"right":0,"bottom":0,"children":['
            b'{"type":"edit","id":"editor","left":8,"top":8,"width":100,"height":30},'
            b'{"type":"image","id":"picture","left":8,"top":48,"width":56,"height":28}]}'
        )
        error = c.create_string_buffer(256)
        assert library.xui_window_load_layout(window, layout, len(layout), error, len(error)), error.value
        editor = library.xui_window_find(window, b"editor")
        picture = library.xui_window_find(window, b"picture")
        assert not library.xui_window_win32_enable_image_paste(window, picture)
        assert library.xui_window_win32_enable_image_paste(window, editor)
        assert library.xui_window_win32_enable_image_paste(window, editor)
        pasted = ImageData()
        assert library.xui_window_win32_take_image_paste(window, editor, c.byref(pasted)) == 1
        assert not pasted.data and pasted.length == 0

        texture = library.xui_window_win32_create_texture(
            window, pixels.data, pixels.length, pixels.width, pixels.height, pixels.pitch
        )
        assert texture
        source = Rect(0, 0, pixels.width, pixels.height)
        assert library.xui_window_set_image(window, picture, texture, source)
        assert library.xui_window_step(window, 0, error, len(error)), error.value
        assert library.xui_window_set_image(window, picture, None, Rect())
    finally:
        if window:
            library.xui_window_destroy(window)
        if texture:
            library.xui_d3d11_destroy_texture(texture)
        library.xui_win32_free_image_pixels(c.byref(pixels))


if __name__ == "__main__":
    verify(sys.argv[1])
    print("XUI_WINDOW_IMAGE_CTYPES_PASS")
