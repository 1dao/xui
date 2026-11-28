#import "macos_settings.h"

@implementation CoduaSettings {
    NSURL *_url;
    NSURLSession *_session;
}

- (instancetype)initWithCatalog:(NSString *)catalog port:(NSString *)port
{
    self = [super init];
    if (!self) return nil;
    NSString *name = catalog.lastPathComponent.stringByDeletingPathExtension;
    NSString *prefix = @"xui-history-";
    if (![name hasPrefix:prefix] || name.length != prefix.length + 32 ||
        port.integerValue < 1 || port.integerValue > 65535 ||
        ![port isEqualToString:[NSString stringWithFormat:@"%ld", (long)port.integerValue]]) return nil;
    NSString *token = [name substringFromIndex:prefix.length];
    NSCharacterSet *hex = [NSCharacterSet characterSetWithCharactersInString:@"0123456789abcdefABCDEF"];
    if ([token rangeOfCharacterFromSet:hex.invertedSet].location != NSNotFound) return nil;
    _url = [NSURL URLWithString:[NSString stringWithFormat:@"http://127.0.0.1:%@/xui/%@", port, token]];
    NSURLSessionConfiguration *cfg = NSURLSessionConfiguration.ephemeralSessionConfiguration;
    cfg.timeoutIntervalForRequest = 8;
    cfg.timeoutIntervalForResource = 12;
    cfg.HTTPShouldSetCookies = NO;
    cfg.URLCredentialStorage = nil;
    cfg.connectionProxyDictionary = @{@"HTTPEnable": @NO, @"HTTPSEnable": @NO, @"SOCKSEnable": @NO};
    _session = [NSURLSession sessionWithConfiguration:cfg];
    return self;
}

- (void)invalidate { [_session invalidateAndCancel]; }

- (void)request:(NSArray<NSString *> *)fields completion:(CoduaSettingsReply)completion
{
    NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:_url];
    request.HTTPMethod = @"POST";
    [request setValue:@"application/octet-stream" forHTTPHeaderField:@"Content-Type"];
    [request setValue:@"1" forHTTPHeaderField:@"X-Codua-Xui"];
    NSMutableData *body = [NSMutableData data];
    const char separator = 0;
    for (NSUInteger i = 0; i < fields.count; ++i) {
        if (i) [body appendBytes:&separator length:1];
        NSString *field = fields[i];
        NSData *utf8 = [field dataUsingEncoding:NSUTF8StringEncoding];
        if (!utf8 || (utf8.length && memchr(utf8.bytes, 0, utf8.length))) {
            completion(nil, @"配置中包含无法保存的字符。");
            return;
        }
        [body appendData:utf8];
    }
    if (body.length > 60 * 1024) {
        completion(nil, @"设置内容过长。");
        return;
    }
    request.HTTPBody = body;
    [[_session dataTaskWithRequest:request completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
        NSString *message = @"无法连接 Codua 设置服务。";
        NSArray<NSString *> *result = nil;
        if (!error && [(NSHTTPURLResponse *)response statusCode] == 200) {
            NSString *payload = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
            if (payload) {
                NSArray *parts = [payload componentsSeparatedByString:[NSString stringWithFormat:@"%C", (unichar)0]];
                if ([parts.firstObject isEqualToString:@"ok"]) {
                    result = parts;
                    message = nil;
                } else if (parts.count > 1) {
                    message = parts[1];
                }
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{ completion(result, message); });
    }] resume];
}
@end

NSTextField *codua_setting_field(NSString *value, NSString *placeholder, BOOL secure)
{
    NSTextField *field = secure ? [[NSSecureTextField alloc] initWithFrame:NSZeroRect] :
        [[NSTextField alloc] initWithFrame:NSZeroRect];
    field.stringValue = value ?: @"";
    field.placeholderString = placeholder;
    field.cell.scrollable = YES;
    field.translatesAutoresizingMaskIntoConstraints = NO;
    [field.widthAnchor constraintGreaterThanOrEqualToConstant:330].active = YES;
    return field;
}

NSModalResponse codua_settings_form(NSString *title, NSString *detail, NSArray<NSString *> *labels,
    NSArray<NSView *> *controls, NSArray<NSString *> *buttons)
{
    NSAlert *alert = [NSAlert new];
    alert.messageText = title;
    if (detail.length) alert.informativeText = detail;
    for (NSString *button in buttons) [alert addButtonWithTitle:button];
    if (controls.count) {
        NSMutableArray *rows = [NSMutableArray arrayWithCapacity:controls.count];
        for (NSUInteger i = 0; i < controls.count; ++i) {
            NSTextField *label = [NSTextField labelWithString:labels[i]];
            [rows addObject:@[label, controls[i]]];
        }
        NSGridView *grid = [NSGridView gridViewWithViews:rows];
        grid.rowSpacing = 9;
        grid.columnSpacing = 12;
        [grid columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
        [grid columnAtIndex:1].xPlacement = NSGridCellPlacementFill;
        grid.frame = (NSRect){NSZeroPoint, grid.fittingSize};
        alert.accessoryView = grid;
        [alert.window setInitialFirstResponder:controls.firstObject];
    }
    return [alert runModal];
}

void codua_settings_message(NSString *title, NSString *detail)
{
    codua_settings_form(title, detail, @[], @[], @[@"确定"]);
}
