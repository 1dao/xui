#include "win32_surface.h"
#include "win32_surface.hpp"
#include "d3d11_renderer.h"

#include <d2d1.h>
#include <new>

using Microsoft::WRL::ComPtr;

struct xui_win32_surface {
    ComPtr<IDXGISwapChain1> chain;
    xui_d3d11_renderer *renderer = nullptr;
    UINT width = 0, height = 0, dpi = 0;

    ~xui_win32_surface() { xui_d3d11_destroy(renderer); }

    HRESULT bind(UINT dpi)
    {
        ComPtr<IDXGISurface> back_buffer;
        const HRESULT status = chain->GetBuffer(0, IID_PPV_ARGS(back_buffer.GetAddressOf()));
        return FAILED(status) ? status : xui_d3d11_bind_target(renderer, back_buffer.Get(), static_cast<float>(dpi));
    }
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
    RECT bounds{};
    if (!GetClientRect(window, &bounds) || bounds.right <= 0 || bounds.bottom <= 0) return S_FALSE;
    const auto width = static_cast<UINT>(bounds.right);
    const auto height = static_cast<UINT>(bounds.bottom);
    const UINT dpi = GetDpiForWindow(window);
    if (!dpi) return E_FAIL;
    if (width != surface->width || height != surface->height || dpi != surface->dpi) {
        xui_d3d11_unbind_target(surface->renderer);
        if (width != surface->width || height != surface->height) {
            const auto status = surface->chain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
            if (FAILED(status)) return status;
        }
        const HRESULT status = surface->bind(dpi);
        if (FAILED(status)) return status;
        surface->width = width;
        surface->height = height;
        surface->dpi = dpi;
    }
    HRESULT status = xui_d3d11_draw(surface->renderer, ui);
    if (status == D2DERR_RECREATE_TARGET) {
        xui_d3d11_unbind_target(surface->renderer);
        status = surface->bind(dpi);
        if (SUCCEEDED(status)) status = xui_d3d11_draw(surface->renderer, ui);
    }
    return FAILED(status) ? status : surface->chain->Present(0, 0);
}
