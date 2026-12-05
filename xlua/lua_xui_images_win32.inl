enum { max_image_bytes = 20 * 1024 * 1024, max_image_pixels = 24 * 1024 * 1024, max_preview_side = 1024 };

typedef struct pasted_image {
    struct pasted_image *next;
    size_t length;
    char bytes[];
} pasted_image;

typedef struct {
    pasted_image *first, *last;
    unsigned count;
    bool failed;
} image_paste;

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

static pasted_image *copy_png(HGLOBAL memory, size_t length)
{
    if (!memory || length < 8 || length > max_image_bytes || length > GlobalSize(memory)) return NULL;
    const char *bytes = GlobalLock(memory);
    if (!bytes) return NULL;
    pasted_image *image = NULL;
    if (memcmp(bytes, "\x89PNG\r\n\x1a\n", 8) == 0) {
        image = malloc(sizeof(*image) + length);
        if (image) {
            image->next = NULL;
            image->length = length;
            memcpy(image->bytes, bytes, length);
        }
    }
    GlobalUnlock(memory);
    return image;
}

static pasted_image *encode_bitmap(HBITMAP bitmap)
{
    BITMAP info;
    if (!bitmap || GetObjectW(bitmap, sizeof(info), &info) != sizeof(info) ||
        !image_size((UINT)info.bmWidth, (UINT)info.bmHeight)) return NULL;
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
    pasted_image *image = SUCCEEDED(status) && stat.cbSize.QuadPart <= max_image_bytes ?
        copy_png(memory, (size_t)stat.cbSize.QuadPart) : NULL;
    if (frame) IWICBitmapFrameEncode_Release(frame);
    if (encoder) IWICBitmapEncoder_Release(encoder);
    if (stream) IStream_Release(stream);
    if (source) IWICBitmap_Release(source);
    if (factory) IWICImagingFactory_Release(factory);
    if (SUCCEEDED(apartment)) CoUninitialize();
    return image;
}

static LRESULT CALLBACK paste_image(HWND edit, UINT message, WPARAM wparam, LPARAM lparam,
    UINT_PTR id, DWORD_PTR data)
{
    image_paste *state = (image_paste *)data;
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(edit, paste_image, id);
        while (state->first) {
            pasted_image *image = state->first;
            state->first = image->next;
            free(image);
        }
        free(state);
    } else if (message == WM_PASTE || (message == WM_CHAR && wparam == 0x16)) {
        const UINT png = RegisterClipboardFormatW(L"PNG");
        const bool has_png = png && IsClipboardFormatAvailable(png);
        const bool has_bitmap = IsClipboardFormatAvailable(CF_BITMAP);
        if (has_png || has_bitmap) {
            pasted_image *image = NULL;
            if (state->count < 4 && OpenClipboard(edit)) {
                HGLOBAL memory = has_png ? GetClipboardData(png) : NULL;
                if (memory) image = copy_png(memory, GlobalSize(memory));
                if (!image && has_bitmap) image = encode_bitmap(GetClipboardData(CF_BITMAP));
                CloseClipboard();
            }
            if (image) {
                if (state->last) state->last->next = image;
                else state->first = image;
                state->last = image;
                ++state->count;
                return 0;
            }
            state->failed = true;
        }
    }
    return DefSubclassProc(edit, message, wparam, lparam);
}

bool _xui_lua_enable_image_paste(xui_window *window, xui_widget_id target)
{
    const HWND edit = xui_window_win32_edit(window, target);
    if (!edit) return false;
    DWORD_PTR data;
    if (GetWindowSubclass(edit, paste_image, 1, &data)) return true;
    image_paste *state = calloc(1, sizeof(*state));
    if (state && SetWindowSubclass(edit, paste_image, 1, (DWORD_PTR)state)) return true;
    free(state);
    return false;
}

int _xui_lua_take_image_paste(lua_State *lua, xui_window *window, xui_widget_id target)
{
    const HWND edit = xui_window_win32_edit(window, target);
    DWORD_PTR data;
    if (!edit || !GetWindowSubclass(edit, paste_image, 1, &data)) return 0;
    image_paste *state = (image_paste *)data;
    pasted_image *image = state->first;
    if (!image) {
        if (!state->failed) return 0;
        state->failed = false;
        lua_pushnil(lua);
        lua_pushliteral(lua, "Could not read the clipboard image");
        return 2;
    }
    lua_pushlstring(lua, image->bytes, image->length);
    state->first = image->next;
    if (!state->first) state->last = NULL;
    --state->count;
    free(image);
    return 1;
}

int _xui_lua_image_texture(lua_State *lua, int owner, int index)
{
    xui_window *window = *(xui_window **)luaL_checkudata(lua, owner, window_type);
    if (xui_window_closed(window)) return fail(lua, "The xui window is closed");
    size_t length;
    const char *bytes = luaL_checklstring(lua, index, &length);
    if (!length || length > max_image_bytes) return fail(lua, "Invalid encoded image size");
    const HRESULT apartment = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    IWICImagingFactory *factory = image_factory();
    IWICStream *stream = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapScaler *scaler = NULL;
    IWICFormatConverter *converter = NULL;
    UINT width = 0, height = 0;
    HRESULT status = factory ? IWICImagingFactory_CreateStream(factory, &stream) : E_FAIL;
    if (SUCCEEDED(status)) status = IWICStream_InitializeFromMemory(stream, (BYTE *)bytes, (DWORD)length);
    if (SUCCEEDED(status)) status = IWICImagingFactory_CreateDecoderFromStream(factory, (IStream *)stream, NULL,
        WICDecodeMetadataCacheOnDemand, &decoder);
    if (SUCCEEDED(status)) status = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    if (SUCCEEDED(status)) status = IWICBitmapFrameDecode_GetSize(frame, &width, &height);
    if (SUCCEEDED(status) && !image_size(width, height)) status = E_INVALIDARG;
    IWICBitmapSource *source = (IWICBitmapSource *)frame;
    const UINT longest = width > height ? width : height;
    if (SUCCEEDED(status) && longest > max_preview_side) {
        width = (width * max_preview_side + longest - 1) / longest;
        height = (height * max_preview_side + longest - 1) / longest;
        status = IWICImagingFactory_CreateBitmapScaler(factory, &scaler);
        if (SUCCEEDED(status)) status = IWICBitmapScaler_Initialize(scaler, source, width, height, WICBitmapInterpolationModeFant);
        source = (IWICBitmapSource *)scaler;
    }
    if (SUCCEEDED(status)) status = IWICImagingFactory_CreateFormatConverter(factory, &converter);
    if (SUCCEEDED(status)) status = IWICFormatConverter_Initialize(converter, source, &GUID_WICPixelFormat32bppPRGBA,
        WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom);
    const UINT pitch = width * 4, size = pitch * height;
    BYTE *pixels = SUCCEEDED(status) ? malloc(size) : NULL;
    if (pixels) status = IWICFormatConverter_CopyPixels(converter, NULL, pitch, size, pixels);
    if (converter) IWICFormatConverter_Release(converter);
    if (scaler) IWICBitmapScaler_Release(scaler);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    if (stream) IWICStream_Release(stream);
    if (factory) IWICImagingFactory_Release(factory);
    if (SUCCEEDED(apartment)) CoUninitialize();
    const bool ready = pixels && SUCCEEDED(status) &&
        xui_lua_push_win32_texture(lua, window, pixels, size, width, height, pitch);
    free(pixels);
    if (!ready) return fail(lua, "Could not decode or upload the image");
    retain_texture_owner(lua, owner);
    lua_pushinteger(lua, width);
    lua_pushinteger(lua, height);
    return 3;
}

int _xui_lua_read_image_file(lua_State *lua)
{
    size_t length;
    const char *path = luaL_checklstring(lua, 1, &length);
    if (memchr(path, 0, length)) return 0;
    wchar_t *wide = xui_utf8_to_utf16_alloc(path, length);
    if (!wide) return 0;
    const DWORD attributes = GetFileAttributesW(wide);
    HANDLE file = attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY)
        ? CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL)
        : INVALID_HANDLE_VALUE;
    free(wide);
    if (file == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER size;
    const bool bounded = GetFileType(file) == FILE_TYPE_DISK && GetFileSizeEx(file, &size) &&
        size.QuadPart > 0 && size.QuadPart <= max_image_bytes;
    char *bytes = bounded ? malloc((size_t)size.QuadPart) : NULL;
    DWORD read = 0;
    const bool read_all = bytes && ReadFile(file, bytes, (DWORD)size.QuadPart, &read, NULL) &&
        read == (DWORD)size.QuadPart;
    CloseHandle(file);
    const char *media = NULL;
    if (read_all && read >= 8 && memcmp(bytes, "\x89PNG\r\n\x1a\n", 8) == 0) media = "image/png";
    else if (read_all && read >= 3 && memcmp(bytes, "\xff\xd8\xff", 3) == 0) media = "image/jpeg";
    if (media) lua_pushlstring(lua, bytes, read);
    free(bytes);
    if (!media) return 0;
    lua_pushstring(lua, media);
    return 2;
}
