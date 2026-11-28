#ifndef XUI_APPKIT_SERVICES_H
#define XUI_APPKIT_SERVICES_H

#import <AppKit/AppKit.h>

/* Call on the main thread. Title and initial directory are optional.
 * The completion gets OK with URLs, Cancel, or Abort if a sheet is busy. */
static inline void xui_appkit_pick_paths(NSWindow *owner, NSString *title, NSURL *initial_directory,
    BOOL directories, BOOL multiple, void (^completion)(NSModalResponse, NSArray<NSURL *> *))
{
    if (!completion) return;
    if (owner.attachedSheet) {
        completion(NSModalResponseAbort, @[]);
        return;
    }
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    if (title) panel.title = title;
    if (initial_directory) panel.directoryURL = initial_directory;
    panel.canChooseFiles = !directories;
    panel.canChooseDirectories = directories;
    panel.allowsMultipleSelection = multiple;
    void (^finished)(NSModalResponse) = ^(NSModalResponse result) {
        completion(result, result == NSModalResponseOK ? panel.URLs : @[]);
    };
    if (owner) [panel beginSheetModalForWindow:owner completionHandler:finished];
    else [panel beginWithCompletionHandler:finished];
}

static inline BOOL xui_appkit_write_clipboard(NSString *text)
{
    if (!text) return NO;
    NSPasteboard *clipboard = NSPasteboard.generalPasteboard;
    [clipboard clearContents];
    return [clipboard setString:text forType:NSPasteboardTypeString];
}

#endif
