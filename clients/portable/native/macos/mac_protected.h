// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// Protected (end-to-end encrypted) Onyx rooms for Comic Chat on macOS.
// Drives comic_native::ProtectedBridge using native AppKit panels and a
// dedicated end-to-end encrypted conversation window.
#import <Cocoa/Cocoa.h>
#include "../protected_bridge.h"

#include <chrono>
#include <string>
#include <vector>

static inline void CCWipeString(std::string& text) {
    volatile char* p = text.data();
    for (size_t i = 0; i < text.size(); ++i) p[i] = 0;
    text.clear();
}

@interface CCProtectedConversationWindow : NSWindowController <NSWindowDelegate>
- (void)showForRoom:(NSString*)room;
- (void)appendSender:(NSString*)sender text:(NSString*)text time:(NSString*)iso historical:(BOOL)historical;
- (void)clearMessages:(BOOL)historicalOnly;
@end

@implementation CCProtectedConversationWindow {
    NSTextView* _liveView;
    NSTextView* _historyView;
    NSScrollView* _historyScroll;
    NSButton* _historyToggle;
    NSDateFormatter* _clock;
    NSISO8601DateFormatter* _isoPrecise;
    NSISO8601DateFormatter* _isoPlain;
}
- (instancetype)init {
    NSWindow* win = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 500, 440)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    win.title = @"Protected Conversation";
    win.releasedWhenClosed = NO;
    win.minSize = NSMakeSize(380, 260);
    if (!(self = [super initWithWindow:win])) return nil;
    _clock = [[NSDateFormatter alloc] init];
    _clock.dateFormat = @"HH:mm ";
    _isoPrecise = [[NSISO8601DateFormatter alloc] init];
    _isoPrecise.formatOptions = NSISO8601DateFormatWithInternetDateTime | NSISO8601DateFormatWithFractionalSeconds;
    _isoPlain = [[NSISO8601DateFormatter alloc] init];

    NSTextField* note = [NSTextField wrappingLabelWithString:
        @"Messages here are end-to-end encrypted. Type in the main window: what you say in this room is sealed for its verified members."];
    note.textColor = NSColor.secondaryLabelColor;
    note.font = [NSFont systemFontOfSize:12];

    _historyToggle = [NSButton checkboxWithTitle:@"Show recovered room history" target:self action:@selector(toggleHistory:)];
    _historyToggle.state = NSControlStateValueOff;
    _historyToggle.hidden = YES;

    auto makeScroll = [](NSTextView* __strong* out) {
        NSScrollView* scroll = [NSTextView scrollableTextView];
        scroll.hasVerticalScroller = YES;
        scroll.borderType = NSBezelBorder;
        NSTextView* tv = scroll.documentView;
        tv.editable = NO;
        tv.selectable = YES;
        tv.font = [NSFont systemFontOfSize:13];
        tv.textContainerInset = NSMakeSize(6, 6);
        *out = tv;
        return scroll;
    };

    _historyScroll = makeScroll(&_historyView);
    _historyScroll.hidden = YES;
    NSScrollView* liveScroll = makeScroll(&_liveView);

    NSStackView* stack = [NSStackView stackViewWithViews:@[note, _historyToggle, _historyScroll, liveScroll]];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 8;
    stack.edgeInsets = NSEdgeInsetsMake(12, 12, 12, 12);
    win.contentView = stack;
    for (NSView* v in @[note, _historyScroll, liveScroll])
        [v.widthAnchor constraintEqualToAnchor:stack.widthAnchor constant:-24].active = YES;
    [_historyScroll.heightAnchor constraintEqualToConstant:130].active = YES;
    [liveScroll setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationVertical];
    [win center];
    return self;
}
- (void)toggleHistory:(id)sender {
    _historyScroll.hidden = _historyToggle.state != NSControlStateValueOn;
}
- (void)showForRoom:(NSString*)room {
    self.window.title = room.length ? [NSString stringWithFormat:@"Protected Conversation · %@", room] : @"Protected Conversation";
    [self showWindow:nil];
}
- (NSString*)stampForIso:(NSString*)iso {
    if (!iso.length) return @"";
    NSDate* date = [_isoPrecise dateFromString:iso] ?: [_isoPlain dateFromString:iso];
    return date ? [_clock stringFromDate:date] : @"";
}
- (void)appendSender:(NSString*)sender text:(NSString*)text time:(NSString*)iso historical:(BOOL)historical {
    NSTextView* view = historical ? _historyView : _liveView;
    if (historical) _historyToggle.hidden = NO;
    NSMutableAttributedString* line = [[NSMutableAttributedString alloc] init];
    if (view.textStorage.length)
        [line appendAttributedString:[[NSAttributedString alloc] initWithString:@"\n"]];
    NSString* stamp = [self stampForIso:iso];
    NSDictionary* muted = @{NSFontAttributeName: [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightRegular],
                            NSForegroundColorAttributeName: NSColor.secondaryLabelColor};
    NSDictionary* who = @{NSFontAttributeName: [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold],
                          NSForegroundColorAttributeName: NSColor.labelColor};
    NSDictionary* body = @{NSFontAttributeName: [NSFont systemFontOfSize:13],
                           NSForegroundColorAttributeName: NSColor.labelColor};
    if (stamp.length) [line appendAttributedString:[[NSAttributedString alloc] initWithString:stamp attributes:muted]];
    [line appendAttributedString:[[NSAttributedString alloc] initWithString:[NSString stringWithFormat:@"%@: ", sender ?: @""] attributes:who]];
    [line appendAttributedString:[[NSAttributedString alloc] initWithString:text ?: @"" attributes:body]];
    [view.textStorage appendAttributedString:line];
    [view scrollRangeToVisible:NSMakeRange(view.textStorage.length, 0)];
}
- (void)clearMessages:(BOOL)historicalOnly {
    if (!historicalOnly) [_liveView.textStorage setAttributedString:[[NSAttributedString alloc] init]];
    [_historyView.textStorage setAttributedString:[[NSAttributedString alloc] init]];
    _historyToggle.state = NSControlStateValueOff;
    _historyToggle.hidden = YES;
    _historyScroll.hidden = YES;
}
@end

@interface CCProtectedFormPanel : NSWindowController <NSWindowDelegate, NSTextFieldDelegate>
@property(nonatomic, copy) void (^onDismiss)(comic_native::ProtectedBridge::Form form);
- (instancetype)initWithBridge:(comic_native::ProtectedBridge*)bridge
                          form:(comic_native::ProtectedBridge::Form)form
                         title:(NSString*)title;
- (void)presentOver:(NSWindow*)parent;
- (void)refresh;
@end

@implementation CCProtectedFormPanel {
    comic_native::ProtectedBridge* _bridge;
    comic_native::ProtectedBridge::Form _form;
    NSStackView* _stack;
    NSMutableDictionary<NSString*, NSView*>* _controls;
    NSMutableDictionary<NSString*, NSString*>* _seen;
    NSMutableArray<NSString*>* _layoutKeys;
    NSTimer* _poll;
    BOOL _updating;
}
- (instancetype)initWithBridge:(comic_native::ProtectedBridge*)bridge
                          form:(comic_native::ProtectedBridge::Form)form
                         title:(NSString*)title {
    NSPanel* panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 520, 380)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    panel.title = title;
    panel.releasedWhenClosed = NO;
    panel.hidesOnDeactivate = NO;
    panel.minSize = NSMakeSize(420, 220);
    if (!(self = [super initWithWindow:panel])) return nil;
    _bridge = bridge;
    _form = form;
    _controls = [NSMutableDictionary dictionary];
    _seen = [NSMutableDictionary dictionary];
    _layoutKeys = [NSMutableArray array];
    panel.delegate = self;

    _stack = [[NSStackView alloc] init];
    _stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    _stack.alignment = NSLayoutAttributeLeading;
    _stack.spacing = 8;
    _stack.edgeInsets = NSEdgeInsetsMake(16, 18, 16, 18);

    NSScrollView* scroll = [[NSScrollView alloc] init];
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSNoBorder;
    scroll.drawsBackground = NO;
    scroll.documentView = _stack;
    panel.contentView = scroll;
    _stack.translatesAutoresizingMaskIntoConstraints = NO;
    [NSLayoutConstraint activateConstraints:@[
        [_stack.leadingAnchor constraintEqualToAnchor:scroll.contentView.leadingAnchor],
        [_stack.trailingAnchor constraintEqualToAnchor:scroll.contentView.trailingAnchor],
        [_stack.topAnchor constraintEqualToAnchor:scroll.contentView.topAnchor]]];
    [panel center];
    [self refresh];
    return self;
}
- (void)presentOver:(NSWindow*)parent {
    [self refresh];
    [self showWindow:parent];
    if (!_poll) {
        __weak CCProtectedFormPanel* weak = self;
        _poll = [NSTimer scheduledTimerWithTimeInterval:0.15 repeats:YES block:^(NSTimer*) { [weak refresh]; }];
    }
}
- (void)windowWillClose:(NSNotification*)note {
    [_poll invalidate];
    _poll = nil;
    if (_bridge) _bridge->dismissed(_form);
    if (self.onDismiss) self.onDismiss(_form);
}
- (void)rebuild:(const std::vector<comic_native::ProtectedBridge::Field>&)fields {
    for (NSView* v in [_stack.arrangedSubviews copy]) {
        [_stack removeArrangedSubview:v];
        [v removeFromSuperview];
    }
    [_controls removeAllObjects];
    [_seen removeAllObjects];
    [_layoutKeys removeAllObjects];
    using Kind = comic_native::ProtectedBridge::Kind;
    for (const auto& f : fields) {
        NSString* key = [NSString stringWithUTF8String:f.key.c_str()] ?: @"";
        [_layoutKeys addObject:key];
        NSString* labelText = [NSString stringWithUTF8String:f.label.c_str()] ?: @"";
        NSString* valueText = [NSString stringWithUTF8String:f.text.c_str()] ?: @"";
        NSView* control = nil;
        if (f.kind == Kind::note) {
            NSTextField* note = [NSTextField wrappingLabelWithString:valueText];
            note.font = [NSFont systemFontOfSize:12];
            note.textColor = NSColor.secondaryLabelColor;
            control = note;
            [_stack addArrangedSubview:note];
            [note.widthAnchor constraintEqualToAnchor:_stack.widthAnchor constant:-36].active = YES;
        } else if (f.kind == Kind::button) {
            NSButton* btn = [NSButton buttonWithTitle:valueText target:self action:@selector(buttonPressed:)];
            btn.identifier = key;
            btn.enabled = f.enabled;
            control = btn;
            [_stack addArrangedSubview:btn];
        } else if (f.kind == Kind::choice) {
            NSPopUpButton* pop = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
            pop.identifier = key;
            pop.target = self;
            pop.action = @selector(choiceChanged:);
            for (const auto& c : f.choices)
                [pop addItemWithTitle:[NSString stringWithUTF8String:c.c_str()] ?: @""];
            if (f.current >= 0 && f.current < pop.numberOfItems) [pop selectItemAtIndex:f.current];
            pop.enabled = f.enabled;
            control = pop;
            [self addLabeled:labelText view:pop];
        } else {
            NSTextField* field = f.kind == Kind::secret ? [[NSSecureTextField alloc] init] : [NSTextField textFieldWithString:valueText];
            field.identifier = key;
            field.delegate = self;
            field.enabled = f.enabled;
            control = field;
            [self addLabeled:labelText view:field];
            if (f.kind != Kind::secret) _seen[key] = valueText;
        }
        if (control) _controls[key] = control;
    }
}
- (void)addLabeled:(NSString*)label view:(NSView*)view {
    if (!label.length) {
        [_stack addArrangedSubview:view];
        [view.widthAnchor constraintEqualToAnchor:_stack.widthAnchor constant:-36].active = YES;
        return;
    }
    NSTextField* l = [NSTextField labelWithString:label];
    l.alignment = NSTextAlignmentRight;
    [l.widthAnchor constraintEqualToConstant:140].active = YES;
    NSStackView* row = [NSStackView stackViewWithViews:@[l, view]];
    row.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    row.alignment = NSLayoutAttributeCenterY;
    row.spacing = 8;
    [_stack addArrangedSubview:row];
    [row.widthAnchor constraintEqualToAnchor:_stack.widthAnchor constant:-36].active = YES;
    [view setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
}
- (void)refresh {
    if (!_bridge || _updating) return;
    _updating = YES;
    const auto fields = _bridge->fields(_form);
    bool sameShape = fields.size() == _layoutKeys.count;
    for (size_t i = 0; sameShape && i < fields.size(); ++i)
        sameShape = std::string(_layoutKeys[i].UTF8String ?: "") == fields[i].key;
    if (!sameShape) {
        [self rebuild:fields];
        _updating = NO;
        return;
    }
    using Kind = comic_native::ProtectedBridge::Kind;
    for (const auto& f : fields) {
        NSString* key = [NSString stringWithUTF8String:f.key.c_str()] ?: @"";
        NSView* view = _controls[key];
        NSString* text = [NSString stringWithUTF8String:f.text.c_str()] ?: @"";
        if (f.kind == Kind::note && [view isKindOfClass:NSTextField.class]) {
            ((NSTextField*)view).stringValue = text;
        } else if (f.kind == Kind::button && [view isKindOfClass:NSButton.class]) {
            NSButton* btn = (NSButton*)view;
            if (![btn.title isEqualToString:text]) btn.title = text;
            btn.enabled = f.enabled;
        } else if (f.kind == Kind::choice && [view isKindOfClass:NSPopUpButton.class]) {
            NSPopUpButton* pop = (NSPopUpButton*)view;
            bool match = pop.numberOfItems == NSInteger(f.choices.size());
            for (NSInteger i = 0; match && i < pop.numberOfItems; ++i)
                match = std::string([pop itemTitleAtIndex:i].UTF8String ?: "") == f.choices[size_t(i)];
            if (!match) {
                [pop removeAllItems];
                for (const auto& c : f.choices)
                    [pop addItemWithTitle:[NSString stringWithUTF8String:c.c_str()] ?: @""];
            }
            if (f.current >= 0 && f.current < pop.numberOfItems && pop.indexOfSelectedItem != f.current)
                [pop selectItemAtIndex:f.current];
            pop.enabled = f.enabled;
        } else if ((f.kind == Kind::text || f.kind == Kind::secret) && [view isKindOfClass:NSTextField.class]) {
            NSTextField* field = (NSTextField*)view;
            field.enabled = f.enabled;
            const bool focused = field.currentEditor != nil;
            if (f.kind == Kind::text && !focused) {
                NSString* last = _seen[key] ?: @"";
                if (![last isEqualToString:text] && ![field.stringValue isEqualToString:text]) {
                    field.stringValue = text;
                    _seen[key] = text;
                }
            } else if (f.kind == Kind::secret && f.empty && !focused && field.stringValue.length) {
                field.stringValue = @"";
            }
        }
    }
    _updating = NO;
}
- (void)buttonPressed:(NSButton*)sender {
    if (!_bridge) return;
    const std::string key(sender.identifier.UTF8String ?: "");
    if (_form == comic_native::ProtectedBridge::Form::room && key == comic_native::ProtectedBridge::browseKey) {
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = NO;
        panel.directoryURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:_bridge->backupDirectory().c_str()]];
        [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
            if (response != NSModalResponseOK || !panel.URL.path) return;
            std::string path(panel.URL.path.UTF8String);
            self->_bridge->setText(comic_native::ProtectedBridge::Form::room,
                                   comic_native::ProtectedBridge::backupFileKey, path);
            [self refresh];
        }];
        return;
    }
    _bridge->press(_form, key);
    [self refresh];
}
- (void)choiceChanged:(NSPopUpButton*)sender {
    if (!_bridge || _updating) return;
    const std::string key(sender.identifier.UTF8String ?: "");
    _bridge->choose(_form, key, int(sender.indexOfSelectedItem));
    [self refresh];
}
- (void)controlTextDidChange:(NSNotification*)note {
    if (!_bridge || _updating) return;
    NSTextField* field = note.object;
    if (![field isKindOfClass:NSTextField.class]) return;
    const std::string key(field.identifier.UTF8String ?: "");
    std::string text(field.stringValue.UTF8String ?: "");
    const bool secret = [field isKindOfClass:NSSecureTextField.class];
    if (!secret) _seen[field.identifier] = [field.stringValue copy];
    _bridge->setText(_form, key, text);
    if (secret) CCWipeString(text);
}
@end
