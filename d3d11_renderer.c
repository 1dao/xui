#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include "d3d11_sdk.inl"
#include "utils.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    wchar_t local[128];
    wchar_t *data;
    UINT32 length;
} wide_text;

typedef struct {
    float size;
    xui_text_alignment alignment;
    IDWriteTextFormat *format;
} text_format;

struct xui_d3d11_renderer {
    ID2D1DeviceContext *context;
    ID2D1SolidColorBrush *brush;
    IDWriteFactory *text_factory;
    IDWriteFontFallback *han_fallback;
    text_format *formats;
    size_t format_count, format_capacity;
    IDXGISwapChain *swap_chain;
    UINT swap_width, swap_height, swap_dpi;
    bool has_target, clip_active;
    HRESULT result;
};

static void release_interface(void *interface_pointer)
{
    if (interface_pointer) IUnknown_Release((IUnknown *)interface_pointer);
}

static void release_wide(wide_text *text)
{
    if (text->data != text->local) free(text->data);
}

static HRESULT decode(const char *utf8, wide_text *text)
{
    text->data = text->local;
    const size_t bytes = strlen(utf8);
    size_t length;
    int error = xui_utf8_to_utf16(utf8, bytes, NULL, 0, &length);
    if (error) return HRESULT_FROM_WIN32(error);
    if (length >= ARRAYSIZE(text->local)) {
        wchar_t *buffer = malloc((length + 1) * sizeof(*buffer));
        if (!buffer) return E_OUTOFMEMORY;
        text->data = buffer;
    }
    error = xui_utf8_to_utf16(utf8, bytes, text->data, length, &length);
    if (error) return HRESULT_FROM_WIN32(error);
    text->data[length] = L'\0';
    text->length = (UINT32)length;
    return S_OK;
}

static void clear_formats(xui_d3d11_renderer *renderer)
{
    for (size_t i = 0; i < renderer->format_count; ++i) release_interface(renderer->formats[i].format);
    renderer->format_count = 0;
}

HRESULT xui_d3d11_create(IDXGIDevice *device, xui_d3d11_renderer **out)
{
    if (!out) return E_INVALIDARG;
    *out = NULL;
    if (!device) return E_INVALIDARG;
    xui_d3d11_renderer *renderer = calloc(1, sizeof(*renderer));
    if (!renderer) return E_OUTOFMEMORY;
    const HRESULT status = _xui_d2d_initialize(device, &renderer->context, &renderer->brush, &renderer->text_factory);
    if (SUCCEEDED(status)) *out = renderer;
    else xui_d3d11_destroy(renderer);
    return status;
}

HRESULT xui_d3d11_set_han_fallback(xui_d3d11_renderer *renderer, const wchar_t *family)
{
    if (!renderer || !family || !*family) return E_INVALIDARG;
    IDWriteFontFallback *fallback = NULL;
    const HRESULT status = _xui_dwrite_fallback(renderer->text_factory, family, &fallback);
    if (status == S_OK) {
        release_interface(renderer->han_fallback);
        renderer->han_fallback = fallback;
        clear_formats(renderer);
    } else {
        release_interface(fallback);
    }
    return status;
}

void xui_d3d11_destroy(xui_d3d11_renderer *renderer)
{
    if (!renderer) return;
    xui_d3d11_unbind_target(renderer);
    clear_formats(renderer);
    free(renderer->formats);
    release_interface(renderer->han_fallback);
    release_interface(renderer->text_factory);
    release_interface(renderer->brush);
    release_interface(renderer->context);
    free(renderer);
}

HRESULT xui_d3d11_bind_target(xui_d3d11_renderer *renderer, IDXGISurface *surface, float dpi)
{
    if (!renderer || !surface || !isfinite(dpi) || dpi <= 0) return E_INVALIDARG;
    const HRESULT status = _xui_d2d_bind(renderer->context, surface, dpi);
    if (SUCCEEDED(status)) {
        release_interface(renderer->swap_chain);
        renderer->swap_chain = NULL;
        renderer->has_target = true;
    }
    return status;
}

void xui_d3d11_unbind_target(xui_d3d11_renderer *renderer)
{
    if (renderer && renderer->has_target) {
        _xui_d2d_unbind(renderer->context);
        renderer->has_target = false;
        release_interface(renderer->swap_chain);
        renderer->swap_chain = NULL;
    }
}

bool xui_d3d11_window_viewport(HWND window, xui_d3d11_viewport *out)
{
    if (!out) return false;
    *out = (xui_d3d11_viewport){0};
    RECT client;
    if (!GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0 || IsIconic(window)) return false;
    const UINT dpi = GetDpiForWindow(window);
    if (!dpi) return false;
    *out = (xui_d3d11_viewport){(UINT)client.right, (UINT)client.bottom, dpi,
        client.right * 96.0f / dpi, client.bottom * 96.0f / dpi};
    return true;
}

HRESULT xui_d3d11_prepare_swap_target(xui_d3d11_renderer *renderer, IDXGISwapChain *swap_chain,
    UINT pixel_width, UINT pixel_height, UINT dpi)
{
    if (!renderer || !swap_chain || !pixel_width || !pixel_height || !dpi) return E_INVALIDARG;
    if (renderer->swap_chain == swap_chain && renderer->swap_width == pixel_width &&
        renderer->swap_height == pixel_height && renderer->swap_dpi == dpi) return S_FALSE;

    DXGI_SWAP_CHAIN_DESC desc;
    HRESULT status = IDXGISwapChain_GetDesc(swap_chain, &desc);
    if (FAILED(status)) return status;

    /* The current target may own the caller's last reference to this chain. */
    IDXGISwapChain_AddRef(swap_chain);
    xui_d3d11_unbind_target(renderer);
    if (desc.BufferDesc.Width != pixel_width || desc.BufferDesc.Height != pixel_height)
        status = IDXGISwapChain_ResizeBuffers(swap_chain, 0, pixel_width, pixel_height, DXGI_FORMAT_UNKNOWN, desc.Flags);
    IDXGISurface *surface = NULL;
    if (SUCCEEDED(status)) status = IDXGISwapChain_GetBuffer(swap_chain, 0, &IID_IDXGISurface, (void **)&surface);
    if (SUCCEEDED(status)) status = xui_d3d11_bind_target(renderer, surface, (float)dpi);
    release_interface(surface);
    if (FAILED(status)) {
        IDXGISwapChain_Release(swap_chain);
        return status;
    }
    renderer->swap_chain = swap_chain;
    renderer->swap_width = pixel_width;
    renderer->swap_height = pixel_height;
    renderer->swap_dpi = dpi;
    return S_OK;
}

HRESULT xui_d3d11_draw_swap_target(xui_d3d11_renderer *renderer, const xui_ui *ui)
{
    if (!renderer || !ui) return E_INVALIDARG;
    if (!renderer->swap_chain) return E_UNEXPECTED;
    const HRESULT status = xui_d3d11_draw(renderer, ui);
    if (status != D2DERR_RECREATE_TARGET) return status;

    IDXGISwapChain *chain = renderer->swap_chain;
    IDXGISwapChain_AddRef(chain);
    xui_d3d11_unbind_target(renderer);
    const HRESULT rebound = xui_d3d11_prepare_swap_target(renderer, chain,
        renderer->swap_width, renderer->swap_height, renderer->swap_dpi);
    IDXGISwapChain_Release(chain);
    return FAILED(rebound) ? rebound : xui_d3d11_draw(renderer, ui);
}

static HRESULT get_format(xui_d3d11_renderer *renderer, float size, xui_text_alignment alignment,
    IDWriteTextFormat **out)
{
    if (!isfinite(size) || size <= 0) return E_INVALIDARG;
    size_t first = 0, last = renderer->format_count;
    while (first < last) {
        const size_t middle = first + (last - first) / 2;
        const text_format entry = renderer->formats[middle];
        if (entry.size < size || (entry.size == size && entry.alignment < alignment)) first = middle + 1;
        else last = middle;
    }
    if (first < renderer->format_count && renderer->formats[first].size == size &&
        renderer->formats[first].alignment == alignment) {
        *out = renderer->formats[first].format;
        return S_OK;
    }
    if (renderer->format_count == renderer->format_capacity) {
        if (renderer->format_capacity > SIZE_MAX / sizeof(*renderer->formats) / 2) return E_OUTOFMEMORY;
        const size_t next = renderer->format_capacity ? renderer->format_capacity * 2 : 8;
        text_format *formats = realloc(renderer->formats, next * sizeof(*formats));
        if (!formats) return E_OUTOFMEMORY;
        renderer->formats = formats;
        renderer->format_capacity = next;
    }
    IDWriteTextFormat *format = NULL;
    const HRESULT status = _xui_dwrite_format(renderer->text_factory, renderer->han_fallback, size, alignment, &format);
    if (FAILED(status)) return status;
    memmove(renderer->formats + first + 1, renderer->formats + first, (renderer->format_count - first) * sizeof(*renderer->formats));
    renderer->formats[first] = (text_format){size, alignment, format};
    ++renderer->format_count;
    *out = format;
    return S_OK;
}

static HRESULT style_layout(IDWriteTextLayout *layout, const char *utf8, UINT32 units,
    float size, const xui_text_style *style)
{
    if (!style || !units) return S_OK;
    if (style->kind == XUI_TEXT_CODE) return _xui_dwrite_set_code(layout, units, size);
    if (style->kind == XUI_TEXT_HEADING) return _xui_dwrite_set_bold(layout, 0, units);
    if (!style->bold_count) return S_OK;

    const size_t length = strlen(utf8);
    size_t byte = 0, unit = 0;
    for (size_t i = 0; i < style->bold_count; ++i) {
        const xui_text_span span = style->bold[i];
        if (span.start < byte || span.end <= span.start || span.end > length) return E_INVALIDARG;
        size_t gap, count;
        if (!xui_utf8_utf16_length(utf8 + byte, span.start - byte, &gap) ||
            !xui_utf8_utf16_length(utf8 + span.start, span.end - span.start, &count)) return E_INVALIDARG;
        unit += gap;
        const HRESULT status = _xui_dwrite_set_bold(layout, (UINT32)unit, (UINT32)count);
        if (FAILED(status)) return status;
        byte = span.end;
        unit += count;
    }
    return S_OK;
}

static HRESULT make_text_layout(xui_d3d11_renderer *renderer, const char *utf8, float size, float width,
    float height, bool wrap, const xui_text_style *style, IDWriteTextLayout **out, UINT32 *units)
{
    *out = NULL;
    wide_text text;
    HRESULT status = decode(utf8, &text);
    IDWriteTextFormat *format;
    if (SUCCEEDED(status)) status = get_format(renderer, size, XUI_TEXT_LEADING, &format);
    if (SUCCEEDED(status)) status = _xui_dwrite_layout(renderer->text_factory, format, text.data, text.length,
        width, height, wrap, out);
    if (SUCCEEDED(status)) status = style_layout(*out, utf8, text.length, size, style);
    if (SUCCEEDED(status) && units) *units = text.length;
    if (FAILED(status)) {
        release_interface(*out);
        *out = NULL;
    }
    release_wide(&text);
    return status;
}

HRESULT xui_d3d11_measure_text(xui_d3d11_renderer *renderer, const char *text, float size, xui_point *extent)
{
    if (!renderer || !text || !extent) return E_INVALIDARG;
    IDWriteTextLayout *layout;
    HRESULT status = make_text_layout(renderer, text, size, FLT_MAX, FLT_MAX, false, NULL, &layout, NULL);
    if (SUCCEEDED(status)) status = _xui_dwrite_metrics(layout, extent);
    release_interface(layout);
    return status;
}

static void set_clip(void *context, xui_rect bounds)
{
    xui_d3d11_renderer *renderer = context;
    if (renderer->clip_active) _xui_d2d_pop_clip(renderer->context);
    _xui_d2d_push_clip(renderer->context, bounds);
    renderer->clip_active = true;
}

static void fill_rectangle(void *context, xui_rect bounds, xui_color color)
{
    xui_d3d11_renderer *renderer = context;
    _xui_d2d_fill(renderer->context, renderer->brush, bounds, 0, color);
}

static void fill_rounded(void *context, xui_rect bounds, float radius, xui_color color)
{
    xui_d3d11_renderer *renderer = context;
    _xui_d2d_fill(renderer->context, renderer->brush, bounds, radius, color);
}

static void stroke_rounded(void *context, xui_rect bounds, float radius, float width, xui_color color)
{
    xui_d3d11_renderer *renderer = context;
    _xui_d2d_stroke(renderer->context, renderer->brush, bounds, radius, width, color);
}

static void draw_texture(void *context, xui_texture texture, xui_rect source, xui_rect bounds)
{
    xui_d3d11_renderer *renderer = context;
    _xui_d2d_draw_bitmap(renderer->context, texture, source, bounds);
}

static bool measure_text(void *context, const char *text, float size, xui_point *extent)
{
    return SUCCEEDED(xui_d3d11_measure_text(context, text, size, extent));
}

static void draw_text(void *context, xui_rect bounds, const char *utf8, float size, xui_color color,
    xui_text_alignment alignment)
{
    xui_d3d11_renderer *renderer = context;
    if (!*utf8 || FAILED(renderer->result)) return;
    wide_text text;
    renderer->result = decode(utf8, &text);
    IDWriteTextFormat *format;
    if (SUCCEEDED(renderer->result)) renderer->result = get_format(renderer, size, alignment, &format);
    if (SUCCEEDED(renderer->result))
        _xui_d2d_draw_text(renderer->context, renderer->brush, text.data, text.length, format, bounds, color);
    release_wide(&text);
}

static void draw_bold_text(void *context, xui_rect bounds, const char *utf8, float size, xui_color color,
    xui_text_alignment alignment)
{
    xui_d3d11_renderer *renderer = context;
    if (!*utf8 || FAILED(renderer->result)) return;
    wide_text text;
    IDWriteTextFormat *format;
    IDWriteTextLayout *layout = NULL;
    renderer->result = decode(utf8, &text);
    if (SUCCEEDED(renderer->result)) renderer->result = get_format(renderer, size, alignment, &format);
    if (SUCCEEDED(renderer->result))
        renderer->result = _xui_dwrite_layout(renderer->text_factory, format, text.data, text.length,
            bounds.width, bounds.height, false, &layout);
    if (SUCCEEDED(renderer->result)) renderer->result = _xui_dwrite_set_bold(layout, 0, text.length);
    if (SUCCEEDED(renderer->result)) _xui_d2d_draw_layout(renderer->context, renderer->brush, layout, bounds, color);
    release_interface(layout);
    release_wide(&text);
}

HRESULT xui_d3d11_draw(xui_d3d11_renderer *renderer, const xui_ui *ui)
{
    if (!renderer || !ui) return E_INVALIDARG;
    if (!renderer->has_target) return E_UNEXPECTED;

    const xui_renderer callbacks = {
        renderer, set_clip, fill_rectangle, draw_text, measure_text, draw_texture, fill_rounded, draw_bold_text,
        stroke_rounded,
    };
    renderer->result = S_OK;
    _xui_d2d_begin(renderer->context);
    xui_draw(ui, &callbacks);
    if (renderer->clip_active) {
        _xui_d2d_pop_clip(renderer->context);
        renderer->clip_active = false;
    }
    const HRESULT status = _xui_d2d_end(renderer->context);
    return FAILED(status) ? status : renderer->result;
}

static bool hit_text(void *context, const char *utf8, float size, xui_rect bounds,
    xui_point point, size_t *offset, bool wrap, const xui_text_style *style)
{
    *offset = 0;
    if (!*utf8) return true;
    UINT32 units;
    IDWriteTextLayout *layout;
    HRESULT status = make_text_layout(context, utf8, size, bounds.width, bounds.height, wrap, style, &layout, &units);
    size_t position;
    if (SUCCEEDED(status)) status = _xui_dwrite_hit(layout, (xui_point){point.x - bounds.x, point.y - bounds.y}, &position);
    release_interface(layout);
    return SUCCEEDED(status) && position <= units &&
        xui_utf8_offset_from_utf16(utf8, strlen(utf8), position, false, offset);
}

static bool text_range(void *context, const char *utf8, float size, xui_rect bounds, size_t start, size_t end,
    xui_text_rect_fn emit, void *emit_context, bool wrap, const xui_text_style *style)
{
    if (!emit || start >= end || end > strlen(utf8)) return false;
    size_t first, selected;
    if (!xui_utf8_utf16_length(utf8, start, &first) ||
        !xui_utf8_utf16_length(utf8 + start, end - start, &selected)) return false;
    IDWriteTextLayout *layout;
    const HRESULT status = make_text_layout(context, utf8, size, bounds.width, bounds.height, wrap, style, &layout, NULL);
    const bool ok = SUCCEEDED(status) &&
        _xui_dwrite_range(layout, (UINT32)first, (UINT32)selected, bounds, emit, emit_context);
    release_interface(layout);
    return ok;
}

static bool plain_hit(void *context, const char *text, float size, xui_rect bounds, xui_point point, size_t *offset)
{
    return hit_text(context, text, size, bounds, point, offset, false, NULL);
}

static bool plain_range(void *context, const char *text, float size, xui_rect bounds, size_t start, size_t end,
    xui_text_rect_fn emit, void *emit_context)
{
    return text_range(context, text, size, bounds, start, end, emit, emit_context, false, NULL);
}

xui_text_geometry xui_d3d11_text_geometry(xui_d3d11_renderer *renderer)
{
    return renderer ? (xui_text_geometry){renderer, plain_hit, plain_range} : (xui_text_geometry){0};
}

static bool styled_hit(void *context, const char *text, float size, xui_rect bounds, xui_point point,
    size_t *offset, const xui_text_style *style)
{
    return hit_text(context, text, size, bounds, point, offset, true, style);
}

static bool styled_range(void *context, const char *text, float size, xui_rect bounds, size_t start, size_t end,
    xui_text_rect_fn emit, void *emit_context, const xui_text_style *style)
{
    return text_range(context, text, size, bounds, start, end, emit, emit_context, true, style);
}

static bool wrapped_hit(void *context, const char *text, float size, xui_rect bounds, xui_point point, size_t *offset)
{
    return styled_hit(context, text, size, bounds, point, offset, NULL);
}

static bool wrapped_range(void *context, const char *text, float size, xui_rect bounds, size_t start, size_t end,
    xui_text_rect_fn emit, void *emit_context)
{
    return styled_range(context, text, size, bounds, start, end, emit, emit_context, NULL);
}

static float styled_height(void *context, const char *text, float size, float width, const xui_text_style *style)
{
    IDWriteTextLayout *layout;
    HRESULT status = make_text_layout(context, text, size, width, FLT_MAX, true, style, &layout, NULL);
    xui_point extent;
    if (SUCCEEDED(status)) status = _xui_dwrite_metrics(layout, &extent);
    release_interface(layout);
    return SUCCEEDED(status) ? ceilf(extent.y) : 0;
}

static void draw_styled(void *context, const char *utf8, float size, xui_rect bounds, xui_color color,
    const xui_text_style *style)
{
    xui_d3d11_renderer *renderer = context;
    if (!*utf8 || FAILED(renderer->result)) return;
    IDWriteTextLayout *layout;
    renderer->result = make_text_layout(renderer, utf8, size, bounds.width, bounds.height, true, style, &layout, NULL);
    if (style && SUCCEEDED(renderer->result)) {
        size_t byte = 0, unit = 0;
        for (size_t i = 0; i < style->color_count; ++i) {
            const xui_text_color_span span = style->colors[i];
            size_t gap, count;
            if (!xui_utf8_utf16_length(utf8 + byte, span.range.start - byte, &gap) ||
                !xui_utf8_utf16_length(utf8 + span.range.start, span.range.end - span.range.start, &count)) break;
            unit += gap;
            renderer->result = _xui_dwrite_set_color(renderer->context, layout, (UINT32)unit, (UINT32)count, span.color);
            if (FAILED(renderer->result)) break;
            unit += count;
            byte = span.range.end;
        }
    }
    if (SUCCEEDED(renderer->result)) _xui_d2d_draw_layout(renderer->context, renderer->brush, layout, bounds, color);
    release_interface(layout);
}

static float wrapped_height(void *context, const char *text, float size, float width)
{
    return styled_height(context, text, size, width, NULL);
}

static void draw_wrapped(void *context, const char *text, float size, xui_rect bounds, xui_color color)
{
    draw_styled(context, text, size, bounds, color, NULL);
}

static float unwrapped_width(void *context, const char *text, float size)
{
    xui_point extent;
    return measure_text(context, text, size, &extent) ? ceilf(extent.x) : 0;
}

xui_text_layout xui_d3d11_wrapped_text_layout(xui_d3d11_renderer *renderer)
{
    return renderer ? (xui_text_layout){
        {renderer, wrapped_hit, wrapped_range}, wrapped_height, draw_wrapped, unwrapped_width,
        {styled_height, draw_styled, styled_hit, styled_range},
    } : (xui_text_layout){0};
}

HRESULT xui_d3d11_create_texture(xui_d3d11_renderer *renderer, const void *pixels, size_t byte_count,
    uint32_t width, uint32_t height, uint32_t pitch, xui_texture *out)
{
    if (!out) return E_INVALIDARG;
    *out = NULL;
    if (!renderer || !xui_valid_rgba8(pixels, byte_count, width, height, pitch)) return E_INVALIDARG;
    return _xui_d2d_upload(renderer->context, pixels, width, height, pitch, out);
}

void xui_d3d11_destroy_texture(xui_texture texture) { release_interface(texture); }

HRESULT xui_d3d11_create_window_swap_chain(HWND window, bool native_children, ID3D11Device **device,
    ID3D11DeviceContext **context, IDXGIDevice **dxgi, IDXGISwapChain1 **swap_chain)
{
    if (!device || !context || !dxgi || !swap_chain) return E_INVALIDARG;
    *device = NULL;
    *context = NULL;
    *dxgi = NULL;
    *swap_chain = NULL;
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT status = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, flags,
        NULL, 0, D3D11_SDK_VERSION, device, NULL, context);
    if (FAILED(status)) {
        release_interface(*device);
        release_interface(*context);
        *device = NULL;
        *context = NULL;
        status = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, flags, NULL, 0, D3D11_SDK_VERSION,
            device, NULL, context);
    }
    IDXGIAdapter *adapter = NULL;
    IDXGIFactory2 *factory = NULL;
    if (SUCCEEDED(status)) status = ID3D11Device_QueryInterface(*device, &IID_IDXGIDevice, (void **)dxgi);
    if (SUCCEEDED(status)) status = IDXGIDevice_GetAdapter(*dxgi, &adapter);
    if (SUCCEEDED(status)) status = IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory);
    if (SUCCEEDED(status)) {
        const DXGI_SWAP_CHAIN_DESC1 desc = {
            .Format = DXGI_FORMAT_B8G8R8A8_UNORM,
            .SampleDesc = {1, 0},
            .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT,
            .BufferCount = native_children ? 1 : 2,
            .SwapEffect = native_children ? DXGI_SWAP_EFFECT_DISCARD : DXGI_SWAP_EFFECT_FLIP_DISCARD,
        };
        status = IDXGIFactory2_CreateSwapChainForHwnd(factory, (IUnknown *)*device, window, &desc, NULL, NULL, swap_chain);
    }
    if (SUCCEEDED(status)) status = IDXGIFactory2_MakeWindowAssociation(factory, window, DXGI_MWA_NO_ALT_ENTER);
    release_interface(factory);
    release_interface(adapter);
    if (FAILED(status)) {
        release_interface(*swap_chain);
        release_interface(*dxgi);
        release_interface(*context);
        release_interface(*device);
        *swap_chain = NULL;
        *dxgi = NULL;
        *context = NULL;
        *device = NULL;
    }
    return status;
}

HRESULT xui_d3d11_readback(IDXGISwapChain *swap_chain, uint32_t **pixels, UINT *width, UINT *height)
{
    if (!swap_chain || !pixels || !width || !height) return E_INVALIDARG;
    *pixels = NULL;
    *width = *height = 0;
    ID3D11Texture2D *buffer = NULL, *staging = NULL;
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    uint32_t *copy = NULL;
    D3D11_TEXTURE2D_DESC desc;
    HRESULT status = IDXGISwapChain_GetBuffer(swap_chain, 0, &IID_ID3D11Texture2D, (void **)&buffer);
    if (FAILED(status)) return status;
    ID3D11Texture2D_GetDesc(buffer, &desc);
    if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM || !desc.Width || !desc.Height ||
        SIZE_MAX / sizeof(*copy) / desc.Width < desc.Height) {
        status = E_INVALIDARG;
        goto done;
    }
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ID3D11Texture2D_GetDevice(buffer, &device);
    ID3D11Device_GetImmediateContext(device, &context);
    status = ID3D11Device_CreateTexture2D(device, &desc, NULL, &staging);
    if (FAILED(status)) goto done;
    const size_t pitch = (size_t)desc.Width * sizeof(*copy);
    copy = malloc(pitch * desc.Height);
    if (!copy) {
        status = E_OUTOFMEMORY;
        goto done;
    }
    ID3D11DeviceContext_CopyResource(context, (ID3D11Resource *)staging, (ID3D11Resource *)buffer);
    D3D11_MAPPED_SUBRESOURCE mapped;
    status = ID3D11DeviceContext_Map(context, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(status)) goto done;
    for (UINT row = 0; row < desc.Height; ++row) {
        memcpy((char *)copy + row * pitch, (const char *)mapped.pData + (size_t)row * mapped.RowPitch, pitch);
    }
    ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)staging, 0);
    *width = desc.Width;
    *height = desc.Height;
    *pixels = copy;
    copy = NULL;

done:
    free(copy);
    release_interface(context);
    release_interface(device);
    release_interface(staging);
    release_interface(buffer);
    return status;
}

struct xui_win32_surface {
    IDXGISwapChain1 *chain;
    xui_d3d11_renderer *renderer;
};

HRESULT xui_win32_surface_create(HWND window, xui_win32_surface **out)
{
    if (!out) return E_INVALIDARG;
    *out = NULL;
    xui_win32_surface *surface = calloc(1, sizeof(*surface));
    if (!surface) return E_OUTOFMEMORY;
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    IDXGIDevice *dxgi;
    HRESULT status = xui_d3d11_create_window_swap_chain(window, false, &device, &context, &dxgi, &surface->chain);
    if (SUCCEEDED(status)) status = xui_d3d11_create(dxgi, &surface->renderer);
    if (SUCCEEDED(status)) status = xui_d3d11_set_han_fallback(surface->renderer, L"Noto Sans SC");
    release_interface(dxgi);
    release_interface(context);
    release_interface(device);
    if (FAILED(status)) xui_win32_surface_destroy(surface);
    else *out = surface;
    return status;
}

void xui_win32_surface_destroy(xui_win32_surface *surface)
{
    if (!surface) return;
    xui_d3d11_destroy(surface->renderer);
    release_interface(surface->chain);
    free(surface);
}

xui_text_layout xui_win32_surface_text_layout(xui_win32_surface *surface)
{
    return xui_d3d11_wrapped_text_layout(surface->renderer);
}

HRESULT xui_win32_surface_create_texture(xui_win32_surface *surface, const void *pixels,
    size_t byte_count, uint32_t width, uint32_t height, uint32_t pitch, xui_texture *out)
{
    return xui_d3d11_create_texture(surface ? surface->renderer : NULL, pixels, byte_count,
        width, height, pitch, out);
}

HRESULT xui_win32_surface_draw(xui_win32_surface *surface, HWND window, xui_ui *ui)
{
    xui_d3d11_viewport viewport;
    if (!surface) return E_INVALIDARG;
    if (!xui_d3d11_window_viewport(window, &viewport)) return S_FALSE;
    HRESULT status = xui_d3d11_prepare_swap_target(surface->renderer, (IDXGISwapChain *)surface->chain,
        viewport.pixel_width, viewport.pixel_height, viewport.dpi);
    if (SUCCEEDED(status)) status = xui_d3d11_draw_swap_target(surface->renderer, ui);
    return FAILED(status) ? status : IDXGISwapChain1_Present(surface->chain, 0, 0);
}
