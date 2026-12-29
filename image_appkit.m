#import <AppKit/AppKit.h>
#import <ImageIO/ImageIO.h>
#import <objc/runtime.h>
#import "appkit.h"
#include "image.h"
#include "utils.h"

static char paste_key;

bool xui_window_enable_image_paste(xui_window *window, xui_widget_id target)
{
    return xui_window_enable_image_paste_with_capacity(window, target, 4);
}

bool xui_window_enable_image_paste_with_capacity(xui_window *window, xui_widget_id target, unsigned capacity)
{
    if (!capacity || capacity > 64) return false;
    NSScrollView *scroll = (__bridge NSScrollView *)xui_window_native_control(window, target);
    if (![scroll isKindOfClass:NSScrollView.class] ||
        ![scroll.documentView isKindOfClass:XUIAppKitTextView.class]) return false;
    XUIAppKitTextView *edit = (XUIAppKitTextView *)scroll.documentView;
    if (objc_getAssociatedObject(scroll, &paste_key)) return true;
    NSMutableArray *queue = [NSMutableArray array];
    objc_setAssociatedObject(scroll, &paste_key, queue, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    edit.onPaste = ^BOOL(NSPasteboard *board) {
        NSData *png = [board dataForType:NSPasteboardTypePNG];
        if (!png) {
            NSData *tiff = [board dataForType:NSPasteboardTypeTIFF];
            if (!tiff) return NO;
            NSBitmapImageRep *rep = [NSBitmapImageRep imageRepWithData:tiff];
            png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        }
        if (queue.count < capacity && png.length && png.length <= XUI_MAX_IMAGE_BYTES)
            [queue addObject:png];
        else if (queue.lastObject != NSNull.null) [queue addObject:NSNull.null];
        return YES;
    };
    return true;
}

xui_window_result xui_window_take_image_paste(xui_window *window, xui_widget_id target, xui_image_data *image)
{
    if (!image) return XUI_WINDOW_ERROR;
    *image = (xui_image_data){0};
    id scroll = (__bridge id)xui_window_native_control(window, target);
    NSMutableArray *queue = scroll ? objc_getAssociatedObject(scroll, &paste_key) : nil;
    if (!queue.count) return XUI_WINDOW_NO_RESULT;
    NSData *data = queue.firstObject;
    [queue removeObjectAtIndex:0];
    if (![data isKindOfClass:NSData.class]) return XUI_WINDOW_ERROR;
    void *copy = malloc(data.length);
    if (!copy) return XUI_WINDOW_ERROR;
    memcpy(copy, data.bytes, data.length);
    *image = (xui_image_data){copy, data.length, "image/png"};
    return XUI_WINDOW_OK;
}

void xui_window_free_image_data(xui_image_data *image)
{
    if (image) { free(image->data); *image = (xui_image_data){0}; }
}

void xui_window_free_image_pixels(xui_image_pixels *image)
{
    if (image) { free(image->data); *image = (xui_image_pixels){0}; }
}

bool xui_window_decode_image(const void *bytes, size_t size, uint32_t max_side, xui_image_pixels *out)
{
    if (!out) return false;
    *out = (xui_image_pixels){0};
    if (!bytes || !size || size > XUI_MAX_IMAGE_BYTES) return false;
    @autoreleasepool {
        NSData *data = [NSData dataWithBytesNoCopy:(void *)bytes length:size freeWhenDone:NO];
        CGImageSourceRef source = CGImageSourceCreateWithData((__bridge CFDataRef)data, NULL);
        if (!source) return false;
        NSDictionary *props = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(source, 0, NULL));
        uint64_t width = [props[(id)kCGImagePropertyPixelWidth] unsignedLongLongValue];
        uint64_t height = [props[(id)kCGImagePropertyPixelHeight] unsignedLongLongValue];
        if (!width || !height || width > (24u * 1024u * 1024u) / height) {
            CFRelease(source);
            return false;
        }
        if (!max_side || max_side > MAX(width, height)) max_side = (uint32_t)MAX(width, height);
        NSDictionary *options = @{(id)kCGImageSourceCreateThumbnailFromImageAlways:@YES,
            (id)kCGImageSourceCreateThumbnailWithTransform:@YES, (id)kCGImageSourceThumbnailMaxPixelSize:@(max_side)};
        CGImageRef image = CGImageSourceCreateThumbnailAtIndex(source, 0, (__bridge CFDictionaryRef)options);
        CFRelease(source);
        if (!image) return false;
        size_t w = CGImageGetWidth(image), h = CGImageGetHeight(image);
        CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
        void *pixels = malloc(w * h * 4);
        CGContextRef ctx = pixels ? CGBitmapContextCreate(pixels, w, h, 8, w * 4, space,
            kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big) : NULL;
        CGColorSpaceRelease(space);
        if (ctx) CGContextSetBlendMode(ctx, kCGBlendModeCopy);
        if (ctx) CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), image);
        CGImageRelease(image);
        if (!ctx) { free(pixels); return false; }
        CGContextRelease(ctx);
        *out = (xui_image_pixels){pixels, w * h * 4, (uint32_t)w, (uint32_t)h, (uint32_t)w * 4};
        return true;
    }
}

bool xui_window_read_image_file(const xui_path_char *path, xui_image_data *image)
{
    if (!image) return false;
    *image = (xui_image_data){0};
    char *bytes;
    size_t size;
    if (!path || xui_read_file(path, XUI_MAX_IMAGE_BYTES, &bytes, &size) != XUI_FILE_OK) return false;
    const char *mime = NULL;
    if (size >= 8 && !memcmp(bytes, "\x89PNG\r\n\x1a\n", 8)) mime = "image/png";
    if (size >= 3 && !memcmp(bytes, "\xff\xd8\xff", 3)) mime = "image/jpeg";
    if (!mime) { free(bytes); return false; }
    *image = (xui_image_data){bytes, size, mime};
    return true;
}
