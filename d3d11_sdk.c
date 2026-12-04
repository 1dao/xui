#include "d3d11_sdk.inl"

#include <initguid.h>
#include <stdlib.h>

/* MinGW headers omit the Windows SDK annotation used by the generated C bindings. */
#ifndef WIN_NOEXCEPT
#define WIN_NOEXCEPT
#endif
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunknown-pragmas"
#endif
#include "3rd/c_d2d_dwrite/cdwrite.h"
#include "3rd/c_d2d_dwrite/cd2d.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

static D2D_RECT_F device_rect(xui_rect bounds)
{
    return (D2D_RECT_F){bounds.x, bounds.y, bounds.x + bounds.width, bounds.y + bounds.height};
}

static D2D1_COLOR_F device_color(xui_color color)
{
    const float channel = 1.0f / 255.0f;
    return (D2D1_COLOR_F){color.r * channel, color.g * channel, color.b * channel, color.a * channel};
}

HRESULT _xui_d2d_initialize(IDXGIDevice *dxgi, ID2D1DeviceContext **context,
    ID2D1SolidColorBrush **brush, IDWriteFactory **text_factory)
{
    ID2D1Factory1 *factory = NULL;
    ID2D1Device *device = NULL;
    HRESULT status = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory1,
        NULL, (void **)&factory);
    if (SUCCEEDED(status)) status = ID2D1Factory1_CreateDevice(factory, dxgi, &device);
    if (SUCCEEDED(status)) status = ID2D1Device_CreateDeviceContext(device, D2D1_DEVICE_CONTEXT_OPTIONS_NONE, context);
    if (SUCCEEDED(status)) {
        const D2D1_COLOR_F white = {1, 1, 1, 1};
        status = ID2D1DeviceContext_CreateSolidColorBrush(*context, &white, NULL, brush);
    }
    if (SUCCEEDED(status)) status = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory,
        (void **)text_factory);
    if (SUCCEEDED(status)) ID2D1DeviceContext_SetTextAntialiasMode(*context, D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (device) ID2D1Device_Release(device);
    if (factory) ID2D1Factory1_Release(factory);
    return status;
}

HRESULT _xui_d2d_bind(ID2D1DeviceContext *context, IDXGISurface *surface, float dpi)
{
    D2D1_BITMAP_PROPERTIES1 properties = {0};
    properties.pixelFormat = (D2D1_PIXEL_FORMAT){DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_IGNORE};
    properties.dpiX = properties.dpiY = dpi;
    properties.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    ID2D1Bitmap1 *target = NULL;
    const HRESULT status = ID2D1DeviceContext_CreateBitmapFromDxgiSurface(context, surface, &properties, &target);
    if (SUCCEEDED(status)) {
        ID2D1DeviceContext_SetTarget(context, (ID2D1Image *)target);
        ID2D1DeviceContext_SetDpi(context, dpi, dpi);
    }
    if (target) ID2D1Bitmap1_Release(target);
    return status;
}

void _xui_d2d_unbind(ID2D1DeviceContext *context) { ID2D1DeviceContext_SetTarget(context, NULL); }
void _xui_d2d_begin(ID2D1DeviceContext *context) { ID2D1DeviceContext_BeginDraw(context); }
HRESULT _xui_d2d_end(ID2D1DeviceContext *context) { return ID2D1DeviceContext_EndDraw(context, NULL, NULL); }
void _xui_d2d_pop_clip(ID2D1DeviceContext *context) { ID2D1DeviceContext_PopAxisAlignedClip(context); }

void _xui_d2d_push_clip(ID2D1DeviceContext *context, xui_rect bounds)
{
    const D2D_RECT_F rectangle = device_rect(bounds);
    ID2D1DeviceContext_PushAxisAlignedClip(context, &rectangle, D2D1_ANTIALIAS_MODE_ALIASED);
}

void _xui_d2d_fill(ID2D1DeviceContext *context, ID2D1SolidColorBrush *brush, xui_rect bounds,
    float radius, xui_color color)
{
    const D2D1_COLOR_F ink = device_color(color);
    const D2D_RECT_F rectangle = device_rect(bounds);
    ID2D1SolidColorBrush_SetColor(brush, &ink);
    if (radius > 0) {
        const D2D1_ROUNDED_RECT rounded = {rectangle, radius, radius};
        ID2D1DeviceContext_FillRoundedRectangle(context, &rounded, (ID2D1Brush *)brush);
    } else {
        ID2D1DeviceContext_FillRectangle(context, &rectangle, (ID2D1Brush *)brush);
    }
}

void _xui_d2d_stroke(ID2D1DeviceContext *context, ID2D1SolidColorBrush *brush, xui_rect bounds,
    float radius, float width, xui_color color)
{
    if (width * 2 >= bounds.width || width * 2 >= bounds.height) {
        _xui_d2d_fill(context, brush, bounds, radius, color);
        return;
    }
    const D2D1_COLOR_F ink = device_color(color);
    ID2D1SolidColorBrush_SetColor(brush, &ink);
    const float inset = width / 2;
    const D2D_RECT_F path = {bounds.x + inset, bounds.y + inset,
        bounds.x + bounds.width - inset, bounds.y + bounds.height - inset};
    if (radius == 0) {
        ID2D1DeviceContext_DrawRectangle(context, &path, (ID2D1Brush *)brush, width, NULL);
        return;
    }
    if (radius >= width) {
        const D2D1_ROUNDED_RECT rounded = {path, radius - inset, radius - inset};
        ID2D1DeviceContext_DrawRoundedRectangle(context, &rounded, (ID2D1Brush *)brush, width, NULL);
        return;
    }

    /* A thick outline can have rounded outer corners and square inner corners. */
    ID2D1Factory *factory = NULL;
    ID2D1DeviceContext_GetFactory(context, &factory);
    const D2D1_ROUNDED_RECT outer_bounds = {device_rect(bounds), radius, radius};
    const D2D_RECT_F inner_bounds = {bounds.x + width, bounds.y + width,
        bounds.x + bounds.width - width, bounds.y + bounds.height - width};
    ID2D1RoundedRectangleGeometry *outer = NULL;
    ID2D1RectangleGeometry *inner = NULL;
    ID2D1GeometryGroup *ring = NULL;
    HRESULT status = ID2D1Factory_CreateRoundedRectangleGeometry(factory, &outer_bounds, &outer);
    if (SUCCEEDED(status)) status = ID2D1Factory_CreateRectangleGeometry(factory, &inner_bounds, &inner);
    if (SUCCEEDED(status)) {
        ID2D1Geometry *parts[] = {(ID2D1Geometry *)outer, (ID2D1Geometry *)inner};
        status = ID2D1Factory_CreateGeometryGroup(factory, D2D1_FILL_MODE_ALTERNATE, parts, 2, &ring);
    }
    if (SUCCEEDED(status)) ID2D1DeviceContext_FillGeometry(context, (ID2D1Geometry *)ring, (ID2D1Brush *)brush, NULL);
    if (ring) ID2D1GeometryGroup_Release(ring);
    if (inner) ID2D1RectangleGeometry_Release(inner);
    if (outer) ID2D1RoundedRectangleGeometry_Release(outer);
    ID2D1Factory_Release(factory);
}

void _xui_d2d_draw_bitmap(ID2D1DeviceContext *context, xui_texture texture, xui_rect source, xui_rect bounds)
{
    const D2D_RECT_F src = device_rect(source), dest = device_rect(bounds);
    ID2D1DeviceContext_DrawBitmap1(context, (ID2D1Bitmap *)texture, &dest, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR, &src, NULL);
}

void _xui_d2d_draw_text(ID2D1DeviceContext *context, ID2D1SolidColorBrush *brush, const wchar_t *text,
    UINT32 length, IDWriteTextFormat *format, xui_rect bounds, xui_color color)
{
    const D2D1_COLOR_F ink = device_color(color);
    const D2D_RECT_F rectangle = device_rect(bounds);
    ID2D1SolidColorBrush_SetColor(brush, &ink);
    ID2D1DeviceContext_DrawText(context, text, length, format, &rectangle, (ID2D1Brush *)brush, D2D1_DRAW_TEXT_OPTIONS_CLIP,
        DWRITE_MEASURING_MODE_NATURAL);
}

HRESULT _xui_dwrite_set_color(ID2D1DeviceContext *context, IDWriteTextLayout *layout,
    UINT32 start, UINT32 length, xui_color color)
{
    const D2D1_COLOR_F ink = device_color(color);
    ID2D1SolidColorBrush *brush = NULL;
    HRESULT status = ID2D1DeviceContext_CreateSolidColorBrush(context, &ink, NULL, &brush);
    if (SUCCEEDED(status)) {
        const DWRITE_TEXT_RANGE range = {start, length};
        status = IDWriteTextLayout_SetDrawingEffect(layout, (IUnknown *)brush, range);
        ID2D1SolidColorBrush_Release(brush);
    }
    return status;
}

void _xui_d2d_draw_layout(ID2D1DeviceContext *context, ID2D1SolidColorBrush *brush, IDWriteTextLayout *layout,
    xui_rect bounds, xui_color color)
{
    const D2D1_COLOR_F ink = device_color(color);
    const D2D_POINT_2F origin = {bounds.x, bounds.y};
    ID2D1SolidColorBrush_SetColor(brush, &ink);
    ID2D1DeviceContext_DrawTextLayout(context, origin, layout, (ID2D1Brush *)brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

HRESULT _xui_d2d_upload(ID2D1DeviceContext *context, const void *pixels, uint32_t width, uint32_t height,
    uint32_t pitch, xui_texture *out)
{
    D2D1_BITMAP_PROPERTIES1 properties = {0};
    properties.pixelFormat = (D2D1_PIXEL_FORMAT){DXGI_FORMAT_R8G8B8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
    properties.dpiX = properties.dpiY = 96;
    ID2D1Bitmap1 *texture = NULL;
    const HRESULT status = ID2D1DeviceContext_CreateBitmap1(context, (D2D_SIZE_U){width, height}, pixels, pitch, &properties, &texture);
    if (SUCCEEDED(status)) *out = texture;
    else if (texture) ID2D1Bitmap1_Release(texture);
    return status;
}

HRESULT _xui_dwrite_fallback(IDWriteFactory *text_factory, const wchar_t *family, IDWriteFontFallback **out)
{
    IDWriteFactory2 *factory = NULL;
    if (FAILED(IDWriteFactory_QueryInterface(text_factory, &IID_IDWriteFactory2, (void **)&factory))) return S_FALSE;
    IDWriteFontCollection *fonts = NULL;
    IDWriteFontFallback *system = NULL;
    IDWriteFontFallbackBuilder *builder = NULL;
    UINT32 index = 0;
    BOOL found = FALSE;
    const DWRITE_UNICODE_RANGE han[] = {
        {0x3400, 0x4dbf}, {0x4e00, 0x9fff}, {0xf900, 0xfaff}, {0x20000, 0x2fa1f}, {0x30000, 0x323af},
    };

    HRESULT status = IDWriteFactory2_GetSystemFontCollection(factory, &fonts, FALSE);
    if (SUCCEEDED(status)) status = IDWriteFontCollection_FindFamilyName(fonts, family, &index, &found);
    if (FAILED(status)) goto done;
    if (!found) { status = S_FALSE; goto done; }
    status = IDWriteFactory2_GetSystemFontFallback(factory, &system);
    if (SUCCEEDED(status)) status = IDWriteFactory2_CreateFontFallbackBuilder(factory, &builder);
    /* Prefer the specified Han face and preserve native fallback for remaining glyphs. */
    if (SUCCEEDED(status)) status = IDWriteFontFallbackBuilder_AddMapping(builder, han, ARRAYSIZE(han), &family, 1, fonts, NULL, NULL, 1.0f);
    if (SUCCEEDED(status)) status = IDWriteFontFallbackBuilder_AddMappings(builder, system);
    if (SUCCEEDED(status)) status = IDWriteFontFallbackBuilder_CreateFontFallback(builder, out);
done:
    if (builder) IDWriteFontFallbackBuilder_Release(builder);
    if (system) IDWriteFontFallback_Release(system);
    if (fonts) IDWriteFontCollection_Release(fonts);
    IDWriteFactory2_Release(factory);
    return status;
}

HRESULT _xui_dwrite_format(IDWriteFactory *factory, IDWriteFontFallback *fallback, float size,
    xui_text_alignment alignment, IDWriteTextFormat **out)
{
    IDWriteTextFormat *format = NULL;
    HRESULT status = IDWriteFactory_CreateTextFormat(factory, L"Segoe UI", NULL, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &format);
    if (SUCCEEDED(status) && fallback) {
        IDWriteTextFormat1 *format1 = NULL;
        status = IDWriteTextFormat_QueryInterface(format, &IID_IDWriteTextFormat1, (void **)&format1);
        if (SUCCEEDED(status)) {
            status = IDWriteTextFormat1_SetFontFallback(format1, fallback);
            IDWriteTextFormat1_Release(format1);
        }
    }
    if (FAILED(status)) {
        if (format) IDWriteTextFormat_Release(format);
        return status;
    }
    IDWriteTextFormat_SetWordWrapping(format, DWRITE_WORD_WRAPPING_NO_WRAP);
    IDWriteTextFormat_SetParagraphAlignment(format, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    IDWriteTextFormat_SetTextAlignment(format, alignment == XUI_TEXT_CENTER ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
    *out = format;
    return S_OK;
}

HRESULT _xui_dwrite_layout(IDWriteFactory *factory, IDWriteTextFormat *format, const wchar_t *text,
    UINT32 length, float width, float height, bool wrap, IDWriteTextLayout **out)
{
    HRESULT status = IDWriteFactory_CreateTextLayout(factory, text, length, format, width, height, out);
    if (FAILED(status) || !wrap) return status;
    status = IDWriteTextLayout_SetWordWrapping(*out, DWRITE_WORD_WRAPPING_EMERGENCY_BREAK);
    if (FAILED(status)) return status;

    /* Scale natural line metrics so fallback fonts keep their required space. */
    IDWriteTextLayout3 *layout3 = NULL;
    if (SUCCEEDED(IDWriteTextLayout_QueryInterface(*out, &IID_IDWriteTextLayout3, (void **)&layout3))) {
        const DWRITE_LINE_SPACING spacing = {DWRITE_LINE_SPACING_METHOD_PROPORTIONAL, 1.25f, 1.25f,
            0.5f, DWRITE_FONT_LINE_GAP_USAGE_DEFAULT};
        status = IDWriteTextLayout3_SetLineSpacing1(layout3, &spacing);
        IDWriteTextLayout3_Release(layout3);
    }
    return status;
}

HRESULT _xui_dwrite_set_bold(IDWriteTextLayout *layout, UINT32 start, UINT32 length)
{
    return IDWriteTextLayout_SetFontWeight(layout, DWRITE_FONT_WEIGHT_BOLD, (DWRITE_TEXT_RANGE){start, length});
}

HRESULT _xui_dwrite_set_code(IDWriteTextLayout *layout, UINT32 length, float size)
{
    const HRESULT status = IDWriteTextLayout_SetFontFamilyName(layout, L"Consolas", (DWRITE_TEXT_RANGE){0, length});
    return FAILED(status) ? status : IDWriteTextLayout_SetIncrementalTabStop(layout, size * 2.4f);
}

HRESULT _xui_dwrite_metrics(IDWriteTextLayout *layout, xui_point *extent)
{
    DWRITE_TEXT_METRICS metrics;
    const HRESULT status = IDWriteTextLayout_GetMetrics(layout, &metrics);
    if (SUCCEEDED(status)) *extent = (xui_point){metrics.widthIncludingTrailingWhitespace, metrics.height};
    return status;
}

HRESULT _xui_dwrite_hit(IDWriteTextLayout *layout, xui_point point, size_t *position)
{
    BOOL trailing = FALSE, inside = FALSE;
    DWRITE_HIT_TEST_METRICS hit;
    const HRESULT status = IDWriteTextLayout_HitTestPoint(layout, point.x, point.y, &trailing, &inside, &hit);
    if (SUCCEEDED(status)) *position = (size_t)hit.textPosition + (trailing ? hit.length : 0);
    return status;
}

bool _xui_dwrite_range(IDWriteTextLayout *layout, UINT32 start, UINT32 length, xui_rect bounds,
    xui_text_rect_fn emit, void *emit_context)
{
    DWRITE_HIT_TEST_METRICS local[8];
    DWRITE_HIT_TEST_METRICS *rectangles = local;
    UINT32 count = 0;
    HRESULT status = IDWriteTextLayout_HitTestTextRange(layout, start, length, bounds.x, bounds.y, local, ARRAYSIZE(local), &count);
    if (status == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) && count > ARRAYSIZE(local)) {
        if (SIZE_MAX / count < sizeof(*rectangles)) return false;
        rectangles = (DWRITE_HIT_TEST_METRICS *)malloc((size_t)count * sizeof(*rectangles));
        if (!rectangles) return false;
        status = IDWriteTextLayout_HitTestTextRange(layout, start, length, bounds.x, bounds.y, rectangles, count, &count);
    }
    if (SUCCEEDED(status)) {
        for (UINT32 i = 0; i < count; ++i) {
            const DWRITE_HIT_TEST_METRICS *rect = &rectangles[i];
            emit(emit_context, (xui_rect){rect->left, rect->top, rect->width, rect->height});
        }
    }
    if (rectangles != local) free(rectangles);
    return SUCCEEDED(status);
}
