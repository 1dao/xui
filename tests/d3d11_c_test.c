#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <d3d11.h>
#include "d3d11_renderer.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { \
    if (!(expr)) { fprintf(stderr, "D3D11 C API check failed at line %d: %s\n", __LINE__, #expr); exit(1); } \
} while (0)

#define OK(expr) do { \
    const HRESULT status = (expr); \
    if (FAILED(status)) { fprintf(stderr, "%s failed (0x%08lX)\n", #expr, (unsigned long)status); exit(1); } \
} while (0)

static void record_rect(void *context, xui_rect rect)
{
    *(xui_rect *)context = rect;
}

int main(void)
{
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *gpu = NULL;
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    OK(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, flags, NULL, 0, D3D11_SDK_VERSION,
        &device, NULL, &gpu));
    IDXGIDevice *dxgi = NULL;
    OK(ID3D11Device_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi));
    xui_d3d11_renderer *renderer = NULL;
    OK(xui_d3d11_create(dxgi, &renderer));

    xui_point extent;
    OK(xui_d3d11_measure_text(renderer, "界面 C", 16, &extent));
    CHECK(extent.x > 0 && extent.y > 0);
    const xui_text_geometry geometry = xui_d3d11_text_geometry(renderer);
    const char mixed[] = "A中😀Z";
    const xui_rect line = {12, 8, 180, 32};
    xui_rect emoji = {0};
    CHECK(geometry.range(geometry.context, mixed, 16, line, 4, 8, record_rect, &emoji));
    CHECK(emoji.width > 0 && emoji.height > 0);
    size_t offset = 0;
    CHECK(geometry.hit(geometry.context, mixed, 16, line,
        (xui_point){emoji.x + emoji.width / 4, emoji.y + emoji.height / 2}, &offset) && offset == 4);
    CHECK(geometry.hit(geometry.context, mixed, 16, line,
        (xui_point){emoji.x + emoji.width * 0.75f, emoji.y + emoji.height / 2}, &offset) && offset == 8);
    const uint8_t pixels[] = {255, 0, 0, 255, 0, 255, 0, 255};
    xui_texture texture = NULL;
    CHECK(FAILED(xui_d3d11_create_texture(renderer, pixels, 4, 2, 1, 8, &texture)) && !texture);
    OK(xui_d3d11_create_texture(renderer, pixels, sizeof(pixels), 2, 1, 8, &texture));

    D3D11_TEXTURE2D_DESC desc = {0};
    desc.Width = desc.Height = 64;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D *target = NULL;
    OK(ID3D11Device_CreateTexture2D(device, &desc, NULL, &target));
    IDXGISurface *surface = NULL;
    OK(ID3D11Texture2D_QueryInterface(target, &IID_IDXGISurface, (void **)&surface));
    OK(xui_d3d11_bind_target(renderer, surface, 96));

    xui_ui *ui = xui_create((xui_color){12, 18, 24, 255});
    CHECK(ui);
    xui_resize(ui, 64, 64);
    CHECK(xui_add_image(ui, XUI_ROOT, (xui_rect){12, 12, 20, 20}, texture, (xui_rect){1, 0, 1, 1})
        != XUI_INVALID_WIDGET);
    OK(xui_d3d11_draw(renderer, ui));
    xui_d3d11_unbind_target(renderer);
    CHECK(FAILED(xui_d3d11_draw(renderer, ui)));

    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *staging = NULL;
    OK(ID3D11Device_CreateTexture2D(device, &desc, NULL, &staging));
    ID3D11DeviceContext_CopyResource(gpu, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    OK(ID3D11DeviceContext_Map(gpu, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped));
    const uint8_t *base = mapped.pData;
    const uint8_t *image = base + 22 * mapped.RowPitch + 22 * 4;
    CHECK(base[0] == 24 && base[1] == 18 && base[2] == 12);
    CHECK(image[0] == 0 && image[1] == 255 && image[2] == 0);
    ID3D11DeviceContext_Unmap(gpu, (ID3D11Resource *)staging, 0);

    xui_destroy(ui);
    xui_d3d11_destroy_texture(texture);
    xui_d3d11_destroy(renderer);
    ID3D11Texture2D_Release(staging);
    IDXGISurface_Release(surface);
    ID3D11Texture2D_Release(target);
    IDXGIDevice_Release(dxgi);
    ID3D11DeviceContext_Release(gpu);
    ID3D11Device_Release(device);
    puts("PASS D3D11 C API text metrics and texture readback");
    return 0;
}
