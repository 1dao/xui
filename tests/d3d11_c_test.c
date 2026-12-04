#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <d3d11.h>
#include "d3d11_renderer.h"

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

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

static void select_picture(void *context, const char *id, const char *label)
{
    CHECK(strcmp(id, "picture") == 0 && strcmp(label, "[image]") == 0);
    ++*(unsigned *)context;
}

static void click_at(xui_ui *ui, xui_point position)
{
    xui_input_event event = {.type = XUI_INPUT_POINTER_DOWN, .data.pointer = {position, XUI_POINTER_PRIMARY}};
    xui_dispatch_input(ui, &event);
    event.type = XUI_INPUT_POINTER_UP;
    xui_dispatch_input(ui, &event);
}

static void test_wrapped_text(xui_d3d11_renderer *renderer)
{
    const xui_text_layout layout = xui_d3d11_wrapped_text_layout(renderer);
    const xui_text_geometry geometry = layout.geometry;
    const char text[] = "Start testing widths. 中文🙂";
    const char next_line[] = "第二行";
    xui_point extent;
    OK(xui_d3d11_measure_text(renderer, "English 中文", 15, &extent));
    CHECK(layout.height(geometry.context, "English 中文", 15, 540) > extent.y * 1.15f);
    OK(xui_d3d11_measure_text(renderer, "Start test", 16, &extent));
    const float width = extent.x + 1;
    const float height = layout.height(geometry.context, text, 16, width);
    const float wide_height = layout.height(geometry.context, text, 16, 540);
    CHECK(wide_height > 0 && height > wide_height);
    CHECK(layout.height(geometry.context, "uninterruptedlongword", 16, width) > wide_height);

    xui_ui *ui = xui_create((xui_color){12, 18, 24, 255});
    CHECK(ui);
    xui_resize(ui, 640, 240);
    const xui_tree_node rows[] = {{"1", text, 0, false}, {"2", next_line, 0, false}};
    const xui_widget_id tree = xui_add_tree(ui, XUI_ROOT, (xui_rect){0, 0, width + 36, 240},
        rows, 2, NULL, NULL, NULL);
    CHECK(tree != XUI_INVALID_WIDGET && xui_tree_set_text_layout(ui, tree, &layout));
    const float row_height = xui_get_theme(ui).tree.row_height;
    const xui_rect first = {24, 0, width, fmaxf(row_height, height)};
    xui_rect first_letter = {0}, word_start = {0}, word_end = {0};
    CHECK(geometry.range(geometry.context, text, 16, first, 0, 1, record_rect, &first_letter));
    CHECK(geometry.range(geometry.context, text, 16, first, 6, 7, record_rect, &word_start));
    CHECK(geometry.range(geometry.context, text, 16, first, 12, 13, record_rect, &word_end));
    CHECK(word_start.y > first_letter.y && word_start.y == word_end.y);

    const xui_rect second = {24, first.height, width, row_height};
    xui_rect final = {0};
    CHECK(geometry.range(geometry.context, next_line, 16, second, 6, 9, record_rect, &final));
    const xui_point start = {first_letter.x + first_letter.width / 4, first_letter.y + first_letter.height / 2};
    const xui_point end = {final.x + final.width * 0.75f, final.y + final.height / 2};
    const xui_input_event down = {.type = XUI_INPUT_POINTER_DOWN, .data.pointer = {start, XUI_POINTER_PRIMARY}};
    const xui_input_event up = {.type = XUI_INPUT_POINTER_UP, .data.pointer = {end, XUI_POINTER_PRIMARY}};
    CHECK(xui_dispatch_input(ui, &down) & XUI_INPUT_CAPTURE);
    CHECK(xui_dispatch_input(ui, &up) & XUI_INPUT_HANDLED);
    char copied[128];
    const char expected[] = "Start testing widths. 中文🙂\n第二行";
    CHECK(xui_tree_copy_text(ui, tree, copied, sizeof(copied)) == sizeof(expected));
    CHECK(strcmp(copied, expected) == 0);
    CHECK(xui_set_bounds(ui, tree, (xui_rect){0, 0, 576, 240}) && xui_tree_at_end(ui, tree));
    CHECK(xui_tree_copy_text(ui, tree, copied, sizeof(copied)) == sizeof(expected));
    CHECK(strcmp(copied, expected) == 0);
    xui_destroy(ui);
}

static void test_styled_text(xui_d3d11_renderer *renderer)
{
    const xui_text_layout layout = xui_d3d11_wrapped_text_layout(renderer);
    const char mixed[] = "A中😀Z";
    const xui_text_span bold_run = {1, 8};
    const xui_text_style bold = {.bold = &bold_run, .bold_count = 1};
    const xui_rect line = {12, 8, 180, 32};
    xui_rect emoji = {0};
    CHECK(layout.styled.range(renderer, mixed, 16, line, 4, 8, record_rect, &emoji, &bold));
    CHECK(emoji.width > 0 && emoji.height > 0);
    size_t offset = 0;
    CHECK(layout.styled.hit(renderer, mixed, 16, line,
        (xui_point){emoji.x + emoji.width / 4, emoji.y + emoji.height / 2}, &offset, &bold) && offset == 4);
    CHECK(layout.styled.hit(renderer, mixed, 16, line,
        (xui_point){emoji.x + emoji.width * 0.75f, emoji.y + emoji.height / 2}, &offset, &bold) && offset == 8);

    const char heading_text[] = "Native markup changes wrapping";
    const xui_tree_node row = {"heading", heading_text, 0, false};
    const xui_text_style heading = {.kind = XUI_TEXT_HEADING, .heading = 1};
    xui_ui *ui = xui_create((xui_color){12, 18, 24, 255});
    CHECK(ui);
    const xui_tree_style style = xui_get_theme(ui).tree;
    const float width = layout.width(renderer, heading_text, style.text_size) + 2;
    const float height = fmaxf(style.row_height, layout.height(renderer, heading_text, style.text_size, width));
    xui_resize(ui, 640, 240);
    const xui_widget_id tree = xui_add_tree(ui, XUI_ROOT, (xui_rect){0, 0, width + 36, height},
        &row, 1, NULL, NULL, NULL);
    CHECK(tree != XUI_INVALID_WIDGET && xui_tree_set_text_layout(ui, tree, &layout));
    CHECK(xui_tree_at_end(ui, tree));
    CHECK(xui_set_tree_styled_nodes(ui, tree, &row, 1, &heading, false, false));
    CHECK(!xui_tree_at_end(ui, tree));
    CHECK(xui_set_bounds(ui, tree, (xui_rect){0, 0, width + 36, 240}));
    CHECK(xui_tree_at_end(ui, tree));
    xui_destroy(ui);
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
    char long_text[301];
    memset(long_text, 'W', sizeof(long_text) - 1);
    long_text[sizeof(long_text) - 1] = '\0';
    xui_point long_extent;
    OK(xui_d3d11_measure_text(renderer, long_text, 16, &long_extent));
    CHECK(long_extent.x > extent.x);
    CHECK(FAILED(xui_d3d11_measure_text(renderer, "\xc0\x80", 16, &long_extent)));
    CHECK(extent.x > 0 && extent.y > 0);
    xui_point latin, han;
    OK(xui_d3d11_measure_text(renderer, "Windows history", 16, &latin));
    OK(xui_d3d11_measure_text(renderer, "历史会话字体", 16, &han));
    CHECK(xui_d3d11_set_han_fallback(renderer, L"xui test missing font family") == S_FALSE);
    const HRESULT fallback = xui_d3d11_set_han_fallback(renderer, L"Noto Sans SC");
    OK(fallback);
    xui_point updated;
    OK(xui_d3d11_measure_text(renderer, "Windows history", 16, &updated));
    CHECK(updated.x == latin.x && updated.y == latin.y);
    OK(xui_d3d11_measure_text(renderer, "历史会话字体", 16, &updated));
    CHECK(updated.x > 0 && updated.y > 0);
    if (fallback == S_FALSE) CHECK(updated.x == han.x && updated.y == han.y);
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
    test_wrapped_text(renderer);
    test_styled_text(renderer);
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
    uint8_t red_pixels[8 * 8 * 4] = {0};
    for (size_t i = 0; i < sizeof(red_pixels); i += 4) red_pixels[i] = red_pixels[i + 3] = 255;
    xui_texture picture_texture = NULL;
    OK(xui_d3d11_create_texture(renderer, red_pixels, sizeof(red_pixels), 8, 8, 8 * 4, &picture_texture));
    const xui_tree_node picture = {"picture", "[image]", 0, false};
    unsigned picture_clicks = 0;
    const xui_widget_id picture_tree = xui_add_tree(ui, XUI_ROOT, (xui_rect){0, 36, 90, 28},
        &picture, 1, select_picture, &picture_clicks, NULL);
    const xui_text_layout picture_layout = xui_d3d11_wrapped_text_layout(renderer);
    const xui_text_style picture_style = {
        .bubble = true, .image = picture_texture, .image_source = {0, 0, 8, 8}
    };
    CHECK(xui_tree_set_text_layout(ui, picture_tree, &picture_layout));
    CHECK(xui_set_tree_styled_nodes(ui, picture_tree, &picture, 1, &picture_style, false, false));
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
    bool drew_picture = false;
    xui_point picture_point = {0};
    for (size_t y = 36; y < 64; ++y) {
        for (size_t x = 0; x < 64; ++x) {
            const uint8_t *pixel = base + y * mapped.RowPitch + x * 4;
            if (pixel[0] == 0 && pixel[1] == 0 && pixel[2] == 255) {
                drew_picture = true;
                picture_point = (xui_point){(float)x + 0.5f, (float)y + 0.5f};
            }
        }
    }
    CHECK(drew_picture);
    ID3D11DeviceContext_Unmap(gpu, (ID3D11Resource *)staging, 0);
    click_at(ui, (xui_point){4, picture_point.y});
    CHECK(picture_clicks == 0);
    click_at(ui, picture_point);
    CHECK(picture_clicks == 1);

    xui_destroy(ui);
    xui_d3d11_destroy_texture(picture_texture);
    ui = xui_create((xui_color){12, 18, 24, 255});
    CHECK(ui);
    xui_resize(ui, 64, 64);
    const xui_widget_id thin_frame = xui_add_panel(ui, XUI_ROOT, (xui_rect){4, 4, 26, 22},
        (xui_color){100, 0, 0, 128});
    CHECK(xui_set_corner_radius(ui, thin_frame, 7));
    CHECK(xui_panel_set_frame(ui, thin_frame, 3, (xui_color){255, 0, 0, 128}));
    const xui_widget_id thick_frame = xui_add_panel(ui, XUI_ROOT, (xui_rect){34, 4, 26, 22}, (xui_color){0});
    CHECK(xui_set_corner_radius(ui, thick_frame, 2));
    CHECK(xui_panel_set_frame(ui, thick_frame, 4, (xui_color){0, 255, 0, 255}));
    const xui_button_style transparent_button = {.text_size = 14};
    const xui_widget_id button = xui_add_button(ui, XUI_ROOT, (xui_rect){4, 30, 26, 22},
        "", NULL, NULL, &transparent_button);
    CHECK(xui_set_corner_radius(ui, button, 7) && xui_focus(ui, button));
    xui_theme theme = xui_get_theme(ui);
    theme.control.outline = (xui_color){0, 0, 255, 255};
    CHECK(xui_set_theme(ui, &theme));
    OK(xui_d3d11_bind_target(renderer, surface, 96));
    OK(xui_d3d11_draw(renderer, ui));
    xui_d3d11_unbind_target(renderer);
    ID3D11DeviceContext_CopyResource(gpu, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    OK(ID3D11DeviceContext_Map(gpu, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped));
    base = mapped.pData;
    const uint8_t *frame_edge = base + 5 * mapped.RowPitch + 17 * 4;
    const uint8_t *tinted_center = base + 14 * mapped.RowPitch + 17 * 4;
    const uint8_t *thick_edge = base + 5 * mapped.RowPitch + 47 * 4;
    const uint8_t *clear_center = base + 14 * mapped.RowPitch + 47 * 4;
    const uint8_t *frame_corner = base + 4 * mapped.RowPitch + 4 * 4;
    const uint8_t *ring = base + 30 * mapped.RowPitch + 17 * 4;
    CHECK(frame_edge[2] >= 132 && frame_edge[2] <= 135);
    CHECK(tinted_center[2] >= 55 && tinted_center[2] <= 57 && tinted_center[1] == 9);
    CHECK(thick_edge[1] == 255 && thick_edge[2] == 0);
    CHECK(clear_center[0] == 24 && clear_center[1] == 18 && clear_center[2] == 12);
    CHECK(frame_corner[0] == 24 && frame_corner[1] == 18 && frame_corner[2] == 12);
    CHECK(ring[0] == 255 && ring[1] == 0 && ring[2] == 0);
    ID3D11DeviceContext_Unmap(gpu, (ID3D11Resource *)staging, 0);
    xui_destroy(ui);

    ui = xui_create((xui_color){255, 255, 255, 255});
    CHECK(ui);
    xui_resize(ui, 52, 51);
    xui_tree_style folder_style = xui_default_tree_style();
    folder_style.background = (xui_color){255, 255, 255, 255};
    folder_style.text = (xui_color){0, 0, 0, 255};
    const xui_tree_node folders[] = {{"group", "ds4", 0, false}, {"chat", "Draft", 1, false}};
    const xui_widget_id tree = xui_add_tree(ui, XUI_ROOT, (xui_rect){12, 0, 100, 51},
        folders, 2, NULL, NULL, &folder_style);
    CHECK(xui_tree_show_folders(ui, tree, true));
    OK(xui_d3d11_bind_target(renderer, surface, 120));
    OK(xui_d3d11_draw(renderer, ui));
    xui_d3d11_unbind_target(renderer);
    ID3D11DeviceContext_CopyResource(gpu, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    OK(ID3D11DeviceContext_Map(gpu, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped));
    base = mapped.pData;
    const uint8_t *folder = base + 15 * mapped.RowPitch + 35 * 4;
    CHECK(folder[0] == 72 && folder[1] == 184 && folder[2] == 244);
    bool drew_label = false;
    for (size_t y = 0; y < 27; ++y) {
        const uint8_t *gap = base + y * mapped.RowPitch + 43 * 4;
        CHECK(gap[0] == 255 && gap[1] == 255 && gap[2] == 255);
        for (size_t x = 45; x < 64; ++x) {
            const uint8_t *label = base + y * mapped.RowPitch + x * 4;
            if (label[0] < 128 && label[1] < 128 && label[2] < 128) drew_label = true;
        }
    }
    CHECK(drew_label);
    ID3D11DeviceContext_Unmap(gpu, (ID3D11Resource *)staging, 0);
    xui_destroy(ui);

    ui = xui_create((xui_color){255, 255, 255, 255});
    CHECK(ui);
    xui_resize(ui, 64, 64);
    const xui_tree_node code = {"code", "local", 0, false};
    const xui_text_color_span keyword = {{0, 5}, {126, 55, 163, 255}};
    const xui_text_style code_style = {.kind = XUI_TEXT_CODE,
        .background = {238, 243, 242, 255}, .colors = &keyword, .color_count = 1};
    const xui_widget_id transcript = xui_add_tree(ui, XUI_ROOT, (xui_rect){0, 0, 64, 64},
        NULL, 0, NULL, NULL, &folder_style);
    const xui_text_layout layout = xui_d3d11_wrapped_text_layout(renderer);
    CHECK(xui_tree_set_text_layout(ui, transcript, &layout));
    CHECK(xui_tree_set_code_background(ui, transcript, (xui_color){242, 242, 243, 255}));
    CHECK(xui_set_tree_styled_nodes(ui, transcript, &code, 1, &code_style, false, false));
    OK(xui_d3d11_bind_target(renderer, surface, 96));
    OK(xui_d3d11_draw(renderer, ui));
    xui_d3d11_unbind_target(renderer);
    ID3D11DeviceContext_CopyResource(gpu, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    OK(ID3D11DeviceContext_Map(gpu, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped));
    base = mapped.pData;
    const uint8_t *corner = base + mapped.RowPitch + 25 * 4;
    const uint8_t *card = base + 8 * mapped.RowPitch + 34 * 4;
    CHECK(corner[0] == 255 && corner[1] == 255 && corner[2] == 255);
    CHECK(card[0] == 242 && card[1] == 243 && card[2] == 238);
    bool drew_keyword = false;
    for (size_t y = 16; y < 64; ++y) {
        for (size_t x = 0; x < 64; ++x) {
            const uint8_t *pixel = base + y * mapped.RowPitch + x * 4;
            if (pixel[0] > pixel[1] + 25 && pixel[2] > pixel[1] + 20) drew_keyword = true;
        }
    }
    CHECK(drew_keyword);
    ID3D11DeviceContext_Unmap(gpu, (ID3D11Resource *)staging, 0);

    const xui_tree_node table[] = {{"head", "A\tB", 0, false}, {"body", "1\t2", 0, false}};
    const xui_text_span header_bold = {0, 3};
    const xui_text_style table_styles[] = {
        {.table_columns = 2, .table_border = {40, 90, 120, 255}, .background = {239, 247, 244, 255},
            .bold = &header_bold, .bold_count = 1},
        {.table_columns = 2, .table_border = {40, 90, 120, 255}},
    };
    CHECK(xui_set_tree_styled_nodes(ui, transcript, table, 2, table_styles, false, false));
    OK(xui_d3d11_bind_target(renderer, surface, 96));
    OK(xui_d3d11_draw(renderer, ui));
    xui_d3d11_unbind_target(renderer);
    ID3D11DeviceContext_CopyResource(gpu, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    OK(ID3D11DeviceContext_Map(gpu, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped));
    base = mapped.pData;
    const uint8_t *header = base + 4 * mapped.RowPitch + 27 * 4;
    CHECK(header[0] == 244 && header[1] == 247 && header[2] == 239);
    bool aligned_divider = false;
    for (size_t x = 30; x < 48; ++x) {
        const uint8_t *upper = base + 4 * mapped.RowPitch + x * 4;
        const uint8_t *lower = base + 35 * mapped.RowPitch + x * 4;
        if (upper[0] == 120 && upper[1] == 90 && upper[2] == 40 && memcmp(upper, lower, 3) == 0)
            aligned_divider = true;
    }
    CHECK(aligned_divider);
    ID3D11DeviceContext_Unmap(gpu, (ID3D11Resource *)staging, 0);
    xui_destroy(ui);

    /* Exercise building and applying a fallback even if Noto Sans SC is absent. */
    CHECK(xui_d3d11_set_han_fallback(renderer, L"Segoe UI") == S_OK);
    OK(xui_d3d11_measure_text(renderer, "DirectWrite fallback", 16, &updated));
    CHECK(updated.x > 0 && updated.y > 0);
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
