#include "metal_renderer.h"

#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <math.h>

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
    @"fragment float4 xui_fragment(Varying input [[stage_in]], texture2d<float> image [[texture(0)]],\n"
    @"    constant float4 &tint [[buffer(0)]]) {\n"
    @"    constexpr sampler sample_image(address::clamp_to_edge, filter::linear);\n"
    @"    return image.sample(sample_image, input.uv) * tint;\n"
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
    if (!renderer || !pixels || !width || !height || width > MAX_TEXTURE_SIDE || height > MAX_TEXTURE_SIDE ||
        pitch < (size_t)width * 4 || byte_count / pitch < height) return NULL;
    XUIMetalRenderer *backend = (__bridge XUIMetalRenderer *)(void *)renderer;
    id<MTLTexture> texture = upload_texture(backend->_device, MTLPixelFormatRGBA8Unorm, pixels, width, height, pitch);
    return (__bridge_retained void *)texture;
}

void xui_metal_destroy_texture(xui_texture texture)
{
    if (texture) (void)CFBridgingRelease(texture);
}

static CTLineRef make_line(NSString *text, float size, xui_color color)
{
    CTFontRef font = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, size, NULL);
    if (!font) return NULL;
    CGColorRef tint = CGColorCreateGenericRGB(color.r / 255.0, color.g / 255.0,
        color.b / 255.0, color.a / 255.0);
    if (!tint) {
        CFRelease(font);
        return NULL;
    }
    NSAttributedString *attributes = [[NSAttributedString alloc] initWithString:text attributes:@{
        (__bridge NSString *)kCTFontAttributeName: (__bridge id)font,
        (__bridge NSString *)kCTForegroundColorAttributeName: (__bridge id)tint,
    }];
    CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)attributes);
    CFRelease(tint);
    CFRelease(font);
    return line;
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

typedef struct {
    __unsafe_unretained XUIMetalRenderer *backend;
    __unsafe_unretained id<MTLRenderCommandEncoder> encoder;
    float logical_width, logical_height;
    double scale_x, scale_y;
    uint32_t pixel_width, pixel_height;
    xui_rect clip;
    bool visible, failed;
} render_pass;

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

static void quad(render_pass *pass, id<MTLTexture> texture, xui_rect uv, xui_rect bounds, xui_color color)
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
    [pass->encoder setVertexBytes:vertices length:sizeof(vertices) atIndex:0];
    [pass->encoder setFragmentBytes:tint length:sizeof(tint) atIndex:0];
    [pass->encoder setFragmentTexture:texture atIndex:0];
    [pass->encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
}

static void fill_rectangle(void *context, xui_rect bounds, xui_color color)
{
    render_pass *pass = context;
    quad(pass, pass->backend->_white, (xui_rect){0, 0, 1, 1}, bounds, color);
}

static XUITextTexture *render_text(render_pass *pass, NSString *text, float size, xui_color color)
{
    const uint32_t rgba = (uint32_t)color.r << 24 | (uint32_t)color.g << 16 | (uint32_t)color.b << 8 | color.a;
    NSArray *key = @[text, @(size), @(pass->scale_x), @(pass->scale_y), @(rgba)];
    XUITextTexture *result = [pass->backend->_text objectForKey:key];
    if (result) return result;

    CTLineRef line = make_line(text, size, color);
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

static void draw_text(void *context, xui_rect bounds, const char *utf8, float size,
    xui_color color, xui_text_alignment alignment)
{
    render_pass *pass = context;
    if (!*utf8 || !color.a || !pass->visible) return;
    const float x = fmaxf(bounds.x, pass->clip.x), y = fmaxf(bounds.y, pass->clip.y);
    const xui_rect clip = {x, y,
        fminf(bounds.x + bounds.width, pass->clip.x + pass->clip.width) - x,
        fminf(bounds.y + bounds.height, pass->clip.y + pass->clip.height) - y};
    if (!apply_clip(pass, clip)) return;
    NSString *text = [NSString stringWithUTF8String:utf8];
    XUITextTexture *glyphs = text ? render_text(pass, text, size, color) : nil;
    if (glyphs) {
        const float origin = bounds.x + (alignment == XUI_TEXT_CENTER ? (bounds.width - glyphs->_advance) / 2 : 0);
        const float baseline = bounds.y + (bounds.height + glyphs->_ascent - glyphs->_descent) / 2;
        quad(pass, glyphs->_texture, (xui_rect){0, 0, 1, 1},
            (xui_rect){origin + glyphs->_left, baseline - glyphs->_top, glyphs->_width, glyphs->_height},
            (xui_color){255, 255, 255, 255});
    } else {
        pass->failed = true;
    }
    apply_clip(pass, pass->clip);
}

static void draw_texture(void *context, xui_texture handle, xui_rect source, xui_rect bounds)
{
    id<MTLTexture> texture = (__bridge id<MTLTexture>)handle;
    const float width = (float)texture.width, height = (float)texture.height;
    quad(context, texture, (xui_rect){source.x / width, source.y / height,
        source.width / width, source.height / height}, bounds, (xui_color){255, 255, 255, 255});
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
    const xui_renderer callbacks = {&pass, set_clip, fill_rectangle, draw_text, measure_text, draw_texture, NULL};
    @autoreleasepool {
        xui_draw(ui, &callbacks);
    }
    return !pass.failed;
}
