#pragma once

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

namespace xui {

// A blt swap chain lets native child controls paint over the rendered parent.
inline HRESULT create_window_surface(HWND window, bool native_children,
    Microsoft::WRL::ComPtr<ID3D11Device>& device,
    Microsoft::WRL::ComPtr<ID3D11DeviceContext>& context,
    Microsoft::WRL::ComPtr<IDXGIDevice>& dxgi_device,
    Microsoft::WRL::ComPtr<IDXGISwapChain1>& swap_chain)
{
    using Microsoft::WRL::ComPtr;
    constexpr UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        nullptr, 0, D3D11_SDK_VERSION, device.GetAddressOf(), nullptr, context.GetAddressOf());
    if (FAILED(result)) {
        result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            nullptr, 0, D3D11_SDK_VERSION, device.ReleaseAndGetAddressOf(), nullptr, context.ReleaseAndGetAddressOf());
    }
    if (FAILED(result)) return result;
    if (FAILED(result = device.As(&dxgi_device))) return result;
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(result = dxgi_device->GetAdapter(adapter.GetAddressOf()))) return result;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(result = adapter->GetParent(IID_PPV_ARGS(factory.GetAddressOf())))) return result;

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = native_children ? 1 : 2;
    desc.SwapEffect = native_children ? DXGI_SWAP_EFFECT_DISCARD : DXGI_SWAP_EFFECT_FLIP_DISCARD;
    result = factory->CreateSwapChainForHwnd(device.Get(), window, &desc, nullptr, nullptr,
        swap_chain.GetAddressOf());
    if (FAILED(result)) return result;
    return factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
}

// The host owns the message loop. Limit work per tick when input stays busy.
template<class Dispatch>
void step_window_messages(HWND window, Dispatch dispatch)
{
    MSG message{};
    for (unsigned i = 0; i < 128 && IsWindow(window) &&
         PeekMessageW(&message, window, 0, 0, PM_REMOVE); ++i) {
        if (message.message == WM_QUIT) {
            PostQuitMessage(static_cast<int>(message.wParam));
            return;
        }
        if (dispatch(message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

} // namespace xui
