#ifndef XUI_D3D11_RENDERER_H
#define XUI_D3D11_RENDERER_H

#include "ui.h"
#include <d3d11.h>
#include <dxgi1_2.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xui_d3d11_renderer xui_d3d11_renderer;

/* The device needs D3D11_CREATE_DEVICE_BGRA_SUPPORT. The host owns the swap
 * chain and presentation. Unbind before resizing or replacing the surface. */
HRESULT xui_d3d11_create(IDXGIDevice *device, xui_d3d11_renderer **out);
void xui_d3d11_destroy(xui_d3d11_renderer *renderer);
/* Configure before creating text layouts. S_FALSE means the family is unavailable. */
HRESULT xui_d3d11_set_han_fallback(xui_d3d11_renderer *renderer, const wchar_t *family);
HRESULT xui_d3d11_bind_target(xui_d3d11_renderer *renderer, IDXGISurface *surface, float dpi);
void xui_d3d11_unbind_target(xui_d3d11_renderer *renderer);
HRESULT xui_d3d11_draw(xui_d3d11_renderer *renderer, const xui_ui *ui);

typedef struct {
    UINT pixel_width, pixel_height, dpi;
    float logical_width, logical_height;
} xui_d3d11_viewport;

/* Reads the client viewport. Returns false for minimized or empty windows. */
bool xui_d3d11_window_viewport(HWND window, xui_d3d11_viewport *out);
/* Prepares buffer zero for drawing. S_FALSE means the existing target matches.
 * Release any host-owned references to the back buffers before resizing.
 * The renderer retains the swap chain until its target is unbound. */
HRESULT xui_d3d11_prepare_swap_target(xui_d3d11_renderer *renderer, IDXGISwapChain *swap_chain,
    UINT pixel_width, UINT pixel_height, UINT dpi);
/* Draws to a prepared swap chain and retries once on D2DERR_RECREATE_TARGET.
 * The host still controls when and how to present. */
HRESULT xui_d3d11_draw_swap_target(xui_d3d11_renderer *renderer, const xui_ui *ui);

HRESULT xui_d3d11_measure_text(xui_d3d11_renderer *renderer, const char *text, float size, xui_point *extent);
/* The geometry callbacks borrow the renderer, even when no surface is bound. */
xui_text_geometry xui_d3d11_text_geometry(xui_d3d11_renderer *renderer);
xui_text_layout xui_d3d11_wrapped_text_layout(xui_d3d11_renderer *renderer);

/* Upload a copy of premultiplied RGBA8 data. Source rects use texture pixels.
 * Detach the texture from any widgets before destroying it. */
HRESULT xui_d3d11_create_texture(xui_d3d11_renderer *renderer, const void *pixels, size_t byte_count,
                                 uint32_t width, uint32_t height, uint32_t pitch, xui_texture *out);
void xui_d3d11_destroy_texture(xui_texture texture);

typedef struct xui_win32_surface xui_win32_surface;
HRESULT xui_win32_surface_create(HWND window, xui_win32_surface **out);
void xui_win32_surface_destroy(xui_win32_surface *surface);
HRESULT xui_win32_surface_draw(xui_win32_surface *surface, HWND window, xui_ui *ui);
xui_text_layout xui_win32_surface_text_layout(xui_win32_surface *surface);
HRESULT xui_win32_surface_create_texture(xui_win32_surface *surface, const void *pixels,
    size_t byte_count, uint32_t width, uint32_t height, uint32_t pitch, xui_texture *out);

/* Outputs own one reference each. A blt swap chain permits native child
 * controls. On failure all outputs are NULL. */
HRESULT xui_d3d11_create_window_swap_chain(HWND window, bool native_children, ID3D11Device **device,
    ID3D11DeviceContext **context, IDXGIDevice **dxgi, IDXGISwapChain1 **swap_chain);

/* Copy buffer zero into a tightly packed BGRA8 buffer owned by the caller. */
HRESULT xui_d3d11_readback(IDXGISwapChain *swap_chain, uint32_t **pixels, UINT *width, UINT *height);

#ifdef __cplusplus
}
#endif
#endif
