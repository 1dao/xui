#import <AppKit/AppKit.h>

typedef void (^CoduaSettingsReply)(NSArray<NSString *> *fields, NSString *error);

@interface CoduaSettings : NSObject
- (instancetype)initWithCatalog:(NSString *)catalog port:(NSString *)port;
- (void)request:(NSArray<NSString *> *)fields completion:(CoduaSettingsReply)completion;
- (void)invalidate;
@end
