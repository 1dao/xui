#ifndef XUI_D3D11_SDK_INL
#define XUI_D3D11_SDK_INL

#include "d3d11_renderer.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ID2D1DeviceContext ID2D1DeviceContext;
typedef struct ID2D1SolidColorBrush ID2D1SolidColorBrush;
typedef struct IDWriteFactory IDWriteFactory;
typedef struct IDWriteFontFallback IDWriteFontFallback;
typedef struct IDWriteTextFormat IDWriteTextFormat;
typedef struct IDWriteTextLayout IDWriteTextLayout;

/* Keep the generated COM declarations private to the native implementation. */
HRESULT _xui_d2d_initialize(IDXGIDevice *dxgi, ID2D1DeviceContext **context,
    ID2D1SolidColorBrush **brush, IDWriteFactory **factory);
HRESULT _xui_d2d_bind(ID2D1DeviceContext *context, IDXGISurface *surface, float dpi);
void _xui_d2d_unbind(ID2D1DeviceContext *context);
void _xui_d2d_begin(ID2D1DeviceContext *context);
HRESULT _xui_d2d_end(ID2D1DeviceContext *context);
void _xui_d2d_pop_clip(ID2D1DeviceContext *context);
void _xui_d2d_push_clip(ID2D1DeviceContext *context, xui_rect bounds);
void _xui_d2d_fill(ID2D1DeviceContext *context, ID2D1SolidColorBrush *brush, xui_rect bounds,
    float radius, xui_color color);
void _xui_d2d_stroke(ID2D1DeviceContext *context, ID2D1SolidColorBrush *brush, xui_rect bounds,
    float radius, float width, xui_color color);
void _xui_d2d_draw_bitmap(ID2D1DeviceContext *context, xui_texture texture, xui_rect source, xui_rect bounds);
void _xui_d2d_draw_text(ID2D1DeviceContext *context, ID2D1SolidColorBrush *brush, const wchar_t *text,
    UINT32 length, IDWriteTextFormat *format, xui_rect bounds, xui_color color);
void _xui_d2d_draw_layout(ID2D1DeviceContext *context, ID2D1SolidColorBrush *brush, IDWriteTextLayout *layout,
    xui_rect bounds, xui_color color);
HRESULT _xui_d2d_upload(ID2D1DeviceContext *context, const void *pixels, uint32_t width, uint32_t height,
    uint32_t pitch, xui_texture *out);

HRESULT _xui_dwrite_fallback(IDWriteFactory *factory, const wchar_t *family, IDWriteFontFallback **out);
HRESULT _xui_dwrite_format(IDWriteFactory *factory, IDWriteFontFallback *fallback, float size,
    xui_text_alignment alignment, IDWriteTextFormat **out);
HRESULT _xui_dwrite_layout(IDWriteFactory *factory, IDWriteTextFormat *format, const wchar_t *text,
    UINT32 length, float width, float height, bool wrap, IDWriteTextLayout **out);
HRESULT _xui_dwrite_set_bold(IDWriteTextLayout *layout, UINT32 start, UINT32 length);
HRESULT _xui_dwrite_set_color(ID2D1DeviceContext *context, IDWriteTextLayout *layout,
    UINT32 start, UINT32 length, xui_color color);
HRESULT _xui_dwrite_set_code(IDWriteTextLayout *layout, UINT32 length, float size);
HRESULT _xui_dwrite_metrics(IDWriteTextLayout *layout, xui_point *extent);
HRESULT _xui_dwrite_hit(IDWriteTextLayout *layout, xui_point point, size_t *position);
bool _xui_dwrite_range(IDWriteTextLayout *layout, UINT32 start, UINT32 length, xui_rect bounds,
    xui_text_rect_fn emit, void *emit_context);

#ifdef __cplusplus
}
#endif
#endif
