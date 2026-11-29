#include "d3d11_renderer.h"

#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <dwrite_3.h>

#include <cfloat>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;

D2D1_RECT_F device_rect(xui_rect bounds)
{
    return D2D1::RectF(bounds.x, bounds.y, bounds.x + bounds.width, bounds.y + bounds.height);
}

D2D1_COLOR_F device_color(xui_color color)
{
    constexpr float channel = 1.0f / 255.0f;
    return D2D1::ColorF(color.r * channel, color.g * channel, color.b * channel, color.a * channel);
}

HRESULT decode(const char* utf8, std::wstring& text)
{
    const std::size_t bytes = std::strlen(utf8);
    if (bytes == 0) return S_OK;
    if (bytes > static_cast<std::size_t>((std::numeric_limits<int>::max)())) return E_INVALIDARG;
    const int count = static_cast<int>(bytes);
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, count, nullptr, 0);
    if (!length) return HRESULT_FROM_WIN32(GetLastError());
    text.resize(length);
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, count, text.data(), length)) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    return S_OK;
}

} // namespace

struct xui_d3d11_renderer {
    ComPtr<ID2D1DeviceContext> context;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDWriteFactory> text_factory;
    ComPtr<IDWriteFontFallback> han_fallback;
    std::map<std::pair<float, xui_text_alignment>, ComPtr<IDWriteTextFormat>> formats;
    ComPtr<IDXGISwapChain> swap_chain;
    UINT swap_width = 0, swap_height = 0, swap_dpi = 0;
    bool has_target = false;
    bool clip_active = false;
    HRESULT result = S_OK;

    HRESULT initialize(IDXGIDevice* device);
    HRESULT format(float size, xui_text_alignment alignment, IDWriteTextFormat** out);
    HRESULT layout(const std::wstring& text, float size, float width, float height, IDWriteTextLayout** out,
                   bool wrap = false);
    HRESULT measure(const char* text, float size, xui_point* extent);
    void set_clip(xui_rect bounds);
    void fill_rectangle(xui_rect bounds, xui_color color);
    void draw_text(xui_rect bounds, const char* text, float size, xui_color color, xui_text_alignment alignment);
};

HRESULT xui_d3d11_renderer::initialize(IDXGIDevice* dxgi_device)
{
    ComPtr<ID2D1Factory1> factory;
    HRESULT result = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf());
    if (FAILED(result)) {
        return result;
    }
    ComPtr<ID2D1Device> device;
    result = factory->CreateDevice(dxgi_device, device.GetAddressOf());
    if (FAILED(result)) {
        return result;
    }
    result = device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, context.GetAddressOf());
    if (FAILED(result)) {
        return result;
    }
    result = context->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), brush.GetAddressOf());
    if (FAILED(result)) {
        return result;
    }
    result = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(text_factory.GetAddressOf()));
    if (FAILED(result)) {
        return result;
    }

    context->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return S_OK;
}

HRESULT xui_d3d11_create(IDXGIDevice* device, xui_d3d11_renderer** out)
{
    if (!out) return E_INVALIDARG;
    *out = nullptr;
    if (!device) return E_INVALIDARG;
    try {
        auto renderer = std::make_unique<xui_d3d11_renderer>();
        const HRESULT result = renderer->initialize(device);
        if (SUCCEEDED(result)) *out = renderer.release();
        return result;
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT xui_d3d11_set_han_fallback(xui_d3d11_renderer* renderer, const wchar_t* family)
{
    if (!renderer || !family || !*family) return E_INVALIDARG;
    ComPtr<IDWriteFactory2> factory;
    if (FAILED(renderer->text_factory.As(&factory))) return S_FALSE;
    ComPtr<IDWriteFontCollection> fonts;
    auto status = factory->GetSystemFontCollection(fonts.GetAddressOf());
    if (FAILED(status)) return status;
    UINT32 index = 0;
    BOOL found = FALSE;
    status = fonts->FindFamilyName(family, &index, &found);
    if (FAILED(status)) return status;
    if (!found) return S_FALSE;

    ComPtr<IDWriteFontFallback> system;
    status = factory->GetSystemFontFallback(system.GetAddressOf());
    if (FAILED(status)) return status;
    ComPtr<IDWriteFontFallbackBuilder> builder;
    status = factory->CreateFontFallbackBuilder(builder.GetAddressOf());
    if (FAILED(status)) return status;
    constexpr DWRITE_UNICODE_RANGE han[] = {
        {0x3400, 0x4dbf}, {0x4e00, 0x9fff}, {0xf900, 0xfaff}, {0x20000, 0x2fa1f}, {0x30000, 0x323af},
    };
    // Prefer the installed Han face and retain Windows fallback for missing glyphs.
    status = builder->AddMapping(han, ARRAYSIZE(han), &family, 1, fonts.Get(), nullptr, nullptr, 1.0f);
    if (FAILED(status)) return status;
    status = builder->AddMappings(system.Get());
    if (FAILED(status)) return status;
    ComPtr<IDWriteFontFallback> fallback;
    status = builder->CreateFontFallback(fallback.GetAddressOf());
    if (SUCCEEDED(status)) {
        renderer->han_fallback = std::move(fallback);
        renderer->formats.clear();
    }
    return status;
}

void xui_d3d11_destroy(xui_d3d11_renderer* renderer)
{
    xui_d3d11_unbind_target(renderer);
    delete renderer;
}

HRESULT xui_d3d11_bind_target(xui_d3d11_renderer* renderer, IDXGISurface* surface, float dpi)
{
    if (!renderer || !surface || !std::isfinite(dpi) || dpi <= 0.0f) {
        return E_INVALIDARG;
    }
    const auto properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_IGNORE), dpi, dpi);
    ComPtr<ID2D1Bitmap1> target;
    const HRESULT result = renderer->context->CreateBitmapFromDxgiSurface(surface, &properties, target.GetAddressOf());
    if (SUCCEEDED(result)) {
        renderer->context->SetTarget(target.Get());
        renderer->context->SetDpi(dpi, dpi);
        renderer->swap_chain.Reset();
        renderer->has_target = true;
    }
    return result;
}

void xui_d3d11_unbind_target(xui_d3d11_renderer* renderer)
{
    if (renderer && renderer->has_target) {
        renderer->context->SetTarget(nullptr);
        renderer->has_target = false;
        renderer->swap_chain.Reset();
    }
}

bool xui_d3d11_window_viewport(HWND window, xui_d3d11_viewport* out)
{
    if (!out) return false;
    *out = {};
    RECT client{};
    if (!GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0 || IsIconic(window))
        return false;
    const UINT dpi = GetDpiForWindow(window);
    if (!dpi) return false;
    *out = {static_cast<UINT>(client.right), static_cast<UINT>(client.bottom), dpi,
            client.right * 96.0f / dpi, client.bottom * 96.0f / dpi};
    return true;
}

HRESULT xui_d3d11_prepare_swap_target(xui_d3d11_renderer* renderer, IDXGISwapChain* swap_chain,
    UINT pixel_width, UINT pixel_height, UINT dpi)
{
    if (!renderer || !swap_chain || !pixel_width || !pixel_height || !dpi) return E_INVALIDARG;
    if (renderer->swap_chain.Get() == swap_chain && renderer->swap_width == pixel_width &&
        renderer->swap_height == pixel_height && renderer->swap_dpi == dpi) return S_FALSE;

    const ComPtr<IDXGISwapChain> chain(swap_chain);
    DXGI_SWAP_CHAIN_DESC desc{};
    HRESULT result = chain->GetDesc(&desc);
    if (FAILED(result)) return result;
    xui_d3d11_unbind_target(renderer);
    if (desc.BufferDesc.Width != pixel_width || desc.BufferDesc.Height != pixel_height) {
        result = chain->ResizeBuffers(0, pixel_width, pixel_height, DXGI_FORMAT_UNKNOWN, desc.Flags);
        if (FAILED(result)) return result;
    }
    ComPtr<IDXGISurface> surface;
    result = chain->GetBuffer(0, IID_PPV_ARGS(surface.GetAddressOf()));
    if (FAILED(result)) return result;
    result = xui_d3d11_bind_target(renderer, surface.Get(), static_cast<float>(dpi));
    if (FAILED(result)) return result;
    renderer->swap_chain = chain;
    renderer->swap_width = pixel_width;
    renderer->swap_height = pixel_height;
    renderer->swap_dpi = dpi;
    return S_OK;
}

HRESULT xui_d3d11_draw_swap_target(xui_d3d11_renderer* renderer, const xui_ui* ui)
{
    if (!renderer || !ui) return E_INVALIDARG;
    if (!renderer->swap_chain) return E_UNEXPECTED;
    const HRESULT result = xui_d3d11_draw(renderer, ui);
    if (result == D2DERR_RECREATE_TARGET) {
        const auto chain = renderer->swap_chain;
        xui_d3d11_unbind_target(renderer);
        const HRESULT rebound = xui_d3d11_prepare_swap_target(renderer, chain.Get(),
            renderer->swap_width, renderer->swap_height, renderer->swap_dpi);
        return FAILED(rebound) ? rebound : xui_d3d11_draw(renderer, ui);
    }
    return result;
}

HRESULT xui_d3d11_draw(xui_d3d11_renderer* renderer, const xui_ui* ui)
{
    if (!renderer || !ui) return E_INVALIDARG;
    if (!renderer->has_target) return E_UNEXPECTED;

    const xui_renderer callbacks{renderer,
        [](void* ctx, xui_rect bounds) { static_cast<xui_d3d11_renderer*>(ctx)->set_clip(bounds); },
        [](void* ctx, xui_rect bounds, xui_color color) {
            static_cast<xui_d3d11_renderer*>(ctx)->fill_rectangle(bounds, color);
        },
        [](void* ctx, xui_rect bounds, const char* text, float size, xui_color color, xui_text_alignment alignment) {
            auto& backend = *static_cast<xui_d3d11_renderer*>(ctx);
            try {
                backend.draw_text(bounds, text, size, color, alignment);
            } catch (const std::bad_alloc&) {
                backend.result = E_OUTOFMEMORY;
            } catch (...) {
                backend.result = E_FAIL;
            }
        },
        [](void* ctx, const char* text, float size, xui_point* extent) {
            return SUCCEEDED(xui_d3d11_measure_text(static_cast<xui_d3d11_renderer*>(ctx), text, size, extent));
        },
        [](void* ctx, xui_texture texture, xui_rect source, xui_rect bounds) {
            const auto src = device_rect(source);
            const auto dst = device_rect(bounds);
            static_cast<xui_d3d11_renderer*>(ctx)->context->DrawBitmap(static_cast<ID2D1Bitmap*>(texture),
                &dst, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR, &src, nullptr);
        },
        [](void* ctx, xui_rect bounds, float radius, xui_color color) {
            auto& backend = *static_cast<xui_d3d11_renderer*>(ctx);
            backend.brush->SetColor(device_color(color));
            backend.context->FillRoundedRectangle(D2D1::RoundedRect(device_rect(bounds), radius, radius),
                backend.brush.Get());
        }};
    renderer->result = S_OK;
    renderer->context->BeginDraw();
    xui_draw(ui, &callbacks);
    if (std::exchange(renderer->clip_active, false)) {
        renderer->context->PopAxisAlignedClip();
    }
    const HRESULT result = renderer->context->EndDraw();
    return FAILED(result) ? result : renderer->result;
}

void xui_d3d11_renderer::set_clip(xui_rect bounds)
{
    if (clip_active) {
        context->PopAxisAlignedClip();
    }
    context->PushAxisAlignedClip(device_rect(bounds), D2D1_ANTIALIAS_MODE_ALIASED);
    clip_active = true;
}

void xui_d3d11_renderer::fill_rectangle(xui_rect bounds, xui_color color)
{
    brush->SetColor(device_color(color));
    context->FillRectangle(device_rect(bounds), brush.Get());
}

HRESULT xui_d3d11_renderer::format(float size, xui_text_alignment alignment, IDWriteTextFormat** out)
{
    if (!std::isfinite(size) || size <= 0) return E_INVALIDARG;
    const auto key = std::make_pair(size, alignment);
    auto entry = formats.find(key);
    if (entry == formats.end()) {
        ComPtr<IDWriteTextFormat> created;
        const auto status = text_factory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", created.GetAddressOf());
        if (FAILED(status)) return status;
        if (han_fallback) {
            ComPtr<IDWriteTextFormat1> format1;
            auto fallback_status = created.As(&format1);
            if (FAILED(fallback_status)) return fallback_status;
            fallback_status = format1->SetFontFallback(han_fallback.Get());
            if (FAILED(fallback_status)) return fallback_status;
        }
        created->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        created->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        created->SetTextAlignment(alignment == XUI_TEXT_CENTER
            ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
        entry = formats.emplace(key, std::move(created)).first;
    }
    *out = entry->second.Get();
    return S_OK;
}

void xui_d3d11_renderer::draw_text(xui_rect bounds, const char* utf8, float size, xui_color color,
                                  xui_text_alignment alignment)
{
    if (!*utf8 || FAILED(result)) return;
    std::wstring text;
    result = decode(utf8, text);
    if (FAILED(result)) return;
    IDWriteTextFormat* layout_format = nullptr;
    result = format(size, alignment, &layout_format);
    if (FAILED(result)) return;
    brush->SetColor(device_color(color));
    context->DrawText(text.data(), static_cast<UINT32>(text.size()), layout_format,
        device_rect(bounds), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

HRESULT xui_d3d11_renderer::measure(const char* utf8, float size, xui_point* extent)
{
    std::wstring text;
    HRESULT status = decode(utf8, text);
    if (FAILED(status)) return status;
    ComPtr<IDWriteTextLayout> text_layout;
    status = layout(text, size, FLT_MAX, FLT_MAX, text_layout.GetAddressOf());
    if (FAILED(status)) return status;
    DWRITE_TEXT_METRICS metrics{};
    status = text_layout->GetMetrics(&metrics);
    if (SUCCEEDED(status)) *extent = {metrics.widthIncludingTrailingWhitespace, metrics.height};
    return status;
}

HRESULT xui_d3d11_measure_text(xui_d3d11_renderer* renderer, const char* text, float size, xui_point* extent)
{
    if (!renderer || !text || !extent) return E_INVALIDARG;
    try {
        return renderer->measure(text, size, extent);
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT xui_d3d11_renderer::layout(const std::wstring& text, float size, float width, float height, IDWriteTextLayout** out,
                                   bool wrap)
{
    IDWriteTextFormat* layout_format = nullptr;
    auto status = format(size, XUI_TEXT_LEADING, &layout_format);
    if (FAILED(status)) return status;
    status = text_factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), layout_format, width, height, out);
    if (FAILED(status) || !wrap) return status;
    status = (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK);
    if (FAILED(status)) return status;

    // Scale the natural line metrics so fallback fonts keep their required space.
    ComPtr<IDWriteTextLayout3> layout3;
    if (SUCCEEDED((*out)->QueryInterface(IID_PPV_ARGS(layout3.GetAddressOf())))) {
        const DWRITE_LINE_SPACING spacing{DWRITE_LINE_SPACING_METHOD_PROPORTIONAL, 1.25f, 1.25f,
            0.5f, DWRITE_FONT_LINE_GAP_USAGE_DEFAULT};
        status = layout3->SetLineSpacing(&spacing);
    }
    return status;
}

static HRESULT make_text_layout(xui_d3d11_renderer& renderer, const char* utf8, float size,
                                float width, float height, bool wrap, const xui_text_style* style,
                                std::wstring& text, IDWriteTextLayout** out)
{
    auto status = decode(utf8, text);
    if (FAILED(status)) return status;
    status = renderer.layout(text, size, width, height, out, wrap);
    if (FAILED(status) || !style || text.empty()) return status;
    const DWRITE_TEXT_RANGE full{0, static_cast<UINT32>(text.size())};
    if (style->kind == XUI_TEXT_CODE) {
        status = (*out)->SetFontFamilyName(L"Consolas", full);
        if (SUCCEEDED(status)) status = (*out)->SetIncrementalTabStop(size * 2.4f);
        return status;
    }
    if (style->kind == XUI_TEXT_HEADING) return (*out)->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, full);
    if (!style->bold_count) return status;

    // Convert runs from the Lua UTF-8 byte offsets into DirectWrite UTF-16 units.
    const size_t length = std::strlen(utf8);
    size_t byte = 0;
    UINT32 unit = 0;
    for (size_t i = 0; i < style->bold_count; ++i) {
        const auto span = style->bold[i];
        if (span.start < byte || span.end <= span.start || span.end > length) return E_INVALIDARG;
        if (span.start > byte) {
            const int gap = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8 + byte,
                static_cast<int>(span.start - byte), nullptr, 0);
            if (!gap) return E_INVALIDARG;
            unit += static_cast<UINT32>(gap);
        }
        const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8 + span.start,
            static_cast<int>(span.end - span.start), nullptr, 0);
        if (!count) return E_INVALIDARG;
        const auto units = static_cast<UINT32>(count);
        status = (*out)->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, {unit, units});
        if (FAILED(status)) return status;
        byte = span.end;
        unit += units;
    }
    return status;
}

template<bool wrap>
static bool hit_text_styled(void* context, const char* utf8, float size, xui_rect bounds,
                            xui_point point, size_t* offset, const xui_text_style* style)
{
    auto& renderer = *static_cast<xui_d3d11_renderer*>(context);
    try {
        *offset = 0;
        if (!*utf8) return true;
        std::wstring text;
        ComPtr<IDWriteTextLayout> layout;
        if (FAILED(make_text_layout(renderer, utf8, size, bounds.width, bounds.height, wrap,
            style, text, layout.GetAddressOf()))) return false;
        BOOL trailing = FALSE, inside = FALSE;
        DWRITE_HIT_TEST_METRICS hit{};
        if (FAILED(layout->HitTestPoint(point.x - bounds.x, point.y - bounds.y, &trailing, &inside, &hit))) {
            return false;
        }
        const size_t position = static_cast<size_t>(hit.textPosition) + (trailing ? hit.length : 0);
        if (!position) return true;
        if (position > text.size()) return false;
        const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(position),
            nullptr, 0, nullptr, nullptr);
        if (!bytes) return false;
        *offset = static_cast<size_t>(bytes);
        return true;
    } catch (...) { return false; }
}

template<bool wrap>
static bool text_range_styled(void* context, const char* utf8, float size, xui_rect bounds, size_t start, size_t end,
                              xui_text_rect_fn emit, void* emit_context, const xui_text_style* style)
{
    auto& renderer = *static_cast<xui_d3d11_renderer*>(context);
    try {
        if (!emit || start >= end || end > std::strlen(utf8) ||
            end > static_cast<size_t>((std::numeric_limits<int>::max)())) return false;
        const int first = start ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8,
            static_cast<int>(start), nullptr, 0) : 0;
        const int last = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, static_cast<int>(end), nullptr, 0);
        if ((start && !first) || last <= first) return false;
        std::wstring text;
        ComPtr<IDWriteTextLayout> layout;
        if (FAILED(make_text_layout(renderer, utf8, size, bounds.width, bounds.height, wrap,
            style, text, layout.GetAddressOf()))) return false;

        DWRITE_HIT_TEST_METRICS local[8];
        auto* rectangles = local;
        UINT32 count = 0;
        auto status = layout->HitTestTextRange(first, last - first, bounds.x, bounds.y, local, 8, &count);
        std::vector<DWRITE_HIT_TEST_METRICS> extra;
        if (status == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) && count > 8) {
            extra.resize(count);
            rectangles = extra.data();
            status = layout->HitTestTextRange(first, last - first, bounds.x, bounds.y, rectangles, count, &count);
        }
        if (FAILED(status)) return false;
        for (UINT32 i = 0; i < count; ++i) {
            const auto& rect = rectangles[i];
            emit(emit_context, {rect.left, rect.top, rect.width, rect.height});
        }
        return true;
    } catch (...) { return false; }
}

template<bool wrap>
static bool hit_text(void* context, const char* utf8, float size, xui_rect bounds, xui_point point, size_t* offset)
{
    return hit_text_styled<wrap>(context, utf8, size, bounds, point, offset, nullptr);
}

template<bool wrap>
static bool text_range(void* context, const char* utf8, float size, xui_rect bounds, size_t start, size_t end,
                       xui_text_rect_fn emit, void* emit_context)
{
    return text_range_styled<wrap>(context, utf8, size, bounds, start, end, emit, emit_context, nullptr);
}

xui_text_geometry xui_d3d11_text_geometry(xui_d3d11_renderer* renderer)
{
    return renderer ? xui_text_geometry{renderer, hit_text<false>, text_range<false>} : xui_text_geometry{};
}

static HRESULT wrapped_layout(xui_d3d11_renderer& renderer, const char* utf8, float size, float width,
                              float height, IDWriteTextLayout** out, const xui_text_style* style)
{
    try {
        std::wstring text;
        return make_text_layout(renderer, utf8, size, width, height, true, style, text, out);
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    } catch (...) {
        return E_FAIL;
    }
}

static float styled_height(void* context, const char* utf8, float size, float width, const xui_text_style* style)
{
    auto& renderer = *static_cast<xui_d3d11_renderer*>(context);
    ComPtr<IDWriteTextLayout> layout;
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(wrapped_layout(renderer, utf8, size, width, FLT_MAX, layout.GetAddressOf(), style)) ||
        FAILED(layout->GetMetrics(&metrics))) return 0;
    return std::ceil(metrics.height);
}

static void draw_styled(void* context, const char* utf8, float size, xui_rect bounds, xui_color color,
                        const xui_text_style* style)
{
    auto& renderer = *static_cast<xui_d3d11_renderer*>(context);
    if (!*utf8 || FAILED(renderer.result)) return;
    ComPtr<IDWriteTextLayout> layout;
    renderer.result = wrapped_layout(renderer, utf8, size, bounds.width, bounds.height, layout.GetAddressOf(), style);
    if (FAILED(renderer.result)) return;
    renderer.brush->SetColor(device_color(color));
    renderer.context->DrawTextLayout(D2D1::Point2F(bounds.x, bounds.y), layout.Get(), renderer.brush.Get(),
        D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

static float wrapped_height(void* context, const char* utf8, float size, float width)
{
    return styled_height(context, utf8, size, width, nullptr);
}

static void draw_wrapped(void* context, const char* utf8, float size, xui_rect bounds, xui_color color)
{
    draw_styled(context, utf8, size, bounds, color, nullptr);
}

static float unwrapped_width(void* context, const char* text, float size)
{
    xui_point extent{};
    return SUCCEEDED(xui_d3d11_measure_text(static_cast<xui_d3d11_renderer*>(context), text, size, &extent))
        ? std::ceil(extent.x) : 0;
}

xui_text_layout xui_d3d11_wrapped_text_layout(xui_d3d11_renderer* renderer)
{
    return renderer ? xui_text_layout{{renderer, hit_text<true>, text_range<true>}, wrapped_height, draw_wrapped,
                        unwrapped_width, {styled_height, draw_styled, hit_text_styled<true>, text_range_styled<true>}}
                    : xui_text_layout{};
}

HRESULT xui_d3d11_create_texture(xui_d3d11_renderer* renderer, const void* pixels, size_t byte_count,
                                 uint32_t width, uint32_t height, uint32_t pitch, xui_texture* out)
{
    if (!out) return E_INVALIDARG;
    *out = nullptr;
    if (!renderer || !pixels || width == 0 || height == 0 || pitch / 4 < width ||
        byte_count / pitch < height) return E_INVALIDARG;

    const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_R8G8B8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    ComPtr<ID2D1Bitmap1> texture;
    const HRESULT result = renderer->context->CreateBitmap(D2D1::SizeU(width, height), pixels,
        pitch, &props, texture.GetAddressOf());
    if (SUCCEEDED(result)) *out = static_cast<ID2D1Bitmap*>(texture.Detach());
    return result;
}

void xui_d3d11_destroy_texture(xui_texture texture)
{
    if (texture) static_cast<ID2D1Bitmap*>(texture)->Release();
}

namespace xui {

// A blt swap chain lets native child controls paint over the rendered parent.
HRESULT create_window_surface(HWND window, bool native_children,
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

} // namespace xui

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
