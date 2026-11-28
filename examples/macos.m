#import <AppKit/AppKit.h>
#import <MetalKit/MetalKit.h>
#import <QuartzCore/QuartzCore.h>

#import "appkit_controls.h"
#include "chat_history.h"
#import "macos_settings.h"
#include "metal_renderer.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

@interface CoduaCanvas : MTKView
@property(nonatomic, assign) xui_ui *ui;
@property(nonatomic) xui_widget_id transcript;
- (BOOL)copyTranscript;
@end

@implementation CoduaCanvas
- (BOOL)isFlipped { return YES; }
- (void)updateTrackingAreas
{
    [super updateTrackingAreas];
    for (NSTrackingArea *area in self.trackingAreas) [self removeTrackingArea:area];
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect
        options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
            NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect owner:self userInfo:nil]];
}
- (xui_point)position:(NSEvent *)event
{
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    return (xui_point){point.x, point.y};
}
- (void)mouseMoved:(NSEvent *)event
{
    if (xui_pointer_move(self.ui, [self position:event])) [self setNeedsDisplay:YES];
}
- (void)mouseDragged:(NSEvent *)event { [self mouseMoved:event]; }
- (void)mouseExited:(NSEvent *)event
{
    (void)event;
    if (xui_pointer_leave(self.ui)) [self setNeedsDisplay:YES];
}
- (void)mouseDown:(NSEvent *)event
{
    if (xui_pointer_down(self.ui, [self position:event])) [self setNeedsDisplay:YES];
}
- (void)mouseUp:(NSEvent *)event
{
    if (xui_pointer_up(self.ui, [self position:event])) [self setNeedsDisplay:YES];
}
- (void)scrollWheel:(NSEvent *)event
{
    const float rows = -event.scrollingDeltaY / (event.hasPreciseScrollingDeltas ? 24 : 1);
    if (xui_pointer_scroll(self.ui, [self position:event], rows)) [self setNeedsDisplay:YES];
}
- (BOOL)copyTranscript
{
    size_t bytes = xui_tree_copy_text(self.ui, self.transcript, NULL, 0);
    if (bytes <= 1) return NO;
    NSMutableData *buffer = [NSMutableData dataWithLength:bytes];
    if (xui_tree_copy_text(self.ui, self.transcript, buffer.mutableBytes, bytes) != bytes) return NO;
    NSString *text = [[NSString alloc] initWithBytes:buffer.bytes length:bytes - 1 encoding:NSUTF8StringEncoding];
    if (!text.length) return NO;
    [NSPasteboard.generalPasteboard clearContents];
    return [NSPasteboard.generalPasteboard setString:text forType:NSPasteboardTypeString];
}
- (void)copySelectedTranscript:(id)sender
{
    (void)sender;
    [self copyTranscript];
}
- (NSMenu *)menuForEvent:(NSEvent *)event
{
    xui_rect bounds = {0};
    xui_point point = [self position:event];
    if (!xui_get_visible_bounds(self.ui, self.transcript, &bounds) ||
        !NSPointInRect(NSMakePoint(point.x, point.y), NSMakeRect(bounds.x, bounds.y, bounds.width, bounds.height)) ||
        xui_tree_copy_text(self.ui, self.transcript, NULL, 0) <= 1) return [super menuForEvent:event];
    NSMenu *menu = [NSMenu new];
    NSMenuItem *copy = [menu addItemWithTitle:@"复制选中文字" action:@selector(copySelectedTranscript:) keyEquivalent:@""];
    copy.target = self;
    return menu;
}
@end

@interface CoduaHistorySplitter : NSView
@property(nonatomic, assign) xui_splitter *splitter;
@property(nonatomic, copy) void (^dragHistory)(xui_point point);
@end

@implementation CoduaHistorySplitter
- (void)resetCursorRects
{
    [super resetCursorRects];
    [self addCursorRect:self.bounds cursor:NSCursor.resizeLeftRightCursor];
}
- (BOOL)mouseDownCanMoveWindow { return NO; }
- (void)mouseDown:(NSEvent *)event
{
    NSPoint point = [self.superview convertPoint:event.locationInWindow fromView:nil];
    NSRect frame = self.frame;
    xui_splitter_begin(self.splitter, (xui_rect){frame.origin.x, frame.origin.y, frame.size.width, frame.size.height},
        (xui_point){point.x, point.y});
}
- (void)mouseDragged:(NSEvent *)event
{
    if (!self.dragHistory) return;
    NSPoint point = [self.superview convertPoint:event.locationInWindow fromView:nil];
    self.dragHistory((xui_point){point.x, point.y});
}
- (void)mouseUp:(NSEvent *)event
{
    (void)event;
    xui_splitter_cancel(self.splitter);
}
@end

@interface CoduaEditor : NSTextView
@property(nonatomic, copy) dispatch_block_t send;
@property(nonatomic, copy) BOOL (^copyTranscript)(void);
@property(nonatomic, copy) BOOL (^hasTranscriptSelection)(void);
@end

@implementation CoduaEditor
- (void)drawRect:(NSRect)dirtyRect
{
    [super drawRect:dirtyRect];
    if (self.string.length || self.hasMarkedText) return;
    NSPoint origin = self.textContainerOrigin;
    origin.x += self.textContainer.lineFragmentPadding;
    [@"输入消息…" drawAtPoint:origin withAttributes:@{
        NSForegroundColorAttributeName: NSColor.placeholderTextColor,
        NSFontAttributeName: self.font ?: [NSFont systemFontOfSize:15]
    }];
}

- (BOOL)validateUserInterfaceItem:(id<NSValidatedUserInterfaceItem>)item
{
    if (item.action == @selector(copy:) && self.hasTranscriptSelection && self.hasTranscriptSelection()) return YES;
    return [super validateUserInterfaceItem:item];
}

- (void)copy:(id)sender
{
    if (self.selectedRange.length || !self.copyTranscript || !self.copyTranscript()) [super copy:sender];
}

- (BOOL)performKeyEquivalent:(NSEvent *)event
{
    const NSEventModifierFlags modifiers = event.modifierFlags & (NSEventModifierFlagCommand |
        NSEventModifierFlagShift | NSEventModifierFlagControl | NSEventModifierFlagOption);
    NSString *key = event.charactersIgnoringModifiers;
    if (modifiers == NSEventModifierFlagCommand && !self.hasMarkedText &&
        ([key isEqualToString:@"\r"] || [key isEqualToString:@"\003"])) {
        if (!event.isARepeat) self.send();
        return YES;
    }
    return [super performKeyEquivalent:event];
}
@end

@interface CoduaInspectorTable : NSTableView
@end

@implementation CoduaInspectorTable
- (void)keyDown:(NSEvent *)event
{
    NSString *key = event.charactersIgnoringModifiers;
    if (self.selectedRow >= 0 && ([key isEqualToString:@"\r"] || [key isEqualToString:@"\003"])) {
        [NSApp sendAction:self.doubleAction to:self.target from:self];
    } else {
        [super keyDown:event];
    }
}
@end

typedef NS_ENUM(NSInteger, CoduaInspector) {
    CoduaInspectorClosed, CoduaInspectorWorkspace, CoduaInspectorModels, CoduaInspectorTools, CoduaInspectorLogs
};

@interface CoduaHost : NSObject <NSWindowDelegate, MTKViewDelegate, NSSearchFieldDelegate, NSTextViewDelegate,
    NSTableViewDataSource, NSTableViewDelegate> {
    NSString *_path;
    NSString *_testSession;
    NSData *_lastStream;
    NSWindow *_window;
    CoduaCanvas *_canvas;
    CoduaEditor *_editor;
    NSScrollView *_editorScroll;
    NSPopUpButton *_models;
    NSSearchField *_search;
    NSButton *_send, *_newChat;
    NSButton *_menuButton, *_sidebarButton, *_collapseButton, *_actions, *_attach;
    CoduaHistorySplitter *_historySplitter;
    NSImage *_sessionActionsImage, *_disabledSessionActionsImage;
    NSButton *_inspectorAction, *_inspectorClose;
    NSTextField *_inspectorTitle, *_inspectorDetail;
    NSScrollView *_inspectorScroll;
    NSTableView *_inspectorTable;
    NSMutableArray<NSArray<NSString *> *> *_inspectorRows;
    NSArray<NSString *> *_modelKeys;
    NSString *_workspace;
    NSString *_workspaceDirectory;
    CoduaSettings *_settings;
    CoduaInspector _inspector;
    codua_chat_theme _theme;
    BOOL _sidebarVisible, _historyCollapsed, _settingsPending;
    BOOL _closing;
    NSUInteger _inspectorRevision;
    NSTimeInterval _nextInspectorRefresh;
    NSArray<NSButton *> *_starters;
    NSTimer *_timer;
    id<MTLCommandQueue> _queue;
    xui_metal_renderer *_renderer;
    xui_ui *_ui;
    codua_chat_view _view;
    codua_chat_session *_session;
    codua_chat_history *_history;
    BOOL _selfTest, _testChat, _testOpened, _testSent, _testSawStream, _testStopped, _testFinished, _framePresented;
    NSUInteger _testSettingsPhase;
    BOOL _testRequestPending;
    NSString *_testModelKey, *_testLogID;
    NSString *_testMCPURL;
    NSUInteger _testHistoryPhase;
    BOOL _testWorkspaceReady, _testModelPanelReady;
    NSTimeInterval _testDeadline;
}
@property(nonatomic, readonly) int result;
- (instancetype)initWithHistory:(NSString *)path port:(NSString *)port selfTest:(BOOL)selfTest testChat:(BOOL)testChat;
- (BOOL)showWithLayout:(NSString *)path;
- (void)openSession:(NSString *)session;
- (void)pickWorkspace;
@end

static bool write_request(void *context, const char *id, const char *action, unsigned profile, const char *text);
static bool write_cancel(void *context);

static void route_layout_event(void *context, const xui_layout_event *event)
{
    CoduaHost *host = (__bridge CoduaHost *)context;
    if (event->type == XUI_ACTION_CLICK && strcmp(event->name, "chat.workspace.pick") == 0) {
        [host pickWorkspace];
    } else if (event->type == XUI_ACTION_SELECT && strcmp(event->name, "chat.history.open") == 0 &&
        event->node_id && strncmp(event->node_id, "s:", 2) == 0) {
        [host openSession:[NSString stringWithUTF8String:event->node_id + 2]];
    }
}

static bool history_matches(void *context, const char *label)
{
    NSString *query = (__bridge NSString *)context;
    NSString *title = [NSString stringWithUTF8String:label];
    return title && [title rangeOfString:query options:NSCaseInsensitiveSearch].location != NSNotFound;
}

@implementation CoduaHost
- (instancetype)initWithHistory:(NSString *)path port:(NSString *)port selfTest:(BOOL)selfTest testChat:(BOOL)testChat
{
    self = [super init];
    if (self) {
        _path = [path copy];
        _selfTest = selfTest;
        _testChat = testChat;
        _settings = [[CoduaSettings alloc] initWithCatalog:path port:port];
        _sidebarVisible = YES;
        _inspectorRows = [NSMutableArray array];
    }
    return self;
}

- (void)dealloc
{
    [_timer invalidate];
    [_settings invalidate];
    _canvas.delegate = nil;
    _window.delegate = nil;
    codua_chat_history_destroy(_history);
    codua_chat_session_destroy(_session);
    xui_destroy(_ui);
    xui_metal_destroy(_renderer);
}

- (BOOL)writeRequest:(const char *)id action:(const char *)action profile:(unsigned)profile text:(const char *)text
{
    char *request = codua_chat_encode_request(id, action, profile, text);
    if (!request) return NO;
    NSData *data = [NSData dataWithBytesNoCopy:request length:strlen(request) freeWhenDone:YES];
    NSString *path = [_path stringByAppendingString:@".select"];
    [NSFileManager.defaultManager removeItemAtPath:[_path stringByAppendingString:@".cancel"] error:NULL];
    return [data writeToFile:path atomically:YES];
}

- (BOOL)writeCancel
{
    return [@"stop\n" writeToFile:[_path stringByAppendingString:@".cancel"] atomically:YES
        encoding:NSUTF8StringEncoding error:NULL];
}

- (unsigned)selectedProfile
{
    return (unsigned)(_models.indexOfSelectedItem + 1);
}

- (BOOL)refreshHistory
{
    NSString *query = [_search.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
    codua_chat_state state = codua_chat_get_state(_session);
    BOOL updated = codua_chat_history_show(_history, _ui, _view.history, state.current_id,
        query.length ? history_matches : NULL, (__bridge void *)query);
    [_canvas setNeedsDisplay:YES];
    return updated;
}

- (BOOL)replaceHistory:(const codua_chat_catalog *)catalog
{
    codua_chat_history *history = codua_chat_history_create(catalog);
    if (!history) return NO;
    codua_chat_history_destroy(_history);
    _history = history;
    return YES;
}

- (void)layoutControls
{
    NSSize size = _canvas.bounds.size;
    codua_chat_state state = codua_chat_get_state(_session);
    BOOL idleNew = !state.has_transcript && !*state.pending_id && strcmp(state.current_id, "new") == 0;
    BOOL sidebar = _sidebarVisible && (_inspector == CoduaInspectorClosed || size.width >= 990);
    codua_chat_layout(&_view, _ui, size.width, size.height, NULL, idleNew, sidebar,
        _inspector != CoduaInspectorClosed);
    xui_rect splitter = {0};
    codua_chat_history_splitter(&_view, _ui, &splitter);
    xui_appkit_place_control(_historySplitter, splitter);
    xui_appkit_sync_slot(_editorScroll, _ui, _view.control_slots[CODUA_EDITOR]);
    const NSSize editorArea = _editorScroll.contentSize;
    if (editorArea.width > 0 && editorArea.height > 0) {
        _editor.minSize = NSMakeSize(0, editorArea.height);
        const NSSize current = _editor.frame.size;
        if (current.width != editorArea.width || current.height < editorArea.height) {
            [_editor setFrameSize:NSMakeSize(editorArea.width, fmax(current.height, editorArea.height))];
        }
    }
    xui_appkit_sync_slot(_models, _ui, _view.control_slots[CODUA_MODELS]);
    xui_appkit_sync_slot(_send, _ui, _view.control_slots[CODUA_SEND]);
    xui_appkit_sync_slot(_search, _ui, _view.control_slots[CODUA_SEARCH]);
    xui_appkit_sync_slot(_newChat, _ui, _view.control_slots[CODUA_CLASSIC_TAB]);
    xui_appkit_sync_slot(_sidebarButton, _ui, _view.control_slots[CODUA_CLASSIC_SIDEBAR]);
    xui_appkit_sync_slot(_collapseButton, _ui, _view.control_slots[CODUA_CLASSIC_COLLAPSE]);
    xui_appkit_place_control(_menuButton, (xui_rect){size.width - 50, 5, 40, 28});
    xui_appkit_sync_slot(_attach, _ui, _view.control_slots[CODUA_CLASSIC_ATTACH]);
    xui_appkit_sync_slot(_actions, _ui, _view.control_slots[CODUA_ACTIONS]);
    NSView *inspectorControls[] = {_inspectorTitle, _inspectorAction, _inspectorClose, _inspectorDetail, _inspectorScroll};
    for (int i = 0; i < CODUA_INSPECTOR_CONTROL_COUNT; ++i) {
        if (i == CODUA_INSPECTOR_ACTION) {
            xui_rect rect = {0};
            if (xui_get_visible_bounds(_ui, _view.inspector_slots[i], &rect)) {
                rect.x -= 10;
                rect.width += 10;
            }
            xui_appkit_place_control(inspectorControls[i], rect);
        } else {
            xui_appkit_sync_slot(inspectorControls[i], _ui, _view.inspector_slots[i]);
        }
    }
    for (NSUInteger i = 0; i < _starters.count; ++i)
        xui_appkit_sync_slot(_starters[i], _ui, _view.control_slots[CODUA_START_PROJECT + i]);
    [_canvas setNeedsDisplay:YES];
}

- (void)syncControls
{
    codua_chat_state state = codua_chat_get_state(_session);
    _editor.editable = state.editor_enabled;
    _models.enabled = state.models_enabled && !_settingsPending && _models.numberOfItems > 0;
    BOOL sending = state.send == CODUA_CHAT_SEND_STOP || state.send == CODUA_CHAT_SEND_STOPPING;
    _send.title = sending ? @"■" : @"↑";
    _send.toolTip = [NSString stringWithUTF8String:state.send_label];
    NSString *text = [_editor.string stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    _send.enabled = state.send == CODUA_CHAT_SEND_STOP ||
        (state.send == CODUA_CHAT_SEND_READY && !_settingsPending && text.length > 0);
    _newChat.enabled = !*state.pending_id;
    _actions.enabled = !*state.pending_id && codua_chat_history_flags(_history, state.current_id);
    _actions.image = _actions.enabled ? _sessionActionsImage : _disabledSessionActionsImage;
    _attach.enabled = state.editor_enabled;
    [self layoutControls];
}

- (void)reportResult:(codua_chat_result)result
{
    if (result == CODUA_CHAT_FAILED) xui_set_text(_ui, _view.activity, "无法更新会话。");
    [self syncControls];
}

- (void)openSession:(NSString *)session
{
    if (![session isEqualToString:@"new"] && !codua_chat_history_flags(_history, session.UTF8String)) return;
    [self reportResult:codua_chat_request(_session, CODUA_CHAT_OPEN, session.UTF8String, [self selectedProfile])];
}

- (void)newChat:(id)sender
{
    (void)sender;
    [self openSession:@"new"];
    [_window makeFirstResponder:_editor];
}

- (void)send:(id)sender
{
    (void)sender;
    codua_chat_state state = codua_chat_get_state(_session);
    if (_settingsPending && state.send == CODUA_CHAT_SEND_READY) return;
    codua_chat_result result = state.send == CODUA_CHAT_SEND_STOP ? codua_chat_stop(_session) :
        codua_chat_request(_session, CODUA_CHAT_SEND, _editor.string.UTF8String, [self selectedProfile]);
    [self reportResult:result];
    if (result == CODUA_CHAT_CHANGED && _inspector == CoduaInspectorLogs) [self refreshInspector];
}

- (void)insertStarter:(NSButton *)sender
{
    NSArray<NSString *> *prompts = @[
        @"请介绍当前项目的结构、主要模块和运行方式。",
        @"我想实现一个新功能。请先查看现有实现，再和我一起明确需求。",
        @"请根据下面的现象和日志，帮我定位问题："
    ];
    [_window makeFirstResponder:_editor];
    _editor.selectedRange = NSMakeRange(_editor.string.length, 0);
    NSString *prompt = prompts[sender.tag];
    [_editor insertText:_editor.string.length ? [@"\n\n" stringByAppendingString:prompt] : prompt
        replacementRange:_editor.selectedRange];
}

- (void)toggleSidebar:(id)sender
{
    (void)sender;
    _sidebarVisible = !_sidebarVisible;
    [self layoutControls];
}

- (void)toggleHistory:(id)sender
{
    (void)sender;
    _historyCollapsed = !_historyCollapsed;
    _collapseButton.title = _historyCollapsed ? @"展开" : @"折叠";
    xui_tree_expand_all(_ui, _view.history, !_historyCollapsed);
    [_canvas setNeedsDisplay:YES];
}

- (void)chooseConversationAction:(NSMenuItem *)sender
{
    codua_chat_state state = codua_chat_get_state(_session);
    if (*state.pending_id || !codua_chat_history_flags(_history, state.current_id)) return;
    codua_chat_action action = (codua_chat_action)sender.tag;
    NSString *value = @"";
    if (action == CODUA_CHAT_RENAME) {
        NSTextField *name = codua_setting_field([NSString stringWithUTF8String:state.title], nil, NO);
        if (codua_settings_form(@"重命名会话", nil, @[@"名称"], @[name], @[@"保存", @"取消"])
            != NSAlertFirstButtonReturn) return;
        value = name.stringValue;
    } else if (action == CODUA_CHAT_DELETE &&
        codua_settings_form(@"删除此会话？", @"此操作会删除本地会话记录。", @[], @[], @[@"取消", @"删除"])
            != NSAlertSecondButtonReturn) {
        return;
    }
    [self reportResult:codua_chat_request(_session, action, value.UTF8String, [self selectedProfile])];
}

- (void)showConversationActions:(NSButton *)button
{
    codua_chat_state state = codua_chat_get_state(_session);
    BOOL pinned = (codua_chat_history_flags(_history, state.current_id) & CODUA_HISTORY_PINNED) != 0;
    NSMenu *menu = [NSMenu new];
    NSArray *titles = @[@"重命名", pinned ? @"取消置顶" : @"置顶", @"删除"];
    for (NSUInteger i = 0; i < titles.count; ++i) {
        NSMenuItem *item = [menu addItemWithTitle:titles[i] action:@selector(chooseConversationAction:) keyEquivalent:@""];
        item.target = self;
        item.tag = CODUA_CHAT_RENAME + (NSInteger)i;
    }
    [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, NSHeight(button.bounds)) inView:button];
}

- (void)insertFileURL:(NSURL *)url
{
    if (!_editor.editable) return;
    NSString *prefix = [_workspace isEqualToString:@"/"] ? @"/" : [_workspace stringByAppendingString:@"/"];
    NSString *path = [url.path hasPrefix:prefix] ? [url.path substringFromIndex:prefix.length] : url.path;
    if (!path.length || [path rangeOfCharacterFromSet:[NSCharacterSet characterSetWithCharactersInString:@"\r\n\""]].location != NSNotFound) {
        codua_settings_message(@"无法引用文件", @"路径中含有引号或换行。");
        return;
    }
    NSString *separator = _editor.string.length && ![NSCharacterSet.whitespaceAndNewlineCharacterSet
        characterIsMember:[_editor.string characterAtIndex:_editor.string.length - 1]] ? @" " : @"";
    [_window makeFirstResponder:_editor];
    [_editor insertText:[NSString stringWithFormat:@"%@@\"%@\" ", separator, path]
        replacementRange:NSMakeRange(_editor.string.length, 0)];
}

- (void)attachFile:(id)sender
{
    (void)sender;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.directoryURL = [NSURL fileURLWithPath:_workspace isDirectory:YES];
    panel.allowsMultipleSelection = YES;
    [panel beginSheetModalForWindow:_window completionHandler:^(NSModalResponse result) {
        if (result == NSModalResponseOK) for (NSURL *url in panel.URLs) [self insertFileURL:url];
    }];
}

- (void)pickWorkspace
{
    if (*codua_chat_get_state(_session).pending_id || _window.attachedSheet) return;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.title = @"选择工作区目录";
    panel.canChooseFiles = NO;
    panel.canChooseDirectories = YES;
    panel.directoryURL = [NSURL fileURLWithPath:_workspace isDirectory:YES];
    [panel beginSheetModalForWindow:_window completionHandler:^(NSModalResponse result) {
        if (result == NSModalResponseOK) {
            [self reportResult:codua_chat_request(self->_session, CODUA_CHAT_WORKSPACE,
                panel.URL.path.UTF8String, [self selectedProfile])];
        }
    }];
}

- (NSString *)activeModelKey
{
    NSUInteger i = [self selectedProfile];
    return i > 0 && i <= _modelKeys.count ? _modelKeys[i - 1] : @"";
}

- (void)applyModelCatalog:(NSArray<NSString *> *)fields
{
    if (fields.count < 2 || fields.count % 2) return;
    NSMutableArray *keys = [NSMutableArray array];
    [_models removeAllItems];
    for (NSUInteger i = 2; i < fields.count; i += 2) {
        [keys addObject:fields[i + 1]];
        [_models.menu addItem:[[NSMenuItem alloc] initWithTitle:fields[i] action:NULL keyEquivalent:@""]];
    }
    _modelKeys = [keys copy];
    if (keys.count) [_models selectItemAtIndex:MIN((NSInteger)keys.count - 1, MAX(0, fields[1].integerValue - 1))];
    [self syncControls];
}

- (void)updateModels:(NSArray<NSString *> *)request
{
    if (_settingsPending) return;
    _settingsPending = YES;
    [self syncControls];
    __weak CoduaHost *weakSelf = self;
    [_settings request:request completion:^(NSArray<NSString *> *fields, NSString *error) {
        CoduaHost *host = weakSelf;
        if (!host || host->_closing) return;
        host->_settingsPending = NO;
        if (error) codua_settings_message(@"模型设置", error);
        else [host applyModelCatalog:fields];
        [host syncControls];
        if (host->_inspector == CoduaInspectorModels) [host refreshInspector];
    }];
}

- (void)presentModel:(NSArray<NSString *> *)data key:(NSString *)key
{
    if (data.count != 11) return;
    BOOL add = !key.length;
    NSTextField *name = codua_setting_field(data[1], @"在下拉列表中显示的名称", NO);
    NSTextField *url = codua_setting_field(data[2], @"https://服务地址", NO);
    NSTextField *model = codua_setting_field(data[3], @"模型 ID", NO);
    NSPopUpButton *format = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    NSArray *formats = @[@"", @"anthropic", @"openai", @"responses"];
    [format addItemsWithTitles:@[@"自动识别", @"Anthropic Messages", @"OpenAI Chat Completions", @"OpenAI Responses"]];
    NSUInteger formatIndex = [formats indexOfObject:data[4]];
    [format selectItemAtIndex:formatIndex == NSNotFound ? 0 : (NSInteger)formatIndex];
    NSTextField *token = codua_setting_field(@"", [data[10] isEqualToString:@"1"] ? @"已设置，留空保留" : @"输入服务提供方的 API Key", YES);
    NSTextField *proxy = codua_setting_field(@"", data[9].length ? @"已设置，留空保留" : @"可选，留空使用默认配置", NO);
    NSMutableArray *buttons = [NSMutableArray arrayWithArray:@[@"保存", @"取消"]];
    if (!add) [buttons addObject:@"在当前会话使用"];
    BOOL remove = [data[8] isEqualToString:@"delete"];
    BOOL restore = [data[8] isEqualToString:@"restore"];
    if (remove || restore) [buttons addObject:remove ? @"删除模型" : @"恢复配置文件"];
    NSString *details = add ? @"填写服务地址、模型 ID 和该服务所需的凭据。" :
        [NSString stringWithFormat:@"%@  %@", data[7], data[6].length ? data[6] : data[5]];
    NSModalResponse result = codua_settings_form(add ? @"添加模型" : @"模型配置", details,
        @[@"显示名称", @"服务地址", @"模型 ID", @"协议", @"API Key", @"代理"],
        @[name, url, model, format, token, proxy], buttons);
    if (result == NSAlertFirstButtonReturn) {
        [self updateModels:@[add ? @"model-add" : @"model-save", key, name.stringValue, url.stringValue,
            model.stringValue, formats[(NSUInteger)format.indexOfSelectedItem], token.stringValue,
            proxy.stringValue, [self activeModelKey]]];
    } else if (!add && result == NSAlertThirdButtonReturn) {
        NSUInteger i = [_modelKeys indexOfObject:key];
        if (i != NSNotFound && _models.enabled) [_models selectItemAtIndex:(NSInteger)i];
    } else if ((remove || restore) && result == NSAlertThirdButtonReturn + 1 &&
        codua_settings_form(remove ? @"删除此模型？" : @"恢复配置文件中的模型设置？", nil, @[], @[],
            @[@"取消", @"确认"]) == NSAlertSecondButtonReturn) {
        [self updateModels:@[remove ? @"model-delete" : @"model-restore", key, @"", @"", @"", @"", @"", @"", [self activeModelKey]]];
    }
    token.stringValue = @"";
}

- (void)editModel:(NSString *)key
{
    if (!key.length) {
        [self presentModel:@[@"ok", @"", @"", @"", @"", @"", @"", @"", @"", @"", @"0"] key:key];
        return;
    }
    __weak CoduaHost *weakSelf = self;
    [_settings request:@[@"model-read", key] completion:^(NSArray<NSString *> *data, NSString *error) {
        CoduaHost *host = weakSelf;
        if (!host || host->_closing) return;
        if (error) codua_settings_message(@"模型设置", error);
        else [host presentModel:data key:key];
    }];
}

- (void)editMCP:(NSString *)key data:(NSArray<NSString *> *)data
{
    if (data.count != 7) return;
    BOOL project = [data[5] isEqualToString:@"project"];
    NSTextField *name = codua_setting_field(data[1], nil, NO);
    NSTextField *kind = codua_setting_field(data[2], @"http、sse 或 stdio", NO);
    NSTextField *address = codua_setting_field(data[3], nil, NO);
    NSTextField *args = codua_setting_field(data[4], @"[]", NO);
    NSTextField *variables = codua_setting_field(@"", [data[6] isEqualToString:@"1"] ? @"已配置，留空保留" : @"JSON 对象", YES);
    NSArray<NSTextField *> *controls = @[name, kind, address, args, variables];
    if (project) for (NSTextField *field in controls) field.editable = NO;
    NSArray *buttons = project ? @[@"关闭"] : (!key.length ? @[@"保存", @"取消"] : @[@"保存", @"取消", @"删除"]);
    NSModalResponse result = codua_settings_form(project ? @"项目 MCP 服务器" : @"MCP 服务器",
        project ? @"在工作区的 .mcp.json 中编辑此配置。" : @"保存后会重新连接服务器。",
        @[@"名称", @"传输方式", @"服务地址或命令", @"命令参数 JSON", @"变量或请求头 JSON"], controls, buttons);
    if (project) return;
    NSString *profile = [NSString stringWithFormat:@"%u", [self selectedProfile]];
    if (result == NSAlertFirstButtonReturn) {
        [self requestInspector:@[@"mcp-save", key, name.stringValue, kind.stringValue, address.stringValue,
            args.stringValue, variables.stringValue, profile]];
    } else if (result == NSAlertThirdButtonReturn &&
        codua_settings_form(@"删除此 MCP 服务器？", nil, @[], @[], @[@"取消", @"删除"]) == NSAlertSecondButtonReturn) {
        [self requestInspector:@[@"mcp-delete", key, @"", @"", @"", @"", @"", profile]];
    }
}

- (void)showLog:(NSString *)key fields:(NSArray<NSString *> *)fields
{
    if (fields.count != 4) return;
    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 530, 360)];
    NSTextView *view = [[NSTextView alloc] initWithFrame:scroll.bounds];
    view.editable = NO;
    view.font = [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightRegular];
    view.autoresizingMask = NSViewWidthSizable;
    view.textContainer.widthTracksTextView = YES;
    view.string = [NSString stringWithFormat:@"%@\n\n请求\n%@\n\n响应\n%@", fields[1], fields[2], fields[3]];
    scroll.hasVerticalScroller = YES;
    scroll.documentView = view;
    NSAlert *alert = [NSAlert new];
    alert.messageText = @"API 请求详情";
    alert.accessoryView = scroll;
    for (NSString *button in @[@"关闭", @"复制请求", @"复制响应"]) [alert addButtonWithTitle:button];
    NSModalResponse result = [alert runModal];
    if (result != NSAlertSecondButtonReturn && result != NSAlertThirdButtonReturn) return;
    [_settings request:@[result == NSAlertSecondButtonReturn ? @"log-request" : @"log-response", key]
        completion:^(NSArray<NSString *> *data, NSString *error) {
        if (error) codua_settings_message(@"API 请求记录", error);
        else if (data.count == 2) {
            [NSPasteboard.generalPasteboard clearContents];
            [NSPasteboard.generalPasteboard setString:data[1] forType:NSPasteboardTypeString];
        }
    }];
}

- (void)updateWorkspace:(NSString *)workspace
{
    NSString *absolute = workspace.isAbsolutePath ? workspace :
        [NSFileManager.defaultManager.currentDirectoryPath stringByAppendingPathComponent:workspace];
    absolute = absolute.stringByStandardizingPath;
    if ([_workspace isEqualToString:absolute]) return;
    _workspace = absolute;
    _workspaceDirectory = absolute;
    xui_set_text(_ui, _view.workspace, (_workspace.lastPathComponent.length ? _workspace.lastPathComponent : _workspace).UTF8String);
    if (_inspector == CoduaInspectorWorkspace) [self refreshInspector];
}

- (void)loadWorkspace
{
    [_inspectorRows removeAllObjects];
    _inspectorDetail.stringValue = _workspaceDirectory ?: @"";
    if (![_workspaceDirectory isEqualToString:_workspace]) {
        [_inspectorRows addObject:@[@"directory", _workspaceDirectory.stringByDeletingLastPathComponent, @"↰ 上一级"]];
    }
    NSURL *directory = [NSURL fileURLWithPath:_workspaceDirectory isDirectory:YES];
    NSError *error;
    NSArray<NSURL *> *files = [NSFileManager.defaultManager contentsOfDirectoryAtURL:directory
        includingPropertiesForKeys:@[NSURLIsDirectoryKey, NSURLIsSymbolicLinkKey]
        options:NSDirectoryEnumerationSkipsHiddenFiles error:&error];
    if (!files) [_inspectorRows addObject:@[@"info", @"", error.localizedDescription ?: @"无法读取工作区"]];
    NSMutableArray *folders = [NSMutableArray array], *documents = [NSMutableArray array];
    files = [files sortedArrayUsingComparator:^NSComparisonResult(NSURL *a, NSURL *b) {
        return [a.lastPathComponent localizedStandardCompare:b.lastPathComponent];
    }];
    for (NSURL *file in files) {
        NSNumber *directoryFlag = nil, *symbolicLink = nil;
        [file getResourceValue:&directoryFlag forKey:NSURLIsDirectoryKey error:NULL];
        [file getResourceValue:&symbolicLink forKey:NSURLIsSymbolicLinkKey error:NULL];
        BOOL folder = directoryFlag.boolValue && !symbolicLink.boolValue;
        [folder ? folders : documents addObject:@[folder ? @"directory" : @"file", file.path,
            folder ? [file.lastPathComponent stringByAppendingString:@"/"] : file.lastPathComponent]];
    }
    [_inspectorRows addObjectsFromArray:folders];
    [_inspectorRows addObjectsFromArray:documents];
    if (!_inspectorRows.count) [_inspectorRows addObject:@[@"info", @"", @"空目录"]];
    [_inspectorTable reloadData];
}

- (void)showInspectorRows:(NSArray<NSString *> *)fields
{
    if (fields.count < 2) return;
    NSMutableArray *rows = [NSMutableArray array];
    switch (_inspector) {
        case CoduaInspectorModels:
            if (fields.count % 2) return;
            if (!_settingsPending) {
                if (!_modelKeys && [self selectedProfile] > 1) {
                    NSMutableArray *catalog = [fields mutableCopy];
                    catalog[1] = [NSString stringWithFormat:@"%u", [self selectedProfile]];
                    [self applyModelCatalog:catalog];
                } else {
                    [self applyModelCatalog:fields];
                }
            }
            [rows addObject:@[@"model", @"", @"＋ 添加模型"]];
            for (NSUInteger i = 2; i < fields.count; i += 2)
                [rows addObject:@[@"model", fields[i + 1], fields[i]]];
            _inspectorDetail.stringValue = @"双击模型进行配置或切换";
            break;
        case CoduaInspectorTools:
            if ((fields.count - 2) % 3) return;
            [rows addObject:@[@"mcp", @"", @"＋ 添加 MCP 服务器"]];
            for (NSUInteger i = 2; i < fields.count; i += 3) {
                NSString *kind = fields[i], *id = fields[i + 1], *label = fields[i + 2];
                [rows addObject:@[kind, id, [kind isEqualToString:@"builtin"] ? id : label, label]];
            }
            _inspectorAction.enabled = ![fields[1] isEqualToString:@"connecting"];
            _inspectorDetail.stringValue = _inspectorAction.enabled ? @"内置工具与 MCP 服务器" : @"正在连接 MCP 服务器…";
            if (!_inspectorAction.enabled) _nextInspectorRefresh = NSProcessInfo.processInfo.systemUptime + 1;
            break;
        case CoduaInspectorLogs:
            if (fields.count % 2) return;
            for (NSUInteger i = 2; i < fields.count; i += 2) [rows addObject:@[@"log", fields[i], fields[i + 1]]];
            if (!rows.count) [rows addObject:@[@"info", @"", @"暂无请求记录"]];
            _inspectorDetail.stringValue = @"双击记录查看请求和响应";
            _inspectorAction.enabled = fields.count > 2;
            if ([fields[1] isEqualToString:@"pending"] || *codua_chat_get_state(_session).pending_id)
                _nextInspectorRefresh = NSProcessInfo.processInfo.systemUptime + 1;
            break;
        default:
            return;
    }
    if ([_inspectorRows isEqualToArray:rows]) return;
    [_inspectorRows setArray:rows];
    [_inspectorTable reloadData];
}

- (void)requestInspector:(NSArray<NSString *> *)request
{
    NSUInteger revision = ++_inspectorRevision;
    _nextInspectorRefresh = 0;
    __weak CoduaHost *weakSelf = self;
    [_settings request:request completion:^(NSArray<NSString *> *fields, NSString *error) {
        CoduaHost *host = weakSelf;
        if (!host || host->_closing || revision != host->_inspectorRevision) return;
        if (error) {
            host->_inspectorDetail.stringValue = error;
            if (![request.firstObject isEqualToString:@"models"] && ![request.firstObject isEqualToString:@"tools"] &&
                ![request.firstObject isEqualToString:@"logs"]) codua_settings_message(host->_inspectorTitle.stringValue, error);
        } else {
            [host showInspectorRows:fields];
        }
    }];
}

- (void)refreshInspector
{
    switch (_inspector) {
        case CoduaInspectorWorkspace: [self loadWorkspace]; break;
        case CoduaInspectorModels: [self requestInspector:@[@"models", [self activeModelKey]]]; break;
        case CoduaInspectorTools: [self requestInspector:@[@"tools"]]; break;
        case CoduaInspectorLogs: [self requestInspector:@[@"logs"]]; break;
        case CoduaInspectorClosed: break;
    }
}

- (void)showInspector:(CoduaInspector)inspector
{
    ++_inspectorRevision;
    _nextInspectorRefresh = 0;
    _inspector = inspector;
    [_inspectorRows removeAllObjects];
    [_inspectorTable reloadData];
    if (inspector != CoduaInspectorClosed) {
        NSArray *titles = @[@"", @"工作区文件", @"模型设置", @"工具与 MCP", @"API 请求记录"];
        _inspectorTitle.stringValue = titles[inspector];
        _inspectorDetail.stringValue = @"正在加载…";
        _inspectorAction.title = inspector == CoduaInspectorTools ? @"重连" :
            inspector == CoduaInspectorLogs ? @"清空" : inspector == CoduaInspectorModels ? @"添加" : @"刷新";
        _inspectorAction.enabled = YES;
        [self refreshInspector];
    }
    [self layoutControls];
}

- (void)modelSettings:(id)sender { (void)sender; [self showInspector:CoduaInspectorModels]; }
- (void)closeInspector:(id)sender { (void)sender; [self showInspector:CoduaInspectorClosed]; }

- (void)inspectorAction:(id)sender
{
    (void)sender;
    if (_inspector == CoduaInspectorModels) {
        [self editModel:@""];
    } else if (_inspector == CoduaInspectorTools) {
        [self requestInspector:@[@"mcp-reload", @"", @"", @"", @"", @"", @"",
            [NSString stringWithFormat:@"%u", [self selectedProfile]]]];
    } else if (_inspector == CoduaInspectorLogs) {
        if (codua_settings_form(@"清空本次运行的 API 请求记录？", nil, @[], @[], @[@"取消", @"清空"])
            == NSAlertSecondButtonReturn) [self requestInspector:@[@"log-clear"]];
    } else {
        [self refreshInspector];
    }
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)tableView
{ (void)tableView; return (NSInteger)_inspectorRows.count; }

- (NSView *)tableView:(NSTableView *)table viewForTableColumn:(NSTableColumn *)column row:(NSInteger)row
{
    (void)table;
    (void)column;
    NSTextField *label = [NSTextField labelWithString:_inspectorRows[(NSUInteger)row][2]];
    label.lineBreakMode = NSLineBreakByTruncatingTail;
    label.toolTip = label.stringValue;
    return label;
}

- (void)activateInspectorRow:(NSTableView *)sender
{
    NSInteger index = sender.clickedRow >= 0 ? sender.clickedRow : sender.selectedRow;
    if (index < 0 || (NSUInteger)index >= _inspectorRows.count) return;
    NSArray<NSString *> *row = _inspectorRows[(NSUInteger)index];
    NSString *kind = row[0], *key = row[1];
    if ([kind isEqualToString:@"model"]) [self editModel:key];
    else if ([kind isEqualToString:@"directory"]) {
        _workspaceDirectory = key;
        [self loadWorkspace];
    } else if ([kind isEqualToString:@"file"]) [self insertFileURL:[NSURL fileURLWithPath:key]];
    else if ([kind isEqualToString:@"mcp"] && !key.length) {
        [self editMCP:key data:@[@"ok", @"", @"http", @"", @"[]", @"user", @"0"]];
    } else if ([kind isEqualToString:@"mcp"] || [kind isEqualToString:@"log"]) {
        BOOL log = [kind isEqualToString:@"log"];
        __weak CoduaHost *weakSelf = self;
        [_settings request:@[log ? @"log-read" : @"mcp-read", key] completion:^(NSArray<NSString *> *fields, NSString *error) {
            CoduaHost *host = weakSelf;
            if (!host || host->_closing) return;
            if (error) codua_settings_message(log ? @"API 请求记录" : @"工具与 MCP", error);
            else if (log) [host showLog:key fields:fields];
            else [host editMCP:key data:fields];
        }];
    } else if (row.count > 3) codua_settings_message([kind isEqualToString:@"builtin"] ? key : @"工具与 MCP", row[3]);
}

static const size_t paletteOffsets[] = {
    offsetof(codua_chat_palette, background), offsetof(codua_chat_palette, sidebar),
    offsetof(codua_chat_palette, field), offsetof(codua_chat_palette, outline), offsetof(codua_chat_palette, title),
    offsetof(codua_chat_palette, heading), offsetof(codua_chat_palette, send), offsetof(codua_chat_palette, send_text),
    offsetof(codua_chat_palette, user_bubble), offsetof(codua_chat_palette, user_text)
};

static NSColor *nativeColor(xui_color c)
{
    return [NSColor colorWithSRGBRed:c.r / 255.0 green:c.g / 255.0 blue:c.b / 255.0 alpha:c.a / 255.0];
}

static NSImage *verticalDotsImage(NSColor *color)
{
    return [NSImage imageWithSize:NSMakeSize(10, 18) flipped:NO drawingHandler:^BOOL(NSRect rect) {
        (void)rect;
        [color setFill];
        for (int i = 0; i < 3; ++i) {
            [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(3.5, 2 + 5.5 * i, 3, 3)] fill];
        }
        return YES;
    }];
}

static codua_chat_palette themePalette(codua_chat_theme theme, NSArray<NSNumber *> *saved)
{
    codua_chat_palette colors = *codua_chat_colors(theme);
    if (saved.count != sizeof(paletteOffsets) / sizeof(paletteOffsets[0])) return colors;
    for (NSUInteger i = 0; i < saved.count; ++i) {
        unsigned rgb = saved[i].unsignedIntValue;
        *(xui_color *)((char *)&colors + paletteOffsets[i]) = (xui_color){rgb >> 16, rgb >> 8, rgb, 255};
    }
    colors.theme.tree.text = colors.heading;
    colors.theme.button.text = colors.send_text;
    return colors;
}

- (NSString *)paletteKeyForTheme:(codua_chat_theme)theme
{
    return [NSString stringWithFormat:@"CoduaXuiPalette-%d", theme];
}

- (void)applyTheme
{
    NSArray *saved = _selfTest ? nil : [NSUserDefaults.standardUserDefaults arrayForKey:[self paletteKeyForTheme:_theme]];
    const codua_chat_palette colors = themePalette(_theme, saved);
    codua_chat_apply_palette(&_view, _ui, _theme, &colors);
    _window.appearance = [NSAppearance appearanceNamed:_theme == CODUA_THEME_DARK ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    _editor.textColor = nativeColor(colors.heading);
    _editor.insertionPointColor = _editor.textColor;
    NSDictionary *menuTitleStyle = @{
        NSForegroundColorAttributeName: _editor.textColor,
        NSFontAttributeName: [NSFont boldSystemFontOfSize:17]
    };
    _menuButton.attributedTitle = [[NSAttributedString alloc] initWithString:_menuButton.title attributes:menuTitleStyle];
    _sessionActionsImage = verticalDotsImage(_editor.textColor);
    _disabledSessionActionsImage = verticalDotsImage(nativeColor(colors.secondary));
    _actions.image = _actions.enabled ? _sessionActionsImage : _disabledSessionActionsImage;
    _send.contentTintColor = nativeColor(colors.send_text);
    _send.bezelColor = nativeColor(colors.send);
    _inspectorTable.backgroundColor = nativeColor(colors.sidebar);
    [_canvas setNeedsDisplay:YES];
}

- (void)editPalette
{
    NSUserDefaults *prefs = NSUserDefaults.standardUserDefaults;
    NSString *key = [self paletteKeyForTheme:_theme];
    const codua_chat_palette colors = themePalette(_theme, [prefs arrayForKey:key]);
    NSMutableArray<NSColorWell *> *controls = [NSMutableArray array];
    for (NSUInteger i = 0; i < sizeof(paletteOffsets) / sizeof(paletteOffsets[0]); ++i) {
        const xui_color *color = (const xui_color *)((const char *)&colors + paletteOffsets[i]);
        NSColorWell *well = [[NSColorWell alloc] initWithFrame:NSMakeRect(0, 0, 84, 26)];
        well.color = nativeColor(*color);
        [controls addObject:well];
    }
    NSModalResponse response = codua_settings_form(@"自定义配色", nil,
        @[@"聊天背景", @"侧栏背景", @"输入框背景", @"边框", @"标题栏背景", @"主要文字",
            @"发送按钮", @"发送按钮文字", @"用户消息气泡", @"用户消息文字"], controls, @[@"保存", @"取消", @"恢复默认"]);
    if (response == NSAlertThirdButtonReturn) [prefs removeObjectForKey:key];
    else if (response == NSAlertFirstButtonReturn) {
        NSMutableArray *values = [NSMutableArray array];
        for (NSColorWell *control in controls) {
            NSColor *color = [control.color colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
            if (!color) return;
            unsigned red = (unsigned)lround(color.redComponent * 255);
            unsigned green = (unsigned)lround(color.greenComponent * 255);
            unsigned blue = (unsigned)lround(color.blueComponent * 255);
            [values addObject:@((red << 16) | (green << 8) | blue)];
        }
        [prefs setObject:values forKey:key];
    } else return;
    [self applyTheme];
}

- (void)chooseMenu:(NSMenuItem *)sender
{
    if (sender.tag <= CoduaInspectorLogs) [self showInspector:(CoduaInspector)sender.tag];
    else if (sender.tag == 20) [self editPalette];
    else {
        _theme = (codua_chat_theme)(sender.tag - 10);
        [NSUserDefaults.standardUserDefaults setInteger:_theme forKey:@"CoduaXuiTheme"];
        [self applyTheme];
    }
}

- (NSMenu *)settingsMenu
{
    NSMenu *menu = [NSMenu new];
    NSArray *titles = @[@"工作区文件", @"模型设置", @"工具与 MCP", @"API 请求记录"];
    for (NSUInteger i = 0; i < titles.count; ++i) {
        NSMenuItem *item = [menu addItemWithTitle:titles[i] action:@selector(chooseMenu:) keyEquivalent:@""];
        item.target = self;
        item.tag = CoduaInspectorWorkspace + (NSInteger)i;
    }
    NSMenuItem *appearance = [menu addItemWithTitle:@"外观设置" action:NULL keyEquivalent:@""];
    appearance.submenu = [[NSMenu alloc] initWithTitle:@"外观设置"];
    NSArray *themes = @[@"深色", @"浅色", @"经典"];
    for (NSUInteger i = 0; i < themes.count; ++i) {
        NSMenuItem *item = [appearance.submenu addItemWithTitle:themes[i] action:@selector(chooseMenu:) keyEquivalent:@""];
        item.target = self;
        item.tag = 10 + (NSInteger)i;
        item.state = i == (NSUInteger)_theme ? NSControlStateValueOn : NSControlStateValueOff;
    }
    NSMenuItem *palette = [appearance.submenu addItemWithTitle:@"自定义配色…" action:@selector(chooseMenu:) keyEquivalent:@""];
    palette.target = self;
    palette.tag = 20;
    return menu;
}

- (void)showMenu:(NSButton *)sender
{
    NSMenu *menu = [self settingsMenu];
    [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, NSHeight(sender.bounds)) inView:sender];
}

- (void)controlTextDidChange:(NSNotification *)note
{
    (void)note;
    [self refreshHistory];
}

- (void)textDidChange:(NSNotification *)note
{
    (void)note;
    xui_tree_clear_text_selection(_ui, _view.transcript);
    [self syncControls];
}

- (void)consumeStream:(BOOL)streaming
{
    codua_chat_state state = codua_chat_get_state(_session);
    if (!*state.pending_id) return;
    NSString *path = [_path stringByAppendingString:streaming ? @".stream" : @".preview"];
    NSData *data = [NSData dataWithContentsOfFile:path];
    if (!data.length || (streaming && [data isEqualToData:_lastStream])) return;
    codua_chat_packet packet = {0};
    codua_chat_packet_result decoded = codua_chat_decode_preview(data.bytes, data.length, state.pending_id, &packet);
    if (decoded != CODUA_CHAT_PACKET_OK) return;
    if (streaming == (packet.reply.kind == CODUA_CHAT_STREAM) &&
        codua_chat_accepts(_session, packet.reply.token, packet.reply.kind)) {
        if (streaming) {
            _lastStream = data;
        } else {
            NSFileManager *files = NSFileManager.defaultManager;
            if (![files removeItemAtPath:path error:NULL]) {
                codua_chat_packet_dispose(&packet);
                return;
            }
            [files removeItemAtPath:[_path stringByAppendingString:@".stream"] error:NULL];
            _lastStream = nil;
        }
        const char *editorUpdate;
        codua_chat_result result = codua_chat_receive(_session, &packet.reply, _editor.string.UTF8String,
            [self selectedProfile], &editorUpdate);
        if (editorUpdate) _editor.string = [NSString stringWithUTF8String:editorUpdate] ?: @"";
        if (packet.has_catalog && ![self replaceHistory:&packet.catalog]) result = CODUA_CHAT_FAILED;
        if (!streaming && packet.workspace) [self updateWorkspace:[NSString stringWithUTF8String:packet.workspace]];
        if (!streaming && ![self refreshHistory]) result = CODUA_CHAT_FAILED;
        if (!streaming && [@(packet.reply.status) isEqualToString:@"请为所选模型配置凭据。"] &&
            !_selfTest && _inspector != CoduaInspectorModels) [self showInspector:CoduaInspectorModels];
        if (_testChat && result == CODUA_CHAT_CHANGED) {
            if (streaming) {
                for (size_t i = 0; i < packet.reply.row_count; ++i) {
                    if (strstr(packet.reply.rows[i].label, "模拟流式片段")) _testSawStream = YES;
                }
            }
            if (packet.reply.kind == CODUA_CHAT_SENT && _testStopped &&
                strcmp(packet.reply.status, "已停止。") == 0 && _editor.string.length == 0) {
                _testFinished = YES;
                _framePresented = NO;
            } else if (!streaming && _testStopped && !_testFinished) {
                fprintf(stderr, "Unexpected final chat state: kind=%d status=%s editor_length=%lu\n",
                    packet.reply.kind, packet.reply.status, (unsigned long)_editor.string.length);
            }
        }
        [self reportResult:result];
    }
    codua_chat_packet_dispose(&packet);
}

- (void)stop
{
    _closing = YES;
    [_timer invalidate];
    _timer = nil;
    [_settings invalidate];
    [NSApp stop:nil];
    // A posted event wakes the application loop after a timer or delegate stops it.
    [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint
        modifierFlags:0 timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:NO];
}

- (void)windowWillClose:(NSNotification *)note
{
    (void)note;
    [self stop];
}

- (void)windowDidResize:(NSNotification *)note
{
    (void)note;
    [self layoutControls];
}

- (void)windowDidResignKey:(NSNotification *)note
{
    (void)note;
    xui_splitter_cancel(&_view.history_splitter);
    if (xui_cancel_pointer(_ui)) [_canvas setNeedsDisplay:YES];
}

- (void)testSettings
{
    if (_testRequestPending || _testSettingsPhase >= 15 || (_testSettingsPhase >= 6 && !_testFinished)) return;
    NSString *key = _testModelKey ?: @"";
    NSArray<NSString *> *request;
    switch (_testSettingsPhase) {
        case 0: request = @[@"models"]; break;
        case 1: request = @[@"model-add", @"", @"Mac 离线模型", @"http://127.0.0.1:1", @"first",
            @"openai", @"mac-offline-fixture", @"", @""]; break;
        case 2: request = @[@"model-read", key]; break;
        case 3: request = @[@"model-save", key, @"Mac 已保存", @"http://127.0.0.1:1", @"second",
            @"responses", @"", @"", key]; break;
        case 4: request = @[@"tools"]; break;
        case 5: request = @[@"mcp-read", @"fixture_project"]; break;
        case 6: request = @[@"logs"]; break;
        case 7: request = @[@"log-read", _testLogID]; break;
        case 8: request = @[@"log-request", _testLogID]; break;
        case 9: request = @[@"model-delete", key, @"", @"", @"", @"", @"", @"", @""]; break;
        case 10: request = @[@"mcp-save", @"", @"fixture_user", @"http", _testMCPURL, @"",
            @"{\"Authorization\":\"fixture-only\"}", @"1"]; break;
        case 11: request = @[@"mcp-read", @"fixture_user"]; break;
        case 12: request = @[@"tools"]; break;
        case 13: request = @[@"mcp-delete", @"fixture_user", @"", @"", @"", @"", @"", @"1"]; break;
        case 14: request = @[@"log-clear"]; break;
        default: return;
    }
    _testRequestPending = YES;
    __weak CoduaHost *weakSelf = self;
    [_settings request:request completion:^(NSArray<NSString *> *fields, NSString *error) {
        CoduaHost *host = weakSelf;
        if (!host) return;
        host->_testRequestPending = NO;
        BOOL valid = error == nil;
        if (valid) switch (host->_testSettingsPhase) {
            case 0:
                valid = fields.count == 6 && [fields[2] isEqualToString:fields[4]] && ![fields[3] isEqualToString:fields[5]];
                if (valid) [host applyModelCatalog:fields];
                break;
            case 1:
                valid = fields.count == 8 && [fields[1] isEqualToString:@"3"] && [fields[6] isEqualToString:@"Mac 离线模型"];
                if (valid) host->_testModelKey = fields[7];
                break;
            case 2:
                valid = fields.count == 11 && [fields[3] isEqualToString:@"first"] && [fields[10] isEqualToString:@"1"] &&
                    ![fields containsObject:@"mac-offline-fixture"];
                break;
            case 3:
                valid = fields.count == 8 && [fields[6] isEqualToString:@"Mac 已保存"];
                if (valid) {
                    [host applyModelCatalog:fields];
                    valid = [host.activeModelKey isEqualToString:host->_testModelKey] &&
                        [host->_models.selectedItem.title isEqualToString:@"Mac 已保存"];
                }
                break;
            case 4:
                valid = [fields containsObject:@"fixture_project"] && [fields containsObject:@"Read"];
                break;
            case 5:
                valid = fields.count == 7 && [fields[5] isEqualToString:@"project"];
                if (valid) host->_testMCPURL = fields[3];
                break;
            case 6:
                valid = fields.count >= 4;
                if (valid) host->_testLogID = fields[2];
                break;
            case 7:
                valid = fields.count == 4 && [fields[2] containsString:@"中文"];
                break;
            case 8:
                valid = fields.count == 2 && ![fields[1] containsString:@"fixture-authorization"];
                break;
            case 9:
                valid = fields.count == 6 && ![fields containsObject:host->_testModelKey];
                if (valid) [host applyModelCatalog:fields];
                break;
            case 10:
                valid = [fields containsObject:@"fixture_user"];
                break;
            case 11:
                valid = fields.count == 7 && [fields[5] isEqualToString:@"user"] &&
                    [fields[3] isEqualToString:host->_testMCPURL] && [fields[6] isEqualToString:@"1"] &&
                    ![fields containsObject:@"fixture-only"];
                break;
            case 12:
                if (fields.count >= 2 && [fields[1] isEqualToString:@"connecting"]) return;
                valid = [fields containsObject:@"fixture_user"] && [fields containsObject:@"mcp__fixture_project__inspect"];
                break;
            case 13:
                valid = ![fields containsObject:@"fixture_user"];
                break;
            case 14:
                valid = fields.count == 2;
                break;
        }
        if (!valid) {
            fprintf(stderr, "macOS xui settings integration failed at phase %lu %s (%s)\n",
                (unsigned long)host->_testSettingsPhase, request[0].UTF8String,
                error ? "request failed" : "unexpected response");
            host->_result = 1;
            [host stop];
            return;
        }
        ++host->_testSettingsPhase;
    }];
}

- (void)testHistoryActions:(codua_chat_state)state
{
    if (*state.pending_id) return;
    codua_chat_action action;
    NSString *value = @"";
    switch (_testHistoryPhase) {
        case 0: action = CODUA_CHAT_RENAME; value = @"重命名后的离线会话"; break;
        case 1: action = CODUA_CHAT_PIN; break;
        case 2:
        case 3: action = CODUA_CHAT_DELETE; break;
        default: return;
    }
    if (codua_chat_request(_session, action, value.UTF8String, [self selectedProfile]) == CODUA_CHAT_CHANGED) ++_testHistoryPhase;
}

- (void)poll:(NSTimer *)timer
{
    (void)timer;
    NSFileManager *files = NSFileManager.defaultManager;
    if (![files fileExistsAtPath:_path] || [files fileExistsAtPath:[_path stringByAppendingString:@".stop"]]) {
        [self stop];
        return;
    }
    [self consumeStream:YES];
    [self consumeStream:NO];
    if (_nextInspectorRefresh && NSProcessInfo.processInfo.systemUptime >= _nextInspectorRefresh) [self refreshInspector];
    if (!_selfTest) return;
    if (_framePresented && _testSession && !_testOpened) {
        _testOpened = YES;
        if (_testChat) {
            // The integration catalog has one workspace and one session.
            xui_rect bounds;
            if (xui_tree_expand_all(_ui, _view.history, true) &&
                xui_get_visible_bounds(_ui, _view.history, &bounds)) {
                const xui_point firstSession = {bounds.x + 88, bounds.y + 46};
                xui_pointer_down(_ui, firstSession);
                xui_pointer_up(_ui, firstSession);
            }
        } else {
            [self openSession:_testSession];
        }
        return;
    }
    codua_chat_state state = codua_chat_get_state(_session);
    BOOL opened = state.has_transcript && [_testSession isEqualToString:[NSString stringWithUTF8String:state.current_id]];
    if (_testChat && opened && !_testWorkspaceReady) {
        [self showInspector:CoduaInspectorWorkspace];
        for (NSArray<NSString *> *row in _inspectorRows) {
            if (![row[2] isEqualToString:@"测试 文件.txt"]) continue;
            [self insertFileURL:[NSURL fileURLWithPath:row[1]]];
            _testWorkspaceReady = [_editor.string isEqualToString:@"@\"测试 文件.txt\" "];
            _editor.string = @"";
            break;
        }
        [self showInspector:CoduaInspectorClosed];
    }
    if (_testChat && opened && _testWorkspaceReady && !_testModelPanelReady) {
        if (_inspector != CoduaInspectorModels) {
            NSMenu *menu = [self settingsMenu];
            NSInteger index = [menu indexOfItemWithTag:CoduaInspectorModels];
            if (index >= 0) [menu performActionForItemAtIndex:index];
        }
        if (_inspectorRows.count == 3 && [_inspectorRows.firstObject[0] isEqualToString:@"model"] &&
            !_inspectorScroll.hidden) {
            _testModelPanelReady = YES;
            [self showInspector:CoduaInspectorClosed];
        }
    }
    if (_testChat && opened && _testModelPanelReady) [self testSettings];
    if (_testChat && _framePresented && opened && _testSettingsPhase == 6 && !_testSent) {
        _testSent = YES;
        [_editor insertText:@"继续聊天测试" replacementRange:NSMakeRange(0, 0)];
        [_send performClick:nil];
    }
    if (_testChat && _testSawStream && !_testStopped && state.send == CODUA_CHAT_SEND_STOP) {
        _testStopped = YES;
        [_send performClick:nil];
    }
    if (_testChat && _testSettingsPhase == 15) [self testHistoryActions:state];
    BOOL managed = _testHistoryPhase == 4 && !strcmp(state.current_id, "new") && !*state.pending_id;
    if (_framePresented && (_testChat ? _testFinished && _testWorkspaceReady && managed : (!_testSession || opened))) {
        puts("XUI_PREVIEW_READY");
        [self stop];
    } else if (NSProcessInfo.processInfo.systemUptime >= _testDeadline) {
        fprintf(stderr, "macOS xui timed out: frame=%d opened=%d sent=%d finished=%d workspace=%d settings=%lu history=%lu\n",
            _framePresented, opened, _testSent, _testFinished, _testWorkspaceReady,
            (unsigned long)_testSettingsPhase, (unsigned long)_testHistoryPhase);
        _result = 1;
        [self stop];
    }
}

- (void)mtkView:(MTKView *)view drawableSizeWillChange:(CGSize)size
{
    (void)view;
    (void)size;
}

- (void)drawInMTKView:(MTKView *)view
{
    MTLRenderPassDescriptor *pass = view.currentRenderPassDescriptor;
    id<CAMetalDrawable> drawable = view.currentDrawable;
    if (!pass || !drawable) return;
    id<MTLCommandBuffer> commands = [_queue commandBuffer];
    id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
    const NSSize size = view.bounds.size;
    BOOL rendered = xui_metal_draw(_renderer, _ui, (__bridge void *)encoder, size.width, size.height,
        (uint32_t)drawable.texture.width, (uint32_t)drawable.texture.height);
    [encoder endEncoding];
    [commands presentDrawable:drawable];
    [commands commit];
    if (_selfTest) {
        [commands waitUntilCompleted];
        _framePresented = rendered && commands.status == MTLCommandBufferStatusCompleted;
    }
}

- (BOOL)showWithLayout:(NSString *)layoutPath
{
    if (!_settings) {
        fputs("Invalid macOS xui settings endpoint\n", stderr);
        return NO;
    }
    _ui = xui_create(codua_chat_colors(CODUA_THEME_DARK)->background);
    if (!_ui) return NO;
    NSData *layout = [NSData dataWithContentsOfFile:layoutPath];
    xui_layout_error error = {0};
    const xui_layout_events events = {NULL, route_layout_event, (__bridge void *)self};
    if (!layout || !codua_chat_build(&_view, _ui, &events, layout.bytes, layout.length, &error)) {
        fprintf(stderr, "Could not load chat.layout.json: %s\n", error.message);
        return NO;
    }
    codua_chat_transport transport = {(__bridge void *)self, write_request, write_cancel};
    _session = codua_chat_session_create(_ui, &_view, transport);
    if (!_session) return NO;
    NSData *data = [NSData dataWithContentsOfFile:_path];
    codua_chat_packet packet = {0};
    if (codua_chat_decode_catalog(data.bytes, data.length, &packet) != CODUA_CHAT_PACKET_OK) {
        fputs("Could not read the xui history catalog\n", stderr);
        return NO;
    }
    BOOL loaded = [self replaceHistory:&packet.catalog];
    for (size_t i = 0; _selfTest && i < packet.catalog.row_count; ++i) {
        if (!packet.catalog.rows[i].flags) continue;
        _testSession = [NSString stringWithUTF8String:packet.catalog.rows[i].id];
        break;
    }
    codua_chat_packet_dispose(&packet);
    if (!loaded) return NO;

    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    _renderer = xui_metal_create((__bridge void *)device);
    _queue = [device newCommandQueue];
    if (!_renderer || !_queue) {
        fputs("Could not initialize the Metal renderer\n", stderr);
        return NO;
    }
    xui_text_layout transcriptLayout = xui_metal_text_layout(_renderer);
    if (!xui_tree_set_text_layout(_ui, _view.transcript, &transcriptLayout)) return NO;
    NSString *wrap = [_path stringByAppendingString:@".wrap"];
    if (![@"user-bubbles\nmarkdown-blocks\n" writeToFile:wrap atomically:YES
        encoding:NSUTF8StringEncoding error:NULL]) return NO;

    NSRect frame = NSMakeRect(0, 0, 1050, 610);
    _window = [[NSWindow alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskTitled |
        NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    _window.title = @"Codua";
    _window.contentMinSize = NSMakeSize(800, 470);
    _window.delegate = self;
    _window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    _canvas = [[CoduaCanvas alloc] initWithFrame:frame device:device];
    _canvas.ui = _ui;
    _canvas.transcript = _view.transcript;
    _canvas.colorPixelFormat = MTLPixelFormatBGRA8Unorm;
    _canvas.paused = YES;
    _canvas.enableSetNeedsDisplay = YES;
    _canvas.delegate = self;
    _window.contentView = _canvas;
    __weak CoduaHost *weakSelf = self;
    _historySplitter = [[CoduaHistorySplitter alloc] initWithFrame:NSZeroRect];
    _historySplitter.splitter = &_view.history_splitter;
    _historySplitter.dragHistory = ^(xui_point point) {
        CoduaHost *host = weakSelf;
        if (host && codua_chat_drag_history(&host->_view, host->_ui, point)) [host layoutControls];
    };
    [_canvas addSubview:_historySplitter];

    _editor = [[CoduaEditor alloc] initWithFrame:NSZeroRect];
    _editor.richText = NO;
    _editor.allowsUndo = YES;
    _editor.automaticQuoteSubstitutionEnabled = NO;
    _editor.font = [NSFont systemFontOfSize:15];
    _editor.textContainerInset = NSMakeSize(5, 4);
    _editor.drawsBackground = NO;
    _editor.verticallyResizable = YES;
    _editor.autoresizingMask = NSViewWidthSizable;
    _editor.textContainer.widthTracksTextView = YES;
    _editor.delegate = self;
    _editor.send = ^{ [weakSelf send:nil]; };
    __weak CoduaCanvas *weakCanvas = _canvas;
    _editor.copyTranscript = ^BOOL { return [weakCanvas copyTranscript]; };
    _editor.hasTranscriptSelection = ^BOOL {
        CoduaCanvas *canvas = weakCanvas;
        return canvas && xui_tree_copy_text(canvas.ui, canvas.transcript, NULL, 0) > 1;
    };
    _editorScroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    _editorScroll.documentView = _editor;
    _editorScroll.hasVerticalScroller = YES;
    _editorScroll.drawsBackground = NO;
    [_canvas addSubview:_editorScroll];

    _models = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    for (size_t i = 0; i < codua_chat_history_profile_count(_history); ++i) {
        NSString *title = [NSString stringWithUTF8String:codua_chat_history_profile(_history, i)];
        // addItemWithTitle: drops duplicate names, but the protocol uses positional IDs.
        [_models.menu addItem:[[NSMenuItem alloc] initWithTitle:title action:NULL keyEquivalent:@""]];
    }
    if (_models.numberOfItems) [_models selectItemAtIndex:0];
    [_canvas addSubview:_models];

    _search = [[NSSearchField alloc] initWithFrame:NSZeroRect];
    _search.placeholderString = @"搜索会话";
    _search.sendsSearchStringImmediately = YES;
    _search.delegate = self;
    [_canvas addSubview:_search];
    _send = [NSButton buttonWithTitle:@"↑" target:self action:@selector(send:)];
    [_canvas addSubview:_send];
    _newChat = [NSButton buttonWithTitle:@"新对话" target:self action:@selector(newChat:)];
    [_canvas addSubview:_newChat];
    _menuButton = [NSButton buttonWithTitle:@"⋮" target:self action:@selector(showMenu:)];
    _menuButton.toolTip = @"菜单";
    [_menuButton setAccessibilityLabel:@"菜单"];
    _sidebarButton = [NSButton buttonWithTitle:@"☰" target:self action:@selector(toggleSidebar:)];
    _sidebarButton.toolTip = @"显示或隐藏历史侧栏";
    _collapseButton = [NSButton buttonWithTitle:@"折叠" target:self action:@selector(toggleHistory:)];
    _actions = [NSButton buttonWithTitle:@"" target:self action:@selector(showConversationActions:)];
    _actions.imagePosition = NSImageOnly;
    // AppKit's extra dimming made the disabled dots hard to see on light themes.
    ((NSButtonCell *)_actions.cell).imageDimsWhenDisabled = NO;
    _actions.toolTip = @"会话操作";
    [_actions setAccessibilityLabel:@"会话操作"];
    _attach = [NSButton buttonWithTitle:@"＋" target:self action:@selector(attachFile:)];
    _attach.toolTip = @"引用文件";
    for (NSButton *button in @[_menuButton, _sidebarButton, _collapseButton, _actions, _attach]) {
        [_canvas addSubview:button];
    }
    _inspectorTitle = [NSTextField labelWithString:@""];
    _inspectorTitle.font = [NSFont boldSystemFontOfSize:14];
    _inspectorDetail = [NSTextField labelWithString:@""];
    _inspectorDetail.lineBreakMode = NSLineBreakByTruncatingMiddle;
    _inspectorDetail.textColor = NSColor.secondaryLabelColor;
    _inspectorAction = [NSButton buttonWithTitle:@"刷新" target:self action:@selector(inspectorAction:)];
    _inspectorClose = [NSButton buttonWithTitle:@"×" target:self action:@selector(closeInspector:)];
    _inspectorClose.toolTip = @"关闭侧面板";
    _inspectorTable = [[CoduaInspectorTable alloc] initWithFrame:NSZeroRect];
    [_inspectorTable addTableColumn:[[NSTableColumn alloc] initWithIdentifier:@"details"]];
    _inspectorTable.headerView = nil;
    _inspectorTable.rowHeight = 26;
    _inspectorTable.columnAutoresizingStyle = NSTableViewUniformColumnAutoresizingStyle;
    _inspectorTable.delegate = self;
    _inspectorTable.dataSource = self;
    _inspectorTable.target = self;
    _inspectorTable.doubleAction = @selector(activateInspectorRow:);
    _inspectorScroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    _inspectorScroll.hasVerticalScroller = YES;
    _inspectorScroll.drawsBackground = NO;
    _inspectorScroll.documentView = _inspectorTable;
    for (NSView *control in @[_inspectorTitle, _inspectorDetail, _inspectorAction, _inspectorClose, _inspectorScroll]) {
        [_canvas addSubview:control];
    }
    for (NSButton *button in @[_collapseButton, _actions, _attach, _inspectorAction, _inspectorClose]) {
        button.bezelStyle = NSBezelStyleRegularSquare;
        button.font = [NSFont systemFontOfSize:12];
    }
    NSMutableArray<NSButton *> *starters = [NSMutableArray array];
    for (NSString *title in @[@"了解项目", @"实现功能", @"定位问题"]) {
        NSButton *button = [NSButton buttonWithTitle:title target:self action:@selector(insertStarter:)];
        button.tag = starters.count;
        [starters addObject:button];
        [_canvas addSubview:button];
    }
    _starters = [starters copy];

    [self updateWorkspace:NSFileManager.defaultManager.currentDirectoryPath];
    xui_set_text(_ui, _view.readiness, "");
    xui_set_text(_ui, _view.composer_hint, "⌘↩ 发送");
    NSInteger appearance = _selfTest ? CODUA_THEME_DARK :
        [NSUserDefaults.standardUserDefaults integerForKey:@"CoduaXuiTheme"];
    _theme = appearance >= 0 && appearance < CODUA_THEME_COUNT ? (codua_chat_theme)appearance : CODUA_THEME_DARK;
    [self applyTheme];
    if (![self refreshHistory]) return NO;
    [self syncControls];
    [_window center];
    [_window makeKeyAndOrderFront:nil];
    [_window makeFirstResponder:_editor];
    _testDeadline = NSProcessInfo.processInfo.systemUptime + 12;
    _timer = [NSTimer timerWithTimeInterval:0.05 target:self selector:@selector(poll:) userInfo:nil repeats:YES];
    [NSRunLoop.mainRunLoop addTimer:_timer forMode:NSRunLoopCommonModes];
    return YES;
}
@end

static bool write_request(void *context, const char *id, const char *action, unsigned profile, const char *text)
{
    return [(__bridge CoduaHost *)context writeRequest:id action:action profile:profile text:text];
}

static bool write_cancel(void *context)
{
    return [(__bridge CoduaHost *)context writeCancel];
}

static void install_main_menu(CoduaHost *host)
{
    NSMenu *menu = [NSMenu new];
    NSMenuItem *application = [menu addItemWithTitle:@"Codua" action:NULL keyEquivalent:@""];
    application.submenu = [[NSMenu alloc] initWithTitle:@"Codua"];
    NSMenuItem *settings = [application.submenu addItemWithTitle:@"模型设置…" action:@selector(modelSettings:) keyEquivalent:@","];
    settings.target = host;
    [application.submenu addItem:NSMenuItem.separatorItem];
    [application.submenu addItemWithTitle:@"退出 Codua" action:@selector(terminate:) keyEquivalent:@"q"];
    NSMenuItem *file = [menu addItemWithTitle:@"文件" action:NULL keyEquivalent:@""];
    file.submenu = [[NSMenu alloc] initWithTitle:@"文件"];
    [file.submenu addItemWithTitle:@"关闭窗口" action:@selector(performClose:) keyEquivalent:@"w"];
    NSMenuItem *edit = [menu addItemWithTitle:@"编辑" action:NULL keyEquivalent:@""];
    edit.submenu = [[NSMenu alloc] initWithTitle:@"编辑"];
    [edit.submenu addItemWithTitle:@"撤销" action:@selector(undo:) keyEquivalent:@"z"];
    [edit.submenu addItemWithTitle:@"重做" action:@selector(redo:) keyEquivalent:@"Z"];
    [edit.submenu addItem:NSMenuItem.separatorItem];
    [edit.submenu addItemWithTitle:@"剪切" action:@selector(cut:) keyEquivalent:@"x"];
    [edit.submenu addItemWithTitle:@"复制" action:@selector(copy:) keyEquivalent:@"c"];
    [edit.submenu addItemWithTitle:@"粘贴" action:@selector(paste:) keyEquivalent:@"v"];
    [edit.submenu addItemWithTitle:@"全选" action:@selector(selectAll:) keyEquivalent:@"a"];
    NSApp.mainMenu = menu;
}

int main(int argc, const char *argv[])
{
    @autoreleasepool {
        const bool chatTest = argc >= 3 && strcmp(argv[1], "--history-chat-self-test") == 0;
        const bool test = chatTest || (argc >= 3 && strcmp(argv[1], "--history-self-test") == 0);
        if (argc < 4 || (!test && strcmp(argv[1], "--history") != 0)) {
            fputs("Usage: xui_demo --history|--history-self-test <catalog> <settings-port>\n", stderr);
            return 2;
        }
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSString *directory = NSProcessInfo.processInfo.arguments.firstObject.stringByDeletingLastPathComponent;
        NSString *layout = [directory stringByAppendingPathComponent:@"chat.layout.json"];
        CoduaHost *host = [[CoduaHost alloc] initWithHistory:[NSString stringWithUTF8String:argv[2]]
            port:[NSString stringWithUTF8String:argv[3]]
            selfTest:test testChat:chatTest];
        install_main_menu(host);
        if (![host showWithLayout:layout]) return 1;
        if (!test) [NSApp activateIgnoringOtherApps:YES];
        [NSApp run];
        return host.result;
    }
}
