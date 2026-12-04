#include "metal_renderer.h"
#include "utils.h"

#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <math.h>
#include <string.h>

typedef struct render_pass render_pass;

@interface XUITextTexture : NSObject {
@public
    id<MTLTexture> _texture;
    float _advance, _ascent, _descent;
    float _left, _top, _width, _height;
}
@end

@implementation XUITextTexture
@end

@interface XUIMetalRenderer : NSObject {
@public
    id<MTLDevice> _device;
    id<MTLRenderPipelineState> _pipeline;
    id<MTLTexture> _white;
    NSCache<NSArray *, XUITextTexture *> *_text;
    render_pass *_pass;
}
@end

@implementation XUIMetalRenderer
@end

static NSString *const shader_source =
    @"#include <metal_stdlib>\n"
    @"using namespace metal;\n"
    @"struct Vertex { float2 position; float2 uv; };\n"
    @"struct Varying { float4 position [[position]]; float2 uv; };\n"
    @"vertex Varying xui_vertex(device const Vertex *vertices [[buffer(0)]], uint i [[vertex_id]]) {\n"
    @"    return {float4(vertices[i].position, 0, 1), vertices[i].uv};\n"
    @"}\n"
    @"float rounded_coverage(float2 point, float2 half_size, float radius) {\n"
    @"    float2 q = abs(point) - half_size + radius;\n"
    @"    float edge = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;\n"
    @"    return saturate(0.5 - edge / max(fwidth(edge), 0.001));\n"
    @"}\n"
    @"fragment float4 xui_fragment(Varying input [[stage_in]], texture2d<float> image [[texture(0)]],\n"
    @"    constant float4 &tint [[buffer(0)]], constant float4 &rounding [[buffer(1)]]) {\n"
    @"    constexpr sampler sample_image(address::clamp_to_edge, filter::linear);\n"
    @"    float coverage = 1;\n"
    @"    if (rounding.z > 0 || rounding.w > 0) {\n"
    @"        float2 point = (input.uv - 0.5) * rounding.xy;\n"
    @"        float2 half_size = rounding.xy * 0.5;\n"
    @"        coverage = rounded_coverage(point, half_size, rounding.z);\n"
    @"        if (rounding.w > 0 && rounding.w < min(half_size.x, half_size.y)) {\n"
    @"            float inner = rounded_coverage(point, half_size - rounding.w, max(0.0, rounding.z - rounding.w));\n"
    @"            coverage = max(0.0, coverage - inner);\n"
    @"        }\n"
    @"    }\n"
    @"    return image.sample(sample_image, input.uv) * tint * coverage;\n"
    @"}\n";

static id<MTLTexture> upload_texture(id<MTLDevice> device, MTLPixelFormat format,
    const void *bytes, NSUInteger width, NSUInteger height, NSUInteger pitch)
{
    MTLTextureDescriptor *description = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
        width:width height:height mipmapped:NO];
    description.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> texture = [device newTextureWithDescriptor:description];
    [texture replaceRegion:MTLRegionMake2D(0, 0, width, height) mipmapLevel:0 withBytes:bytes bytesPerRow:pitch];
    return texture;
}

xui_metal_renderer *xui_metal_create(void *device_handle)
{
    id<MTLDevice> device = (__bridge id<MTLDevice>)device_handle;
    if (!device) return NULL;
    id<MTLLibrary> library = [device newLibraryWithSource:shader_source options:nil error:NULL];
    if (!library) return NULL;
    MTLRenderPipelineDescriptor *description = [MTLRenderPipelineDescriptor new];
    description.vertexFunction = [library newFunctionWithName:@"xui_vertex"];
    description.fragmentFunction = [library newFunctionWithName:@"xui_fragment"];
    MTLRenderPipelineColorAttachmentDescriptor *color = description.colorAttachments[0];
    color.pixelFormat = MTLPixelFormatBGRA8Unorm;
    color.blendingEnabled = YES;
    color.sourceRGBBlendFactor = color.sourceAlphaBlendFactor = MTLBlendFactorOne;
    color.destinationRGBBlendFactor = color.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    id<MTLRenderPipelineState> pipeline = [device newRenderPipelineStateWithDescriptor:description error:NULL];
    if (!pipeline) return NULL;

    const uint8_t rgba[] = {255, 255, 255, 255};
    id<MTLTexture> white = upload_texture(device, MTLPixelFormatRGBA8Unorm, rgba, 1, 1, sizeof(rgba));
    if (!white) return NULL;
    XUIMetalRenderer *renderer = [XUIMetalRenderer new];
    renderer->_device = device;
    renderer->_pipeline = pipeline;
    renderer->_white = white;
    renderer->_text = [NSCache new];
    renderer->_text.totalCostLimit = 16 * 1024 * 1024;
    return (__bridge_retained void *)renderer;
}

void xui_metal_destroy(xui_metal_renderer *renderer)
{
    if (renderer) (void)CFBridgingRelease(renderer);
}

enum { MAX_TEXTURE_SIDE = 16384 };

xui_texture xui_metal_create_texture(xui_metal_renderer *renderer, const void *pixels,
    size_t byte_count, uint32_t width, uint32_t height, size_t pitch)
{
    if (!renderer || width > MAX_TEXTURE_SIDE || height > MAX_TEXTURE_SIDE ||
        !xui_valid_rgba8(pixels, byte_count, width, height, pitch)) return NULL;
    XUIMetalRenderer *backend = (__bridge XUIMetalRenderer *)(void *)renderer;
    id<MTLTexture> texture = upload_texture(backend->_device, MTLPixelFormatRGBA8Unorm, pixels, width, height, pitch);
    return (__bridge_retained void *)texture;
}

void xui_metal_destroy_texture(xui_texture texture)
{
    if (texture) (void)CFBridgingRelease(texture);
}

static NSAttributedString *text_attributes(NSString *text, float size, xui_color color, bool monospace)
{
    CTFontRef font = CTFontCreateUIFontForLanguage(monospace ? kCTFontUIFontUserFixedPitch : kCTFontUIFontSystem,
        size, NULL);
    if (!font) return nil;
    CGColorRef tint = CGColorCreateGenericRGB(color.r / 255.0, color.g / 255.0,
        color.b / 255.0, color.a / 255.0);
    if (!tint) {
        CFRelease(font);
        return nil;
    }
    NSAttributedString *attributes = [[NSAttributedString alloc] initWithString:text attributes:@{
        (__bridge NSString *)kCTFontAttributeName: (__bridge id)font,
        (__bridge NSString *)kCTForegroundColorAttributeName: (__bridge id)tint,
    }];
    CFRelease(tint);
    CFRelease(font);
    return attributes;
}

static CTLineRef make_line(NSString *text, float size, xui_color color)
{
    NSAttributedString *attributes = text_attributes(text, size, color, false);
    return attributes ? CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)attributes) : NULL;
}

bool xui_metal_measure_text(const char *text, float size, xui_point *extent)
{
    if (!text || !extent || !isfinite(size) || size <= 0) return false;
    NSString *label = [NSString stringWithUTF8String:text];
    if (!label) return false;
    CTLineRef line = make_line(label, size, (xui_color){255, 255, 255, 255});
    if (!line) return false;
    CGFloat ascent, descent, leading;
    double width = CTLineGetTypographicBounds(line, &ascent, &descent, &leading);
    CFRelease(line);
    *extent = (xui_point){(float)width, (float)(ascent + descent + leading)};
    return true;
}

struct render_pass {
    __unsafe_unretained XUIMetalRenderer *backend;
    __unsafe_unretained id<MTLRenderCommandEncoder> encoder;
    float logical_width, logical_height;
    double scale_x, scale_y;
    uint32_t pixel_width, pixel_height;
    xui_rect clip;
    bool visible, failed;
};

static bool apply_clip(render_pass *pass, xui_rect bounds)
{
    if (!(bounds.width > 0 && bounds.height > 0)) return false;
    const double left = fmax(0, floor(bounds.x * pass->scale_x));
    const double top = fmax(0, floor(bounds.y * pass->scale_y));
    const double right = fmin(pass->pixel_width, ceil((bounds.x + bounds.width) * pass->scale_x));
    const double bottom = fmin(pass->pixel_height, ceil((bounds.y + bounds.height) * pass->scale_y));
    if (!(right > left && bottom > top)) return false;
    const MTLScissorRect clip = {(NSUInteger)left, (NSUInteger)top,
        (NSUInteger)(right - left), (NSUInteger)(bottom - top)};
    [pass->encoder setScissorRect:clip];
    return true;
}

static void set_clip(void *context, xui_rect bounds)
{
    render_pass *pass = context;
    pass->clip = bounds;
    pass->visible = apply_clip(pass, bounds);
}

static void quad(render_pass *pass, id<MTLTexture> texture, xui_rect uv, xui_rect bounds, xui_color color,
    float radius, float stroke_width)
{
    if (!pass->visible || !(bounds.width > 0 && bounds.height > 0)) return;
    const float left = 2 * bounds.x / pass->logical_width - 1;
    const float top = 1 - 2 * bounds.y / pass->logical_height;
    const float right = 2 * (bounds.x + bounds.width) / pass->logical_width - 1;
    const float bottom = 1 - 2 * (bounds.y + bounds.height) / pass->logical_height;
    const float u = uv.x + uv.width, v = uv.y + uv.height;
    const float vertices[4][4] = {
        {left, top, uv.x, uv.y}, {left, bottom, uv.x, v}, {right, top, u, uv.y}, {right, bottom, u, v}
    };
    const float alpha = color.a / 255.0f;
    const float tint[4] = {color.r * alpha / 255.0f, color.g * alpha / 255.0f,
        color.b * alpha / 255.0f, alpha};
    const float rounding[4] = {bounds.width, bounds.height,
        fminf(radius, fminf(bounds.width, bounds.height) / 2), stroke_width};
    [pass->encoder setVertexBytes:vertices length:sizeof(vertices) atIndex:0];
    [pass->encoder setFragmentBytes:tint length:sizeof(tint) atIndex:0];
    [pass->encoder setFragmentBytes:rounding length:sizeof(rounding) atIndex:1];
    [pass->encoder setFragmentTexture:texture atIndex:0];
    [pass->encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
}

static void fill_rounded_rectangle(void *context, xui_rect bounds, float radius, xui_color color)
{
    render_pass *pass = context;
    quad(pass, pass->backend->_white, (xui_rect){0, 0, 1, 1}, bounds, color, radius, 0);
}

static void stroke_rounded_rectangle(void *context, xui_rect bounds, float radius, float width, xui_color color)
{
    render_pass *pass = context;
    quad(pass, pass->backend->_white, (xui_rect){0, 0, 1, 1}, bounds, color, radius, width);
}

static void fill_rectangle(void *context, xui_rect bounds, xui_color color)
{
    fill_rounded_rectangle(context, bounds, 0, color);
}
static XUITextTexture *render_text(render_pass *pass, NSString *text, float size, xui_color color,
    NSAttributedString *styled)
{
    const uint32_t rgba = (uint32_t)color.r << 24 | (uint32_t)color.g << 16 | (uint32_t)color.b << 8 | color.a;
    NSArray *key = @[styled ?: text, @(size), @(pass->scale_x), @(pass->scale_y), @(rgba)];
    XUITextTexture *result = [pass->backend->_text objectForKey:key];
    if (result) return result;

    CTLineRef line = styled ? CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)styled) :
        make_line(text, size, color);
    if (!line) return nil;
    CGFloat ascent, descent;
    const double advance = CTLineGetTypographicBounds(line, &ascent, &descent, NULL);
    CGRect ink = CTLineGetBoundsWithOptions(line, kCTLineBoundsUseGlyphPathBounds);
    if (CGRectIsNull(ink) || CGRectIsInfinite(ink)) ink = CGRectZero;
    const double left = floor(fmin(0, CGRectGetMinX(ink)) * pass->scale_x) - 1;
    const double right = ceil(fmax(advance, CGRectGetMaxX(ink)) * pass->scale_x) + 1;
    const double bottom = floor(fmin(-descent, CGRectGetMinY(ink)) * pass->scale_y) - 1;
    const double top = ceil(fmax(ascent, CGRectGetMaxY(ink)) * pass->scale_y) + 1;
    const double width = right - left, height = top - bottom;
    if (!(width > 0 && height > 0 && width <= MAX_TEXTURE_SIDE && height <= MAX_TEXTURE_SIDE)) {
        CFRelease(line);
        return nil;
    }
    const size_t row_bytes = (size_t)width * 4;
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGContextRef bitmap = space ? CGBitmapContextCreate(NULL, (size_t)width, (size_t)height, 8, row_bytes,
        space, kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little) : NULL;
    if (space) CGColorSpaceRelease(space);
    if (!bitmap) {
        CFRelease(line);
        return nil;
    }
    CGContextClearRect(bitmap, CGRectMake(0, 0, width, height));
    CGContextScaleCTM(bitmap, pass->scale_x, pass->scale_y);
    CGContextSetShouldSmoothFonts(bitmap, false);
    CGContextSetTextPosition(bitmap, -left / pass->scale_x, -bottom / pass->scale_y);
    CTLineDraw(line, bitmap);
    CFRelease(line);
    id<MTLTexture> texture = upload_texture(pass->backend->_device, MTLPixelFormatBGRA8Unorm,
        CGBitmapContextGetData(bitmap), (NSUInteger)width, (NSUInteger)height, row_bytes);
    CGContextRelease(bitmap);
    if (!texture) return nil;

    result = [XUITextTexture new];
    result->_texture = texture;
    result->_advance = (float)advance;
    result->_ascent = (float)ascent;
    result->_descent = (float)descent;
    result->_left = (float)(left / pass->scale_x);
    result->_top = (float)(top / pass->scale_y);
    result->_width = (float)(width / pass->scale_x);
    result->_height = (float)(height / pass->scale_y);
    [pass->backend->_text setObject:result forKey:key cost:row_bytes * (size_t)height];
    return result;
}

static void draw_line(render_pass *pass, xui_rect bounds, NSString *text, float size,
    xui_color color, xui_text_alignment alignment, NSAttributedString *styled)
{
    if (!text.length || !color.a || !pass->visible) return;
    const float x = fmaxf(bounds.x, pass->clip.x), y = fmaxf(bounds.y, pass->clip.y);
    const xui_rect clip = {x, y,
        fminf(bounds.x + bounds.width, pass->clip.x + pass->clip.width) - x,
        fminf(bounds.y + bounds.height, pass->clip.y + pass->clip.height) - y};
    if (!apply_clip(pass, clip)) return;
    XUITextTexture *glyphs = render_text(pass, text, size, color, styled);
    if (glyphs) {
        const float origin = bounds.x + (alignment == XUI_TEXT_CENTER ? (bounds.width - glyphs->_advance) / 2 : 0);
        const float baseline = bounds.y + (bounds.height + glyphs->_ascent - glyphs->_descent) / 2;
        quad(pass, glyphs->_texture, (xui_rect){0, 0, 1, 1},
            (xui_rect){origin + glyphs->_left, baseline - glyphs->_top, glyphs->_width, glyphs->_height},
            (xui_color){255, 255, 255, 255}, 0, 0);
    } else {
        pass->failed = true;
    }
    apply_clip(pass, pass->clip);
}

static void draw_text(void *context, xui_rect bounds, const char *utf8, float size,
    xui_color color, xui_text_alignment alignment)
{
    draw_line(context, bounds, [NSString stringWithUTF8String:utf8], size, color, alignment, nil);
}

/* Core Text breaks lines in UTF-16. The protocol marks emphasis in UTF-8 bytes. */
static NSAttributedString *styled_text(const char *utf8, float size, xui_color color, const xui_text_style *style)
{
    NSString *text = [NSString stringWithUTF8String:utf8];
    if (!text.length) return nil;
    NSAttributedString *base = text_attributes(text, size, color, style->kind == XUI_TEXT_CODE);
    if (!base || (!style->bold_count && !style->color_count && style->kind != XUI_TEXT_HEADING)) return base;
    NSString *font_key = (__bridge NSString *)kCTFontAttributeName;
    CTFontRef font = (__bridge CTFontRef)[base attribute:font_key atIndex:0 effectiveRange:NULL];
    CTFontRef bold = CTFontCreateCopyWithSymbolicTraits(font, size, NULL, kCTFontBoldTrait, kCTFontBoldTrait);
    NSMutableAttributedString *styled = [base mutableCopy];
    if (bold && style->kind == XUI_TEXT_HEADING) {
        [styled addAttribute:font_key value:(__bridge id)bold range:NSMakeRange(0, text.length)];
    } else if (bold) {
        const size_t length = strlen(utf8);
        size_t previous_end = 0;
        NSUInteger index = 0;
        for (size_t i = 0; i < style->bold_count; ++i) {
            const xui_text_span span = style->bold[i];
            if (span.start < previous_end || span.end <= span.start || span.end > length) continue;
            size_t prefix, emphasis;
            if (!xui_utf8_utf16_length(utf8 + previous_end, span.start - previous_end, &prefix) ||
                !xui_utf8_utf16_length(utf8 + span.start, span.end - span.start, &emphasis)) continue;
            index += prefix;
            [styled addAttribute:font_key value:(__bridge id)bold range:NSMakeRange(index, emphasis)];
            index += emphasis;
            previous_end = span.end;
        }
    }
    if (bold) CFRelease(bold);
    size_t byte = 0, unit = 0;
    for (size_t i = 0; i < style->color_count; ++i) {
        const xui_text_color_span span = style->colors[i];
        size_t gap, count;
        if (!xui_utf8_utf16_length(utf8 + byte, span.range.start - byte, &gap) ||
            !xui_utf8_utf16_length(utf8 + span.range.start, span.range.end - span.range.start, &count)) break;
        unit += gap;
        CGColorRef ink = CGColorCreateGenericRGB(span.color.r / 255.0, span.color.g / 255.0,
            span.color.b / 255.0, span.color.a / 255.0);
        if (ink) {
            [styled addAttribute:(__bridge NSString *)kCTForegroundColorAttributeName
                value:(__bridge id)ink range:NSMakeRange(unit, count)];
            CGColorRelease(ink);
        }
        unit += count;
        byte = span.range.end;
    }
    return styled;
}

typedef bool (^line_visitor)(NSAttributedString *styled, NSRange range, xui_rect row);

static const xui_color geometry_color = {255, 255, 255, 255};

static float wrap_lines(const char *utf8, float size, xui_rect bounds, xui_color color,
    const xui_text_style *style, line_visitor visit)
{
    if (bounds.width <= 0) return 0;
    @autoreleasepool {
        NSAttributedString *styled = styled_text(utf8, size, color, style);
        if (!styled.length) return 0;
        CTTypesetterRef typesetter = CTTypesetterCreateWithAttributedString((__bridge CFAttributedStringRef)styled);
        if (!typesetter) return 0;
        const float line_height = ceilf(size * 1.45f);
        float height = 0;
        for (NSUInteger start = 0; start < styled.length;) {
            CFIndex length = CTTypesetterSuggestLineBreak(typesetter, (CFIndex)start, bounds.width);
            if (length <= 0) length = [styled.string rangeOfComposedCharacterSequenceAtIndex:start].length;
            const NSRange range = NSMakeRange(start, (NSUInteger)length);
            const xui_rect row = {bounds.x, bounds.y + height, bounds.width, line_height};
            start = NSMaxRange(range);
            height += line_height;
            if (visit && !visit(styled, range, row)) break;
        }
        CFRelease(typesetter);
        return height;
    }
}

static float wrapped_height(void *context, const char *text, float size, float width, const xui_text_style *style)
{
    (void)context;
    return wrap_lines(text, size, (xui_rect){0, 0, width, 0}, geometry_color, style, nil);
}

static void draw_bold_text(void *context, xui_rect bounds, const char *utf8, float size,
    xui_color color, xui_text_alignment alignment)
{
    const xui_text_style style = {.kind = XUI_TEXT_HEADING};
    NSAttributedString *styled = styled_text(utf8, size, color, &style);
    draw_line(context, bounds, styled.string, size, color, alignment, styled);
}

static void draw_wrapped(void *context, const char *text, float size, xui_rect bounds, xui_color color,
    const xui_text_style *style)
{
    XUIMetalRenderer *backend = (__bridge XUIMetalRenderer *)context;
    render_pass *pass = backend->_pass;
    if (!pass) return;
    wrap_lines(text, size, bounds, color, style, ^bool(NSAttributedString *styled, NSRange range, xui_rect row) {
        if (row.y >= pass->clip.y + pass->clip.height) return false;
        if (row.y + row.height > pass->clip.y) {
            NSAttributedString *line = [styled attributedSubstringFromRange:range];
            draw_line(pass, row, line.string, size, color, XUI_TEXT_LEADING, line);
        }
        return true;
    });
}

static bool wrapped_hit(void *context, const char *text, float size, xui_rect bounds, xui_point point,
    size_t *offset, const xui_text_style *style)
{
    (void)context;
    const size_t text_length = strlen(text);
    *offset = text_length;
    const float y = fmaxf(bounds.y, point.y);
    wrap_lines(text, size, bounds, geometry_color, style, ^bool(NSAttributedString *styled, NSRange range, xui_rect row) {
        if (y >= row.y + row.height) return true;
        NSAttributedString *part = [styled attributedSubstringFromRange:range];
        CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)part);
        if (!line) return false;
        CFIndex local = CTLineGetStringIndexForPosition(line, CGPointMake(point.x - row.x, 0));
        CFRelease(line);
        if (local == kCFNotFound) local = point.x <= row.x ? 0 : (CFIndex)range.length;
        NSUInteger index = range.location + MIN((NSUInteger)local, range.length);
        xui_utf8_offset_from_utf16(text, text_length, index, true, offset);
        return false;
    });
    return true;
}

static bool wrapped_range(void *context, const char *text, float size, xui_rect bounds, size_t start, size_t end,
    xui_text_rect_fn emit, void *emit_context, const xui_text_style *style)
{
    (void)context;
    if (start >= end || end > strlen(text)) return false;
    size_t prefix, selected;
    if (!xui_utf8_utf16_length(text, start, &prefix) ||
        !xui_utf8_utf16_length(text + start, end - start, &selected)) return false;
    const NSRange target = NSMakeRange(prefix, selected);
    wrap_lines(text, size, bounds, geometry_color, style, ^bool(NSAttributedString *styled, NSRange range, xui_rect row) {
        if (range.location >= NSMaxRange(target)) return false;
        const NSRange visible = NSIntersectionRange(range, target);
        if (visible.length) {
            NSAttributedString *part = [styled attributedSubstringFromRange:range];
            CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)part);
            if (!line) return false;
            CGFloat a = CTLineGetOffsetForStringIndex(line, visible.location - range.location, NULL);
            CGFloat b = CTLineGetOffsetForStringIndex(line, NSMaxRange(visible) - range.location, NULL);
            emit(emit_context, (xui_rect){row.x + fmin(a, b), row.y, fmax(1, fabs(b - a)), row.height});
            CFRelease(line);
        }
        return true;
    });
    return true;
}

static float text_width(void *context, const char *text, float size)
{
    (void)context;
    xui_point extent;
    return xui_metal_measure_text(text, size, &extent) ? extent.x : 0;
}

static float plain_height(void *context, const char *text, float size, float width)
{
    const xui_text_style style = {0};
    return wrapped_height(context, text, size, width, &style);
}

static void draw_plain(void *context, const char *text, float size, xui_rect bounds, xui_color color)
{
    const xui_text_style style = {0};
    draw_wrapped(context, text, size, bounds, color, &style);
}

static bool plain_hit(void *context, const char *text, float size, xui_rect bounds, xui_point point, size_t *offset)
{
    const xui_text_style style = {0};
    return wrapped_hit(context, text, size, bounds, point, offset, &style);
}

static bool plain_range(void *context, const char *text, float size, xui_rect bounds, size_t start, size_t end,
    xui_text_rect_fn emit, void *emit_context)
{
    const xui_text_style style = {0};
    return wrapped_range(context, text, size, bounds, start, end, emit, emit_context, &style);
}

xui_text_layout xui_metal_text_layout(xui_metal_renderer *renderer)
{
    return (xui_text_layout){.geometry = {renderer, plain_hit, plain_range}, .height = plain_height, .draw = draw_plain,
        .width = text_width,
        .styled = {wrapped_height, draw_wrapped, wrapped_hit, wrapped_range}};
}

static void draw_texture(void *context, xui_texture handle, xui_rect source, xui_rect bounds)
{
    id<MTLTexture> texture = (__bridge id<MTLTexture>)handle;
    const float width = (float)texture.width, height = (float)texture.height;
    quad(context, texture, (xui_rect){source.x / width, source.y / height,
        source.width / width, source.height / height}, bounds, (xui_color){255, 255, 255, 255}, 0, 0);
}

static bool measure_text(void *context, const char *text, float size, xui_point *extent)
{
    (void)context;
    return xui_metal_measure_text(text, size, extent);
}

bool xui_metal_draw(xui_metal_renderer *renderer, const xui_ui *ui, void *encoder_handle,
    float logical_width, float logical_height, uint32_t pixel_width, uint32_t pixel_height)
{
    if (!renderer || !ui || !encoder_handle || !pixel_width || !pixel_height ||
        !isfinite(logical_width) || !isfinite(logical_height) || logical_width <= 0 || logical_height <= 0) return false;
    XUIMetalRenderer *backend = (__bridge XUIMetalRenderer *)(void *)renderer;
    id<MTLRenderCommandEncoder> encoder = (__bridge id<MTLRenderCommandEncoder>)encoder_handle;
    render_pass pass = {
        .backend = backend, .encoder = encoder, .logical_width = logical_width, .logical_height = logical_height,
        .scale_x = (double)pixel_width / logical_width, .scale_y = (double)pixel_height / logical_height,
        .pixel_width = pixel_width, .pixel_height = pixel_height,
    };
    [encoder setRenderPipelineState:backend->_pipeline];
    [encoder setCullMode:MTLCullModeNone];
    [encoder setViewport:(MTLViewport){0, 0, pixel_width, pixel_height, 0, 1}];
    const xui_renderer callbacks = {&pass, set_clip, fill_rectangle, draw_text, measure_text, draw_texture,
        fill_rounded_rectangle, draw_bold_text, stroke_rounded_rectangle};
    backend->_pass = &pass;
    @autoreleasepool {
        xui_draw(ui, &callbacks);
    }
    backend->_pass = NULL;
    return !pass.failed;
}
