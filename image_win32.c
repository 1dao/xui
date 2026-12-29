#define COBJMACROS
#include "image_win32.h"
#include "win32.h"
#include "d3d11_renderer.h"
#include <commctrl.h>
#include <wincodec.h>
#include <stdlib.h>
#include <string.h>

enum { max_image_pixels = 24 * 1024 * 1024, paste_capacity = 4 };

typedef struct {
    unsigned first, count, capacity;
    bool failed;
    xui_win32_image_data queue[];
} image_paste;

void xui_win32_free_image_data(xui_win32_image_data *image)
{
    if (!image) return;
    free(image->data);
    *image = (xui_win32_image_data){0};
}

void xui_win32_free_image_pixels(xui_win32_image_pixels *image)
{
    if (!image) return;
    free(image->data);
    *image = (xui_win32_image_pixels){0};
}

static IWICImagingFactory *image_factory(void)
{
    IWICImagingFactory *factory = NULL;
    CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&factory);
    return factory;
}

static bool image_size(UINT width, UINT height)
{
    return width && height && width <= 16384 && height <= 16384 && height <= max_image_pixels / width;
}


static const char png_signature[] = "\x89PNG\r\n\x1a\n";

static bool copy_png(HGLOBAL memory, size_t length, xui_win32_image_data *image)
{
    if (!memory || length < sizeof(png_signature) - 1 ||
            length > XUI_WIN32_MAX_IMAGE_BYTES || length > GlobalSize(memory)) return false;
    const void *bytes = GlobalLock(memory);
    if (!bytes) return false;
    void *copy = memcmp(bytes, png_signature, sizeof(png_signature) - 1) == 0 ? malloc(length) : NULL;
    if (copy) memcpy(copy, bytes, length);
    GlobalUnlock(memory);
    if (!copy) return false;
    *image = (xui_win32_image_data){copy, length, "image/png"};
    return true;
}

static bool encode_bitmap(HBITMAP bitmap, xui_win32_image_data *image)
{
    BITMAP info;
    if (!bitmap || GetObjectW(bitmap, sizeof(info), &info) != sizeof(info) ||
        !image_size((UINT)info.bmWidth, (UINT)info.bmHeight)) return false;
    const HRESULT apartment = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    IWICImagingFactory *factory = image_factory();
    IWICBitmap *source = NULL;
    IWICBitmapEncoder *encoder = NULL;
    IWICBitmapFrameEncode *frame = NULL;
    IStream *stream = NULL;
    HRESULT status = factory ? IWICImagingFactory_CreateBitmapFromHBITMAP(factory, bitmap, NULL,
        WICBitmapIgnoreAlpha, &source) : E_FAIL;
    if (SUCCEEDED(status)) status = CreateStreamOnHGlobal(NULL, TRUE, &stream);
    if (SUCCEEDED(status)) status = IWICImagingFactory_CreateEncoder(factory, &GUID_ContainerFormatPng, NULL, &encoder);
    if (SUCCEEDED(status)) status = IWICBitmapEncoder_Initialize(encoder, stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(status)) status = IWICBitmapEncoder_CreateNewFrame(encoder, &frame, NULL);
    if (SUCCEEDED(status)) status = IWICBitmapFrameEncode_Initialize(frame, NULL);
    if (SUCCEEDED(status)) status = IWICBitmapFrameEncode_SetSize(frame, (UINT)info.bmWidth, (UINT)info.bmHeight);
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (SUCCEEDED(status)) status = IWICBitmapFrameEncode_SetPixelFormat(frame, &format);
    if (SUCCEEDED(status)) status = IWICBitmapFrameEncode_WriteSource(frame, (IWICBitmapSource *)source, NULL);
    if (SUCCEEDED(status)) status = IWICBitmapFrameEncode_Commit(frame);
    if (SUCCEEDED(status)) status = IWICBitmapEncoder_Commit(encoder);
    STATSTG stat;
    HGLOBAL memory = NULL;
    if (SUCCEEDED(status)) status = IStream_Stat(stream, &stat, STATFLAG_NONAME);
    if (SUCCEEDED(status)) status = GetHGlobalFromStream(stream, &memory);
    const bool copied = SUCCEEDED(status) && stat.cbSize.QuadPart <= XUI_WIN32_MAX_IMAGE_BYTES &&
        copy_png(memory, (size_t)stat.cbSize.QuadPart, image);
    if (frame) IWICBitmapFrameEncode_Release(frame);
    if (encoder) IWICBitmapEncoder_Release(encoder);
    if (stream) IStream_Release(stream);
    if (source) IWICBitmap_Release(source);
    if (factory) IWICImagingFactory_Release(factory);
    if (SUCCEEDED(apartment)) CoUninitialize();
    return copied;
}

static bool capture_image(HWND edit, image_paste *state)
{
    const UINT png = RegisterClipboardFormatW(L"PNG");
    const bool has_png = png && IsClipboardFormatAvailable(png);
    const bool has_bitmap = IsClipboardFormatAvailable(CF_BITMAP);
    if (!has_png && !has_bitmap) return false;
    bool captured = false;
    if (state->count < state->capacity && OpenClipboard(edit)) {
        const unsigned end = (state->first + state->count) % state->capacity;
        xui_win32_image_data *image = &state->queue[end];
        HGLOBAL memory = has_png ? GetClipboardData(png) : NULL;
        captured = memory && copy_png(memory, GlobalSize(memory), image);
        if (!captured && has_bitmap) captured = encode_bitmap(GetClipboardData(CF_BITMAP), image);
        CloseClipboard();
    }
    if (captured) ++state->count;
    else state->failed = true;
    return captured;
}

static LRESULT CALLBACK paste_image(HWND edit, UINT message, WPARAM wparam, LPARAM lparam,
    UINT_PTR id, DWORD_PTR data)
{
    image_paste *state = (image_paste *)data;
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(edit, paste_image, id);
        for (unsigned i = 0; i < state->capacity; ++i) xui_win32_free_image_data(&state->queue[i]);
        free(state);
    } else if ((message == WM_PASTE || (message == WM_CHAR && wparam == 0x16)) && capture_image(edit, state)) {
        return 0;
    }
    return DefSubclassProc(edit, message, wparam, lparam);
}

bool xui_window_win32_enable_image_paste(xui_window *window, xui_widget_id target)
{
    return xui_window_enable_image_paste_with_capacity(window, target, paste_capacity);
}

bool xui_window_enable_image_paste_with_capacity(xui_window *window, xui_widget_id target, unsigned capacity)
{
    if (!capacity || capacity > 64) return false;
    const HWND edit = xui_window_win32_edit(window, target);
    if (!edit) return false;
    DWORD_PTR data;
    if (GetWindowSubclass(edit, paste_image, 1, &data)) return true;
    image_paste *state = calloc(1, sizeof(*state) + capacity * sizeof(*state->queue));
    if (state) state->capacity = capacity;
    if (state && SetWindowSubclass(edit, paste_image, 1, (DWORD_PTR)state)) return true;
    free(state);
    return false;
}

xui_window_result xui_window_win32_take_image_paste(xui_window *window, xui_widget_id target,
    xui_win32_image_data *image)
{
    if (!image) return XUI_WINDOW_ERROR;
    *image = (xui_win32_image_data){0};
    const HWND edit = xui_window_win32_edit(window, target);
    DWORD_PTR data;
    if (!edit || !GetWindowSubclass(edit, paste_image, 1, &data)) return XUI_WINDOW_NO_RESULT;
    image_paste *state = (image_paste *)data;
    if (!state->count) {
        const bool failed = state->failed;
        state->failed = false;
        return failed ? XUI_WINDOW_ERROR : XUI_WINDOW_NO_RESULT;
    }
    *image = state->queue[state->first];
    state->queue[state->first] = (xui_win32_image_data){0};
    state->first = (state->first + 1) % state->capacity;
    --state->count;
    return XUI_WINDOW_OK;
}

bool xui_win32_decode_image(const void *data, size_t length, uint32_t max_side, xui_win32_image_pixels *image)
{
    if (!image) return false;
    *image = (xui_win32_image_pixels){0};
    if (!data || !length || length > XUI_WIN32_MAX_IMAGE_BYTES) return false;
    const HRESULT apartment = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    IWICImagingFactory *factory = image_factory();
    IWICStream *stream = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapScaler *scaler = NULL;
    IWICFormatConverter *converter = NULL;
    UINT width = 0, height = 0;
    HRESULT status = factory ? IWICImagingFactory_CreateStream(factory, &stream) : E_FAIL;
    if (SUCCEEDED(status)) status = IWICStream_InitializeFromMemory(stream, (BYTE *)data, (DWORD)length);
    if (SUCCEEDED(status)) status = IWICImagingFactory_CreateDecoderFromStream(factory, (IStream *)stream, NULL,
        WICDecodeMetadataCacheOnDemand, &decoder);
    if (SUCCEEDED(status)) status = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    if (SUCCEEDED(status)) status = IWICBitmapFrameDecode_GetSize(frame, &width, &height);
    if (SUCCEEDED(status) && !image_size(width, height)) status = E_INVALIDARG;
    IWICBitmapSource *source = (IWICBitmapSource *)frame;
    const UINT longest = width > height ? width : height;
    if (SUCCEEDED(status) && max_side && longest > max_side) {
        width = (width * max_side + longest - 1) / longest;
        height = (height * max_side + longest - 1) / longest;
        status = IWICImagingFactory_CreateBitmapScaler(factory, &scaler);
        if (SUCCEEDED(status)) status = IWICBitmapScaler_Initialize(scaler, source, width, height,
            WICBitmapInterpolationModeFant);
        source = (IWICBitmapSource *)scaler;
    }
    if (SUCCEEDED(status)) status = IWICImagingFactory_CreateFormatConverter(factory, &converter);
    if (SUCCEEDED(status)) status = IWICFormatConverter_Initialize(converter, source, &GUID_WICPixelFormat32bppPRGBA,
        WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom);
    BYTE *pixels = NULL;
    if (SUCCEEDED(status)) {
        const UINT pitch = width * 4, size = pitch * height;
        pixels = malloc(size);
        if (pixels && SUCCEEDED(IWICFormatConverter_CopyPixels(converter, NULL, pitch, size, pixels)))
            *image = (xui_win32_image_pixels){pixels, size, width, height, pitch};
        else
            free(pixels);
    }
    if (converter) IWICFormatConverter_Release(converter);
    if (scaler) IWICBitmapScaler_Release(scaler);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    if (stream) IWICStream_Release(stream);
    if (factory) IWICImagingFactory_Release(factory);
    if (SUCCEEDED(apartment)) CoUninitialize();
    return image->data != NULL;
}

bool xui_win32_read_image_file(const xui_path_char *path, xui_win32_image_data *image)
{
    if (!image) return false;
    *image = (xui_win32_image_data){0};
    if (!path || !*path) return false;
    const DWORD attributes = GetFileAttributesW(path);
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    const bool bounded = GetFileType(file) == FILE_TYPE_DISK && GetFileSizeEx(file, &size) &&
        size.QuadPart > 0 && size.QuadPart <= XUI_WIN32_MAX_IMAGE_BYTES;
    void *bytes = bounded ? malloc((size_t)size.QuadPart) : NULL;
    DWORD read = 0;
    const bool read_all = bytes && ReadFile(file, bytes, (DWORD)size.QuadPart, &read, NULL) &&
        read == (DWORD)size.QuadPart;
    CloseHandle(file);
    const char *media = NULL;
    if (read_all && read >= sizeof(png_signature) - 1 && memcmp(bytes, png_signature, sizeof(png_signature) - 1) == 0)
        media = "image/png";
    else if (read_all && read >= 3 && memcmp(bytes, "\xff\xd8\xff", 3) == 0)
        media = "image/jpeg";
    if (!media) {
        free(bytes);
        return false;
    }
    *image = (xui_win32_image_data){bytes, read, media};
    return true;
}

bool xui_window_enable_image_paste(xui_window *window, xui_widget_id target)
{
    return xui_window_win32_enable_image_paste(window, target);
}

xui_window_result xui_window_take_image_paste(xui_window *window, xui_widget_id target, xui_image_data *image)
{
    return xui_window_win32_take_image_paste(window, target, image);
}

bool xui_window_read_image_file(const xui_path_char *path, xui_image_data *image)
{
    return xui_win32_read_image_file(path, image);
}

bool xui_window_decode_image(const void *data, size_t length, uint32_t max_side, xui_image_pixels *image)
{
    return xui_win32_decode_image(data, length, max_side, image);
}

void xui_window_free_image_data(xui_image_data *image) { xui_win32_free_image_data(image); }
void xui_window_free_image_pixels(xui_image_pixels *image) { xui_win32_free_image_pixels(image); }

xui_texture xui_window_create_texture(xui_window *window, const void *pixels, size_t length,
    uint32_t width, uint32_t height, uint32_t pitch)
{
    return xui_window_win32_create_texture(window, pixels, length, width, height, pitch);
}

void xui_window_destroy_texture(xui_texture texture) { xui_d3d11_destroy_texture(texture); }
