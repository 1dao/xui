#include "win32_surface.h"
#include "win32_surface.hpp"
#include "d3d11_renderer.h"

#include <new>

using Microsoft::WRL::ComPtr;

struct xui_win32_surface {
    ComPtr<IDXGISwapChain1> chain;
    xui_d3d11_renderer *renderer = nullptr;
    ~xui_win32_surface() { xui_d3d11_destroy(renderer); }
};

HRESULT xui_win32_surface_create(HWND window, xui_win32_surface **out)
{
    auto *surface = new (std::nothrow) xui_win32_surface;
    if (!surface) return E_OUTOFMEMORY;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGIDevice> dxgi;
    HRESULT status = xui::create_window_surface(window, false, device, context, dxgi, surface->chain);
    if (SUCCEEDED(status)) status = xui_d3d11_create(dxgi.Get(), &surface->renderer);
    if (SUCCEEDED(status)) status = xui_d3d11_set_han_fallback(surface->renderer, L"Noto Sans SC");
    if (FAILED(status)) delete surface;
    else *out = surface;
    return status;
}

void xui_win32_surface_destroy(xui_win32_surface *surface) { delete surface; }

HRESULT xui_win32_surface_draw(xui_win32_surface *surface, HWND window, xui_ui *ui)
{
    xui_d3d11_viewport viewport{};
    if (!xui_d3d11_window_viewport(window, &viewport)) return S_FALSE;
    HRESULT status = xui_d3d11_prepare_swap_target(surface->renderer, surface->chain.Get(),
        viewport.pixel_width, viewport.pixel_height, viewport.dpi);
    if (SUCCEEDED(status)) status = xui_d3d11_draw_swap_target(surface->renderer, ui);
    return FAILED(status) ? status : surface->chain->Present(0, 0);
}
