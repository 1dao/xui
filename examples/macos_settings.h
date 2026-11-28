#import <AppKit/AppKit.h>

typedef void (^CoduaSettingsReply)(NSArray<NSString *> *fields, NSString *error);

@interface CoduaSettings : NSObject
- (instancetype)initWithCatalog:(NSString *)catalog port:(NSString *)port;
- (void)request:(NSArray<NSString *> *)fields completion:(CoduaSettingsReply)completion;
- (void)invalidate;
@end

NSTextField *codua_setting_field(NSString *value, NSString *placeholder, BOOL secure);
NSModalResponse codua_settings_form(NSString *title, NSString *detail, NSArray<NSString *> *labels,
    NSArray<NSView *> *controls, NSArray<NSString *> *buttons);
void codua_settings_message(NSString *title, NSString *detail);
