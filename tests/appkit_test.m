#import "appkit.h"
#include "image.h"
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "AppKit check failed at %d: %s\n", __LINE__, #expr); exit(1); } } while (0)

static int previews, saves;

static const char *preview(void *context, const char *const *values, size_t count)
{
    (void)context;
    CHECK(count == 1 && !strcmp(values[0], previews ? "#223344" : "#112233"));
    ++previews;
    return NULL;
}

static const char *submit(void *context, const char *const *values, size_t count)
{
    (void)context;
    CHECK(count == 1 && !strcmp(values[0], "#223344"));
    ++saves;
    return NULL;
}

static const char *palette_change(void *context, const uint32_t *colors, size_t count, bool save)
{
    (void)context;
    CHECK(count == 1 && colors[0] == (previews ? 0x223344u : 0x112233u));
    if (save) ++saves;
    else ++previews;
    return NULL;
}

static void check_form(xui_window *window)
{
    const xui_form_field field = {.label = "Color", .value = "#112233", .color_swatch = true,
        .reset_value = "#223344"};
    const xui_form form = {.title = "Palette", .accept = "Save", .cancel = "Cancel", .reset = "Reset",
        .apply = "Preview", .preview = preview, .submit = submit, .preview_on_enter = true,
        .fields = &field, .field_count = 1};
    __block int step = 0;
    NSTimer *timer = [NSTimer timerWithTimeInterval:0.15 repeats:YES block:^(NSTimer *sender) {
        (void)sender;
        CHECK(step < 3);
        const NSInteger buttons[] = {NSAlertThirdButtonReturn + 1, NSAlertThirdButtonReturn, NSAlertFirstButtonReturn};
        [NSApp stopModalWithCode:buttons[step++]];
    }];
    [NSRunLoop.mainRunLoop addTimer:timer forMode:NSModalPanelRunLoopMode];
    char error[192] = {0};
    const xui_palette_field color = {"Color", 0x112233, 0x223344};
    const xui_palette_editor editor = {.title = "Palette", .accept = "Save", .cancel = "Cancel",
        .reset = "Reset", .apply = "Preview", .fields = &color, .count = 1, .update = palette_change};
    xui_form_result result = xui_window_edit_palette(window, &editor, error, sizeof(error));
    [timer invalidate];
    CHECK(result == XUI_FORM_ACCEPTED && saves == 1 && previews == 2);

    // Exercise the default live preview path separately from Enter-to-preview.
    xui_form live = form;
    live.preview_on_enter = false;
    previews = 0;
    timer = [NSTimer timerWithTimeInterval:0.15 repeats:NO block:^(NSTimer *sender) {
        (void)sender;
        NSTextField *text = (NSTextField *)NSApp.modalWindow.initialFirstResponder;
        CHECK([text isKindOfClass:NSTextField.class]);
        [NSNotificationCenter.defaultCenter postNotificationName:NSControlTextDidChangeNotification object:text];
        [NSApp stopModalWithCode:NSAlertSecondButtonReturn];
    }];
    [NSRunLoop.mainRunLoop addTimer:timer forMode:NSModalPanelRunLoopMode];
    result = xui_window_show_form(window, &live, error, sizeof(error));
    [timer invalidate];
    CHECK(result == XUI_FORM_CANCELLED && saves == 1 && previews == 1);
}

int main(void)
{
    @autoreleasepool {
        xui_window *window = xui_window_open(320, 180, "AppKit test");
        CHECK(window);
        const char layout[] = "{\"type\":\"edit\",\"mode\":\"multiline\",\"id\":\"input\","
            "\"width\":250,\"height\":100,\"borderless\":true}";
        char error[192] = {0};
        CHECK(xui_window_load_layout(window, layout, sizeof(layout)-1, error, sizeof(error)));
        xui_widget_id slot = xui_window_find(window, "input");
        NSScrollView *scroll = (__bridge NSScrollView *)xui_window_native_control(window, slot);
        XUIAppKitTextView *edit = (XUIAppKitTextView *)scroll.documentView;
        CHECK(xui_window_set_edit_colors(window, slot, (xui_color){17, 34, 51, 255}, (xui_color){51, 102, 153, 255}));
        NSColor *bg = [edit.backgroundColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
        NSColor *fg = [edit.textColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
        CHECK(lround(bg.redComponent * 255) == 17 && lround(fg.blueComponent * 255) == 153);
        CHECK(scroll.borderType == NSNoBorder && edit.focusRingType == NSFocusRingTypeNone);
        CHECK(xui_window_set_edit_borderless(window, slot, false) && scroll.borderType == NSBezelBorder);
        CHECK(xui_window_enable_image_paste_with_capacity(window, slot, 1));
        NSPasteboard *board = [NSPasteboard pasteboardWithUniqueName];
        [board setString:@"plain" forType:NSPasteboardTypeString];
        CHECK(!edit.onPaste(board));
        NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:4
            pixelsHigh:2 bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
            colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:16 bitsPerPixel:32];
        memset(rep.bitmapData, 255, 32);
        NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        [board clearContents];
        [board setData:png forType:NSPasteboardTypePNG];
        CHECK(edit.onPaste(board) && xui_window_enable_image_paste(window, slot) && edit.onPaste(board));
        [board releaseGlobally];
        xui_image_data image = {0};
        xui_image_pixels pixels = {0};
        CHECK(xui_window_take_image_paste(window, slot, &image) == XUI_WINDOW_OK);
        CHECK(image.length == png.length && !memcmp(image.data, png.bytes, png.length));
        CHECK(xui_window_decode_image(image.data, image.length, 2, &pixels));
        CHECK(pixels.width == 2 && pixels.height == 1 && pixels.length == 8);
        xui_window_free_image_pixels(&pixels);
        xui_window_free_image_data(&image);
        CHECK(xui_window_take_image_paste(window, slot, &image) == XUI_WINDOW_ERROR);
        CHECK(xui_window_take_image_paste(window, slot, &image) == XUI_WINDOW_NO_RESULT);
        check_form(window);
        xui_window_destroy(window);
        puts("PASS AppKit edits, image paste, thumbnail and palette form");
    }
    return 0;
}
