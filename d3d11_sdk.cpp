#include "d3d11_sdk.h"

#include <d2d1_1.h>
#include <dwrite_3.h>
#include <stdlib.h>

static D2D1_RECT_F device_rect(xui_rect bounds)
{
    return {bounds.x, bounds.y, bounds.x + bounds.width, bounds.y + bounds.height};
}

static D2D1_COLOR_F device_color(xui_color color)
{
    const float channel = 1.0f / 255.0f;
    return {color.r * channel, color.g * channel, color.b * channel, color.a * channel};
}

HRESULT xui_d2d_initialize(IDXGIDevice *dxgi, ID2D1DeviceContext **context,
    ID2D1SolidColorBrush **brush, IDWriteFactory **text_factory)
{
    ID2D1Factory1 *factory = NULL;
    ID2D1Device *device = NULL;
    HRESULT status = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
        NULL, (void **)&factory);
    if (SUCCEEDED(status)) status = factory->CreateDevice(dxgi, &device);
    if (SUCCEEDED(status)) status = device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, context);
    if (SUCCEEDED(status)) {
        const D2D1_COLOR_F white = {1, 1, 1, 1};
        status = (*context)->CreateSolidColorBrush(&white, NULL, brush);
    }
    if (SUCCEEDED(status)) status = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
        (IUnknown **)text_factory);
    if (SUCCEEDED(status)) (*context)->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (device) device->Release();
    if (factory) factory->Release();
    return status;
}

HRESULT xui_d2d_bind(ID2D1DeviceContext *context, IDXGISurface *surface, float dpi)
{
    D2D1_BITMAP_PROPERTIES1 properties = {};
    properties.pixelFormat = {DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_IGNORE};
    properties.dpiX = properties.dpiY = dpi;
    properties.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    ID2D1Bitmap1 *target = NULL;
    const HRESULT status = context->CreateBitmapFromDxgiSurface(surface, &properties, &target);
    if (SUCCEEDED(status)) {
        context->SetTarget(target);
        context->SetDpi(dpi, dpi);
    }
    if (target) target->Release();
    return status;
}

void xui_d2d_unbind(ID2D1DeviceContext *context) { context->SetTarget(NULL); }
void xui_d2d_begin(ID2D1DeviceContext *context) { context->BeginDraw(); }
HRESULT xui_d2d_end(ID2D1DeviceContext *context) { return context->EndDraw(NULL, NULL); }
void xui_d2d_pop_clip(ID2D1DeviceContext *context) { context->PopAxisAlignedClip(); }

void xui_d2d_push_clip(ID2D1DeviceContext *context, xui_rect bounds)
{
    const D2D1_RECT_F rectangle = device_rect(bounds);
    context->PushAxisAlignedClip(&rectangle, D2D1_ANTIALIAS_MODE_ALIASED);
}

void xui_d2d_fill(ID2D1DeviceContext *context, ID2D1SolidColorBrush *brush, xui_rect bounds,
    float radius, xui_color color)
{
    const D2D1_COLOR_F ink = device_color(color);
    const D2D1_RECT_F rectangle = device_rect(bounds);
    brush->SetColor(&ink);
    if (radius > 0) {
        const D2D1_ROUNDED_RECT rounded = {rectangle, radius, radius};
        context->FillRoundedRectangle(&rounded, brush);
    } else {
        context->FillRectangle(&rectangle, brush);
    }
}

void xui_d2d_draw_bitmap(ID2D1DeviceContext *context, xui_texture texture, xui_rect source, xui_rect bounds)
{
    const D2D1_RECT_F src = device_rect(source), dest = device_rect(bounds);
    context->DrawBitmap((ID2D1Bitmap *)texture, &dest, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR, &src, NULL);
}

void xui_d2d_draw_text(ID2D1DeviceContext *context, ID2D1SolidColorBrush *brush, const wchar_t *text,
    UINT32 length, IDWriteTextFormat *format, xui_rect bounds, xui_color color)
{
    const D2D1_COLOR_F ink = device_color(color);
    const D2D1_RECT_F rectangle = device_rect(bounds);
    brush->SetColor(&ink);
    context->DrawText(text, length, format, &rectangle, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP,
        DWRITE_MEASURING_MODE_NATURAL);
}

void xui_d2d_draw_layout(ID2D1DeviceContext *context, ID2D1SolidColorBrush *brush, IDWriteTextLayout *layout,
    xui_rect bounds, xui_color color)
{
    const D2D1_COLOR_F ink = device_color(color);
    const D2D1_POINT_2F origin = {bounds.x, bounds.y};
    brush->SetColor(&ink);
    context->DrawTextLayout(origin, layout, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

HRESULT xui_d2d_upload(ID2D1DeviceContext *context, const void *pixels, uint32_t width, uint32_t height,
    uint32_t pitch, xui_texture *out)
{
    D2D1_BITMAP_PROPERTIES1 properties = {};
    properties.pixelFormat = {DXGI_FORMAT_R8G8B8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
    properties.dpiX = properties.dpiY = 96;
    ID2D1Bitmap1 *texture = NULL;
    const HRESULT status = context->CreateBitmap({width, height}, pixels, pitch, &properties, &texture);
    if (SUCCEEDED(status)) *out = texture;
    else if (texture) texture->Release();
    return status;
}

HRESULT xui_dwrite_fallback(IDWriteFactory *text_factory, const wchar_t *family, IDWriteFontFallback **out)
{
    IDWriteFactory2 *factory = NULL;
    if (FAILED(text_factory->QueryInterface(IID_PPV_ARGS(&factory)))) return S_FALSE;
    IDWriteFontCollection *fonts = NULL;
    IDWriteFontFallback *system = NULL;
    IDWriteFontFallbackBuilder *builder = NULL;
    UINT32 index = 0;
    BOOL found = FALSE;
    const DWRITE_UNICODE_RANGE han[] = {
        {0x3400, 0x4dbf}, {0x4e00, 0x9fff}, {0xf900, 0xfaff}, {0x20000, 0x2fa1f}, {0x30000, 0x323af},
    };

    HRESULT status = factory->GetSystemFontCollection(&fonts);
    if (SUCCEEDED(status)) status = fonts->FindFamilyName(family, &index, &found);
    if (FAILED(status)) goto done;
    if (!found) { status = S_FALSE; goto done; }
    status = factory->GetSystemFontFallback(&system);
    if (SUCCEEDED(status)) status = factory->CreateFontFallbackBuilder(&builder);
    /* Prefer the specified Han face and preserve native fallback for remaining glyphs. */
    if (SUCCEEDED(status)) status = builder->AddMapping(han, ARRAYSIZE(han), &family, 1, fonts, NULL, NULL, 1.0f);
    if (SUCCEEDED(status)) status = builder->AddMappings(system);
    if (SUCCEEDED(status)) status = builder->CreateFontFallback(out);
done:
    if (builder) builder->Release();
    if (system) system->Release();
    if (fonts) fonts->Release();
    factory->Release();
    return status;
}

HRESULT xui_dwrite_format(IDWriteFactory *factory, IDWriteFontFallback *fallback, float size,
    xui_text_alignment alignment, IDWriteTextFormat **out)
{
    IDWriteTextFormat *format = NULL;
    HRESULT status = factory->CreateTextFormat(L"Segoe UI", NULL, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &format);
    if (SUCCEEDED(status) && fallback) {
        IDWriteTextFormat1 *format1 = NULL;
        status = format->QueryInterface(IID_PPV_ARGS(&format1));
        if (SUCCEEDED(status)) {
            status = format1->SetFontFallback(fallback);
            format1->Release();
        }
    }
    if (FAILED(status)) {
        if (format) format->Release();
        return status;
    }
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    format->SetTextAlignment(alignment == XUI_TEXT_CENTER ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
    *out = format;
    return S_OK;
}

HRESULT xui_dwrite_layout(IDWriteFactory *factory, IDWriteTextFormat *format, const wchar_t *text,
    UINT32 length, float width, float height, bool wrap, IDWriteTextLayout **out)
{
    HRESULT status = factory->CreateTextLayout(text, length, format, width, height, out);
    if (FAILED(status) || !wrap) return status;
    status = (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK);
    if (FAILED(status)) return status;

    /* Scale natural line metrics so fallback fonts keep their required space. */
    IDWriteTextLayout3 *layout3 = NULL;
    if (SUCCEEDED((*out)->QueryInterface(IID_PPV_ARGS(&layout3)))) {
        const DWRITE_LINE_SPACING spacing = {DWRITE_LINE_SPACING_METHOD_PROPORTIONAL, 1.25f, 1.25f,
            0.5f, DWRITE_FONT_LINE_GAP_USAGE_DEFAULT};
        status = layout3->SetLineSpacing(&spacing);
        layout3->Release();
    }
    return status;
}

HRESULT xui_dwrite_set_bold(IDWriteTextLayout *layout, UINT32 start, UINT32 length)
{
    return layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, {start, length});
}

HRESULT xui_dwrite_set_code(IDWriteTextLayout *layout, UINT32 length, float size)
{
    const HRESULT status = layout->SetFontFamilyName(L"Consolas", {0, length});
    return FAILED(status) ? status : layout->SetIncrementalTabStop(size * 2.4f);
}

HRESULT xui_dwrite_metrics(IDWriteTextLayout *layout, xui_point *extent)
{
    DWRITE_TEXT_METRICS metrics;
    const HRESULT status = layout->GetMetrics(&metrics);
    if (SUCCEEDED(status)) *extent = {metrics.widthIncludingTrailingWhitespace, metrics.height};
    return status;
}

HRESULT xui_dwrite_hit(IDWriteTextLayout *layout, xui_point point, size_t *position)
{
    BOOL trailing = FALSE, inside = FALSE;
    DWRITE_HIT_TEST_METRICS hit;
    const HRESULT status = layout->HitTestPoint(point.x, point.y, &trailing, &inside, &hit);
    if (SUCCEEDED(status)) *position = (size_t)hit.textPosition + (trailing ? hit.length : 0);
    return status;
}

bool xui_dwrite_range(IDWriteTextLayout *layout, UINT32 start, UINT32 length, xui_rect bounds,
    xui_text_rect_fn emit, void *emit_context)
{
    DWRITE_HIT_TEST_METRICS local[8];
    DWRITE_HIT_TEST_METRICS *rectangles = local;
    UINT32 count = 0;
    HRESULT status = layout->HitTestTextRange(start, length, bounds.x, bounds.y, local, ARRAYSIZE(local), &count);
    if (status == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) && count > ARRAYSIZE(local)) {
        if ((size_t)count > SIZE_MAX / sizeof(*rectangles)) return false;
        rectangles = (DWRITE_HIT_TEST_METRICS *)malloc((size_t)count * sizeof(*rectangles));
        if (!rectangles) return false;
        status = layout->HitTestTextRange(start, length, bounds.x, bounds.y, rectangles, count, &count);
    }
    if (SUCCEEDED(status)) {
        for (UINT32 i = 0; i < count; ++i) {
            const DWRITE_HIT_TEST_METRICS *rect = &rectangles[i];
            emit(emit_context, {rect->left, rect->top, rect->width, rect->height});
        }
    }
    if (rectangles != local) free(rectangles);
    return SUCCEEDED(status);
}
