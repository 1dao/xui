#import <AppKit/AppKit.h>
#include "xui_app.h"
#include <string.h>

static bool copy_path(NSString *path, char *out, size_t cap)
{
    return out && cap && [path getCString:out maxLength:cap encoding:NSUTF8StringEncoding];
}

bool xui_app_is_bundle(void)
{
    @autoreleasepool {
        return [NSBundle.mainBundle.bundlePath.pathExtension.lowercaseString isEqualToString:@"app"];
    }
}

bool xui_app_executable_dir(char *out, size_t cap)
{
    @autoreleasepool {
        return copy_path(NSBundle.mainBundle.executablePath.stringByDeletingLastPathComponent, out, cap);
    }
}

bool xui_app_resource_dir(char *out, size_t cap)
{
    @autoreleasepool {
        return xui_app_is_bundle() ? copy_path(NSBundle.mainBundle.resourcePath, out, cap)
                                   : xui_app_executable_dir(out, cap);
    }
}

static bool user_dir(NSSearchPathDirectory type, const char *name, char *out, size_t cap)
{
    @autoreleasepool {
        if (!name || !*name || !strcmp(name, ".") || !strcmp(name, "..") || strpbrk(name, "\\/:")) return false;
        NSString *component = [NSString stringWithUTF8String:name];
        NSURL *url = [NSFileManager.defaultManager URLsForDirectory:type inDomains:NSUserDomainMask].firstObject;
        return component && copy_path([url.path stringByAppendingPathComponent:component], out, cap);
    }
}

bool xui_app_config_dir(const char *name, char *out, size_t cap)
{ return user_dir(NSApplicationSupportDirectory, name, out, cap); }
bool xui_app_cache_dir(const char *name, char *out, size_t cap)
{ return user_dir(NSCachesDirectory, name, out, cap); }

bool xui_app_message(const char *title, const char *text, xui_message_kind kind)
{
    @autoreleasepool {
        if (!title || !text || (unsigned)kind > XUI_MESSAGE_CONFIRM || !NSThread.isMainThread) return false;
        [NSApplication sharedApplication];
        NSAlert *alert = [NSAlert new];
        alert.messageText = [NSString stringWithUTF8String:title] ?: @"";
        alert.informativeText = [NSString stringWithUTF8String:text] ?: @"";
        alert.alertStyle = kind == XUI_MESSAGE_ERROR ? NSAlertStyleCritical :
            kind == XUI_MESSAGE_WARNING ? NSAlertStyleWarning : NSAlertStyleInformational;
        [alert addButtonWithTitle:@"OK"];
        if (kind == XUI_MESSAGE_CONFIRM) [alert addButtonWithTitle:@"Cancel"];
        return [alert runModal] == NSAlertFirstButtonReturn;
    }
}
