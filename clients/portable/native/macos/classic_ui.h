// SPDX-License-Identifier: MIT
#pragma once
// The main window's views, laid out and coloured as in the Windows client
// (clients/windows: spltchat.cpp, chatbars.cpp, tabbar.cpp, uitheme.h).
// Sizes are the Windows client's 96-DPI pixels, used here as points.
#import <Cocoa/Cocoa.h>
#include "../text_themes.h"

// ---------------------------------------------------------------- palette
static NSColor* CCRGB(int r, int g, int b) {
    return [NSColor colorWithSRGBRed:r / 255.0 green:g / 255.0 blue:b / 255.0 alpha:1];
}
// A colour with the Windows client's light and dark values.
[[maybe_unused]] static NSColor* CCPair(NSColor* light, NSColor* dark) {
    return [NSColor colorWithName:nil dynamicProvider:^NSColor*(NSAppearance* appearance) {
        NSString* best = [appearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]];
        return [best isEqualToString:NSAppearanceNameDarkAqua] ? dark : light;
    }];
}
// The whole window takes its colours from the theme, so no pane differs.
static const comic_native::TextTheme* gCCChrome = &comic_native::kTextThemes[0];
static NSColor* CCChrome(unsigned comic_native::TextTheme::*part) {
    return [NSColor colorWithName:nil dynamicProvider:^NSColor*(NSAppearance*) {
        const unsigned c = gCCChrome->*part;
        return CCRGB(int(c >> 16), int((c >> 8) & 255), int(c & 255));
    }];
}
static NSColor* CCWindowColor() { return CCChrome(&comic_native::TextTheme::background); }
static NSColor* CCFaceColor() { return CCChrome(&comic_native::TextTheme::panel); }
static NSColor* CCTextColor() { return CCChrome(&comic_native::TextTheme::text); }
static NSColor* CCShadowColor() { return CCChrome(&comic_native::TextTheme::line); }
static NSColor* CCOutlineColor() { return CCChrome(&comic_native::TextTheme::line); }
static NSColor* CCHighlight() { return CCChrome(&comic_native::TextTheme::accent); }
// Mix(a, b, percent), as the Windows client mixes its button states.
static NSColor* CCMix(NSColor* a, NSColor* b, int percent) {
    NSColor* x = [a colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    NSColor* y = [b colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    return [x blendedColorWithFraction:percent / 100.0 ofColor:y] ?: a;
}

// In text mode the window is a plain IRC client, flat and in the text theme.
@protocol CCPlainWindow
- (const comic_native::TextTheme*)plain;  // nullptr in comic mode
@end
static const comic_native::TextTheme* CCPlainOf(NSView* view) {
    for (; view; view = view.superview)
        if ([view conformsToProtocol:@protocol(CCPlainWindow)]) return [(id<CCPlainWindow>)view plain];
    return nullptr;
}
static NSColor* CCThemeColor(unsigned c) { return CCRGB(int(c >> 16), int((c >> 8) & 255), int(c & 255)); }

// ---------------------------------------------------------------- plain panel
@interface CCPanelView : NSView
@property(nonatomic, strong) NSColor* fill;
@property(nonatomic) BOOL topLine, bottomLine, outline;
@end
@implementation CCPanelView
- (BOOL)isFlipped { return YES; }
- (void)drawRect:(NSRect)dirty {
    const NSRect b = self.bounds;
    [(self.fill ?: CCFaceColor()) setFill];
    NSRectFill(b);
    [CCShadowColor() setFill];
    if (self.topLine) NSRectFill(NSMakeRect(0, 0, b.size.width, 1));
    if (self.bottomLine) NSRectFill(NSMakeRect(0, b.size.height - 1, b.size.width, 1));
}
@end

// A pane with the Windows client's rounded 1 px frame around its content.
@interface CCFrameView : NSView
@property(nonatomic, strong) NSView* content;
@property(nonatomic) BOOL side;  // the member list: the theme's panel colour
- (instancetype)initWithContent:(NSView*)content;
@end
@implementation CCFrameView
- (instancetype)initWithContent:(NSView*)content {
    if (!(self = [super initWithFrame:NSZeroRect])) return nil;
    self.content = content;
    self.wantsLayer = YES;
    [self addSubview:content];
    return self;
}
- (BOOL)isFlipped { return YES; }
- (void)layout {
    [super layout];
    self.content.frame = CCPlainOf(self) ? self.bounds : NSInsetRect(self.bounds, 2, 2);
}
- (void)drawRect:(NSRect)dirty {
    if (const auto* t = CCPlainOf(self)) {
        [CCThemeColor(self.side ? t->panel : t->background) setFill];
        NSRectFill(self.bounds);
        return;
    }
    NSBezierPath* path = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 0.5, 0.5) xRadius:4 yRadius:4];
    [CCWindowColor() setFill];
    [path fill];
    [CCOutlineColor() setStroke];
    [path stroke];
}
@end

// ---------------------------------------------------------------- flat button
// Toolbar, say bar and format buttons: invisible at rest, tinted on hover,
// stronger while checked or pressed.
@interface CCFlatButton : NSButton
@property(nonatomic) BOOL checked;
@property(nonatomic, strong) NSColor* paper;
@property(nonatomic) BOOL primary;  // filled with the accent, picture and title
@property(nonatomic, copy) NSString* statusHint;
@property(nonatomic, copy) void (^onHover)(NSString* hint);
@end
@implementation CCFlatButton {
    BOOL _hover;
    NSTrackingArea* _area;
}
- (instancetype)initWithFrame:(NSRect)frame {
    if (!(self = [super initWithFrame:frame])) return nil;
    self.bordered = NO;
    self.buttonType = NSButtonTypeMomentaryChange;
    self.imagePosition = NSImageOnly;
    self.refusesFirstResponder = YES;
    return self;
}
- (void)setChecked:(BOOL)checked { _checked = checked; self.needsDisplay = YES; }
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_area) [self removeTrackingArea:_area];
    _area = [[NSTrackingArea alloc] initWithRect:NSZeroRect
        options:NSTrackingMouseEnteredAndExited | NSTrackingActiveInActiveApp | NSTrackingInVisibleRect owner:self userInfo:nil];
    [self addTrackingArea:_area];
}
- (void)mouseEntered:(NSEvent*)event {
    _hover = YES;
    self.needsDisplay = YES;
    if (self.onHover) self.onHover(self.statusHint ?: self.toolTip);
}
- (void)mouseExited:(NSEvent*)event {
    _hover = NO;
    self.needsDisplay = YES;
    if (self.onHover) self.onHover(nil);
}
- (void)drawRect:(NSRect)dirty {
    NSColor* paper = self.paper ?: CCFaceColor();
    const BOOL on = self.checked || self.highlighted;
    const BOOL hover = _hover && self.enabled;
    if (self.primary) {
        NSBezierPath* fill = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 0.5, 0.5) xRadius:7 yRadius:7];
        [CCMix(CCHighlight(), NSColor.blackColor, on ? 18 : hover ? 8 : 0) setFill];
        [fill fill];
        NSDictionary* ink = @{NSFontAttributeName: [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold],
                              NSForegroundColorAttributeName: CCWindowColor()};
        const NSSize words = [self.title sizeWithAttributes:ink], art = self.image.size;
        CGFloat x = std::round((NSWidth(self.bounds) - art.width - 5 - words.width) / 2);
        [self.image drawInRect:NSMakeRect(x, std::round((NSHeight(self.bounds) - art.height) / 2), art.width, art.height)
                      fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
        [self.title drawAtPoint:NSMakePoint(x + art.width + 5, std::round((NSHeight(self.bounds) - words.height) / 2))
                 withAttributes:ink];
        return;
    }
    if (on || hover) {
        NSBezierPath* path = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 1.5, 1.5) xRadius:3 yRadius:3];
        [CCMix(paper, CCHighlight(), on ? 26 : 14) setFill];
        [path fill];
        [(on && hover ? CCHighlight() : CCMix(paper, CCHighlight(), on ? 55 : 32)) setStroke];
        [path stroke];
    }
    // A title-only button still carries a placeholder image.
    if (self.image && self.imagePosition != NSNoImage) {
        const NSSize size = self.image.size;
        [self.image drawInRect:NSMakeRect(std::round((NSWidth(self.bounds) - size.width) / 2),
                                          std::round((NSHeight(self.bounds) - size.height) / 2), size.width, size.height)
                      fromRect:NSZeroRect operation:NSCompositingOperationSourceOver
                      fraction:self.enabled ? 1 : 0.35 respectFlipped:YES hints:nil];
    } else {
        const NSSize size = self.attributedTitle.size;
        [self.attributedTitle drawAtPoint:NSMakePoint((NSWidth(self.bounds) - size.width) / 2,
                                                      (NSHeight(self.bounds) - size.height) / 2)];
    }
}
@end

// ---------------------------------------------------------------- tab bar
// 29 points: the status tab first, then a tab per room, with an accent
// underline on the one in front.
@interface CCTab : CCFlatButton
@property(nonatomic) BOOL front;
@end
@implementation CCTab
- (void)drawRect:(NSRect)dirty {
    NSColor* text = self.front ? CCTextColor() : CCMix(CCTextColor(), CCFaceColor(), 30);
    NSDictionary* attributes = @{NSFontAttributeName: [NSFont systemFontOfSize:12], NSForegroundColorAttributeName: text};
    const NSSize size = [self.title sizeWithAttributes:attributes];
    const CGFloat width = 16 + 4 + size.width;
    CGFloat x = std::max<CGFloat>(4, (NSWidth(self.bounds) - width) / 2);
    [self.image drawInRect:NSMakeRect(x, (NSHeight(self.bounds) - 16) / 2, 16, 16) fromRect:NSZeroRect
                 operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
    [self.title drawAtPoint:NSMakePoint(x + 20, (NSHeight(self.bounds) - size.height) / 2) withAttributes:attributes];
    if (self.front) {
        [CCHighlight() setFill];
        NSRectFill(NSMakeRect(4, NSHeight(self.bounds) - 3, NSWidth(self.bounds) - 8, 2));
    }
}
@end

// ---------------------------------------------------------------- member list
// Icon mode: a grid of 40-point portraits with the nickname below.
// List mode: one row each, 16-point portrait and nickname.
@interface CCMemberCell : CCFlatButton
@property(nonatomic) BOOL listMode;
@property(nonatomic) BOOL away;
@property(nonatomic, strong) NSImage* mark;  // status or rank
@property(nonatomic) BOOL ordinary;          // nothing to mark in portrait view
@property(nonatomic, copy) void (^opened)(NSInteger index);
@property(nonatomic, copy) NSMenu* (^menuFor)(NSInteger index);
@end
@implementation CCMemberCell
- (void)drawRect:(NSRect)dirty {
    const NSRect b = self.bounds;
    if (self.checked) {
        [CCMix(CCWindowColor(), CCHighlight(), 30) setFill];
        [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(b, 1, 1) xRadius:3 yRadius:3] fill];
    }
    NSMutableParagraphStyle* style = [[NSMutableParagraphStyle alloc] init];
    style.lineBreakMode = NSLineBreakByTruncatingTail;
    style.alignment = self.listMode ? NSTextAlignmentLeft : NSTextAlignmentCenter;
    const comic_native::TextTheme* plain = CCPlainOf(self);
    NSDictionary* attributes = @{NSFontAttributeName: [NSFont systemFontOfSize:13],
        NSForegroundColorAttributeName: plain ? CCThemeColor(plain->text) : CCTextColor(), NSParagraphStyleAttributeName: style};
    // The list is names only; the portraits belong to icon mode.
    if (!self.listMode)
        [self.image drawInRect:NSMakeRect((NSWidth(b) - 40) / 2, 3, 40, 40) fromRect:NSZeroRect
                     operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
    // The status symbol has its own colour; someone away is greyed.
    NSMutableAttributedString* name = [[NSMutableAttributedString alloc] initWithString:self.title attributes:attributes];
    // In text mode a name has the colour it has in the conversation.
    if (plain && !plain->classic && !self.away) {
        NSString* nick = self.title;
        while (nick.length && [@"~&@%+" rangeOfString:[nick substringToIndex:1]].location != NSNotFound) nick = [nick substringFromIndex:1];
        [name addAttribute:NSForegroundColorAttributeName value:CCThemeColor(comic_native::nickColour(*plain, nick.UTF8String))
                     range:NSMakeRange(0, name.length)];
    }
    if (self.away)
        [name addAttribute:NSForegroundColorAttributeName value:plain ? CCThemeColor(plain->muted) : NSColor.tertiaryLabelColor
                     range:NSMakeRange(0, name.length)];
    if (name.length) {
        const unichar symbol = [self.title characterAtIndex:0];
        NSColor* colour = symbol == '+' ? NSColor.systemBlueColor : symbol == '%' ? NSColor.systemTealColor
            : symbol == '@' ? NSColor.systemGreenColor : symbol == '&' ? NSColor.systemOrangeColor
            : symbol == '~' || symbol == '*' || symbol == '!' || symbol == '.' ? NSColor.systemRedColor : nil;
        if (colour) [name addAttributes:@{NSForegroundColorAttributeName: colour,
                                          NSFontAttributeName: [NSFont boldSystemFontOfSize:13]} range:NSMakeRange(0, 1)];
    }
    const CGFloat left = plain ? 10 : 6;
    [name drawInRect:self.listMode ? NSMakeRect(left + 20, (NSHeight(b) - 17) / 2, NSWidth(b) - left - 20, 17)
                                   : NSMakeRect(2, 45, NSWidth(b) - 4, 17)];
    // The status icon: before the name, or a badge on the portrait.
    if (self.listMode || !self.ordinary)
        [self.mark drawInRect:self.listMode ? NSMakeRect(left, (NSHeight(b) - 16) / 2, 16, 16) : NSMakeRect(3, 3, 16, 16)
                     fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
}
// Selecting happens on the press, so the right button selects too.
- (void)mouseDown:(NSEvent*)event {
    if (event.clickCount == 2 && self.opened) { self.opened(self.tag); return; }
    [NSApp sendAction:self.action to:self.target from:self];
}
- (NSMenu*)menuForEvent:(NSEvent*)event {
    [NSApp sendAction:self.action to:self.target from:self];
    return self.menuFor ? self.menuFor(self.tag) : self.superview.menu;
}
@end

@interface CCMemberGrid : NSView
@property(nonatomic) BOOL listMode;
@property(nonatomic, readonly) NSInteger selectedIndex;
@property(nonatomic, copy) void (^opened)(NSInteger index);  // double-click
@property(nonatomic, copy) void (^onSelect)(NSInteger index);  // single-click
@property(nonatomic, copy) NSMenu* (^menuFor)(NSInteger index);  // right-click
- (void)showNames:(NSArray<NSString*>*)names pictures:(NSArray<NSImage*>*)pictures marks:(NSArray<NSImage*>*)marks
            plain:(NSIndexSet*)plain away:(NSIndexSet*)away;
- (void)arrange;
@end
@implementation CCMemberGrid {
    NSString* _selected;
}
- (instancetype)initWithFrame:(NSRect)frame {
    if (!(self = [super initWithFrame:frame])) return nil;
    _selectedIndex = -1;
    return self;
}
- (BOOL)isFlipped { return YES; }
// Re-flow whenever the scroll view gives us a different width.
- (void)viewDidMoveToSuperview {
    [super viewDidMoveToSuperview];
    [NSNotificationCenter.defaultCenter removeObserver:self name:NSViewFrameDidChangeNotification object:nil];
    if (!self.superview) return;
    self.superview.postsFrameChangedNotifications = YES;
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(arrange)
        name:NSViewFrameDidChangeNotification object:self.superview];
}
- (void)setListMode:(BOOL)listMode {
    _listMode = listMode;
    for (CCMemberCell* cell in self.subviews) cell.listMode = listMode;
    [self arrange];
}
- (void)showNames:(NSArray<NSString*>*)names pictures:(NSArray<NSImage*>*)pictures marks:(NSArray<NSImage*>*)marks
            plain:(NSIndexSet*)plain away:(NSIndexSet*)away {
    for (NSView* old in [self.subviews copy]) [old removeFromSuperview];
    _selectedIndex = -1;
    for (NSUInteger i = 0; i < names.count; ++i) {
        CCMemberCell* cell = [[CCMemberCell alloc] initWithFrame:NSZeroRect];
        cell.title = names[i];
        cell.image = pictures[i];
        cell.toolTip = names[i];
        cell.listMode = self.listMode;
        cell.away = [away containsIndex:i];
        cell.mark = marks[i];
        cell.ordinary = [plain containsIndex:i];
        cell.opened = self.opened;
        cell.menuFor = self.menuFor;
        cell.tag = NSInteger(i);
        cell.target = self;
        cell.action = @selector(pick:);
        if ([names[i] isEqualToString:_selected]) { cell.checked = YES; _selectedIndex = NSInteger(i); }
        [self addSubview:cell];
    }
    [self arrange];
}
- (void)pick:(CCMemberCell*)sender {
    _selected = sender.title;
    _selectedIndex = sender.tag;
    for (CCMemberCell* cell in self.subviews) cell.checked = cell == sender;
    if (self.onSelect) self.onSelect(_selectedIndex);
}
- (void)arrange {
    const CGFloat width = NSWidth(self.enclosingScrollView ? self.enclosingScrollView.contentView.bounds : self.bounds);
    const CGFloat cellWidth = self.listMode ? width : 76, cellHeight = self.listMode ? 20 : 64;
    const NSUInteger columns = self.listMode ? 1 : std::max<NSUInteger>(1, NSUInteger(width / cellWidth));
    for (NSUInteger i = 0; i < self.subviews.count; ++i)
        self.subviews[i].frame = NSMakeRect((i % columns) * cellWidth, (i / columns) * cellHeight, cellWidth, cellHeight);
    const NSUInteger rows = (self.subviews.count + columns - 1) / columns;
    const CGFloat visible = NSHeight(self.enclosingScrollView.contentView.bounds);
    [super setFrameSize:NSMakeSize(width, std::max(visible, rows * cellHeight))];
    self.needsDisplay = YES;
}
@end

// ---------------------------------------------------------------- body camera
// Your character above; the emotion wheel in a square band at the bottom, at
// most 184 points, hidden when the pane is narrower than 93.
@interface CCBodyCam : NSView
@property(nonatomic, strong) NSImageView* character;
@property(nonatomic, strong) NSView* wheel;
@property(nonatomic, copy) void (^resized)(void);
@end
@implementation CCBodyCam {
    NSSize _last;
}
- (BOOL)isFlipped { return YES; }
- (void)layout {
    [super layout];
    const NSSize size = self.bounds.size;
    const CGFloat side = size.width < 93 ? 0 : std::min<CGFloat>(std::min<CGFloat>(size.width, 184), size.height * 0.7);
    self.wheel.hidden = side == 0;
    self.wheel.frame = NSMakeRect(0, size.height - side, size.width, side);
    self.character.frame = NSMakeRect(0, 0, size.width, std::max<CGFloat>(0, size.height - side));
    self.wheel.needsDisplay = YES;
    if (!NSEqualSizes(size, _last)) {
        _last = size;
        if (self.resized) self.resized();
    }
}
- (void)drawRect:(NSRect)dirty {
    [CCWindowColor() setFill];
    NSRectFill(self.bounds);
}
@end

// ---------------------------------------------------------------- topic strip
// The room's topic above the conversation; gone while there is none.
@interface CCTopicPane : NSView
@property(nonatomic, strong) NSTextField* label;
@property(nonatomic, strong) NSArray<NSView*>* contents;
@property(nonatomic, copy) NSString* topic;
@property(nonatomic, copy) NSString* setBy;  // "Set by who on when"; set before topic
@end
@implementation CCTopicPane {
    NSTextField* _by;
}
- (BOOL)isFlipped { return YES; }
- (instancetype)initWithFrame:(NSRect)frame {
    if (!(self = [super initWithFrame:frame])) return nil;
    self.label = [NSTextField labelWithString:@""];
    _by = [NSTextField labelWithString:@""];
    for (NSTextField* field in @[self.label, _by]) {
        field.lineBreakMode = NSLineBreakByTruncatingTail;
        field.maximumNumberOfLines = 1;
        field.selectable = YES;
        [self addSubview:field];
    }
    return self;
}
- (void)setTopic:(NSString*)topic {
    _topic = [topic copy];
    const comic_native::TextTheme* plain = CCPlainOf(self);
    self.label.stringValue = topic ?: @"";
    self.label.font = [NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
    self.label.textColor = plain ? CCThemeColor(plain->text) : CCTextColor();
    self.label.toolTip = topic;
    _by.stringValue = self.setBy ?: @"";
    _by.font = [NSFont systemFontOfSize:11];
    _by.textColor = plain ? CCThemeColor(plain->muted) : NSColor.secondaryLabelColor;
    self.needsLayout = YES;
    self.needsDisplay = YES;
}
- (CGFloat)strip { return !self.topic.length ? 0 : self.setBy.length ? 46 : 30; }
- (void)layout {
    [super layout];
    const CGFloat height = self.strip, width = std::max<CGFloat>(0, NSWidth(self.bounds) - 28);
    self.label.hidden = height == 0;
    _by.hidden = height == 0 || !self.setBy.length;
    self.label.frame = NSMakeRect(12, 6, width, 18);
    _by.frame = NSMakeRect(12, 25, width, 15);
    for (NSView* v in self.contents)
        v.frame = NSMakeRect(0, height, NSWidth(self.bounds), std::max<CGFloat>(0, NSHeight(self.bounds) - height));
}
- (void)drawRect:(NSRect)dirty {
    const CGFloat height = self.strip;
    if (height == 0) return;
    const comic_native::TextTheme* plain = CCPlainOf(self);
    [(plain ? CCThemeColor(plain->panel) : CCFaceColor()) setFill];
    NSRectFill(NSMakeRect(0, 0, NSWidth(self.bounds), height - 1));
    [(plain ? CCThemeColor(plain->line) : CCShadowColor()) setFill];
    NSRectFill(NSMakeRect(0, height - 1, NSWidth(self.bounds), 1));
}
@end
// The input bar, laid out the same in every interface and in both modes:
// your nickname, the boxed input, formatting, then (in a comic room) a rule and
// think, whisper and action, with Send last at the right.
@interface CCSayBar : NSView
@property(nonatomic, strong) NSTextField* field;
@property(nonatomic, strong) NSArray<NSView*>* formats;  // B, I, U, colour
@property(nonatomic, strong) NSArray<NSView*>* balloons;  // Send first, then the comic ones
@property(nonatomic) BOOL showsBalloons;
@property(nonatomic, strong) NSTextField* who;  // your nick
@end
@implementation CCSayBar {
    NSRect _box;
    CGFloat _rule;  // where the divider goes, or 0
}
- (BOOL)isFlipped { return YES; }
- (void)layout {
    [super layout];
    const CGFloat width = NSWidth(self.bounds), height = NSHeight(self.bounds);
    const CGFloat top = std::round((height - 28) / 2);
    CGFloat x = width - 8 - 76;
    self.balloons.firstObject.frame = NSMakeRect(x, top, 76, 28);
    x -= 6;
    for (NSUInteger i = self.balloons.count; i-- > 1;) {
        self.balloons[i].hidden = !self.showsBalloons;
        if (!self.showsBalloons) continue;
        x -= 28;
        self.balloons[i].frame = NSMakeRect(x, top, 28, 28);
    }
    _rule = 0;
    if (self.showsBalloons) {
        x -= 11;
        _rule = x + 5;
    }
    for (NSUInteger i = self.formats.count; i-- > 0;) {
        x -= 28;
        self.formats[i].frame = NSMakeRect(x, top, 28, 28);
    }
    x -= 8;
    self.who.hidden = !self.who.stringValue.length;
    const CGFloat name = self.who.hidden ? 0 : std::ceil(self.who.intrinsicContentSize.width) + 10;
    self.who.frame = NSMakeRect(12, std::round((height - 17) / 2), name, 17);
    const CGFloat left = self.who.hidden ? 8 : 12 + name;
    _box = NSMakeRect(left, std::round((height - 30) / 2), std::max<CGFloat>(60, x - left), 30);
    const CGFloat line = std::ceil(self.field.intrinsicContentSize.height);
    self.field.frame = NSMakeRect(NSMinX(_box) + 8, std::round((height - line) / 2), NSWidth(_box) - 16, line);
    self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)dirty {
    [CCThemeColor(gCCChrome->panel) setFill];
    NSRectFill(self.bounds);
    NSBezierPath* box = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(_box, 0.5, 0.5) xRadius:8 yRadius:8];
    [CCThemeColor(gCCChrome->background) setFill];
    [box fill];
    [CCThemeColor(self.field.currentEditor ? gCCChrome->accent : gCCChrome->line) setStroke];
    [box stroke];
    if (_rule > 0) {
        [CCThemeColor(gCCChrome->line) setFill];
        NSRectFill(NSMakeRect(_rule, NSMinY(_box) + 5, 1, 20));
    }
}
@end

// The input redraws its box when it takes or gives up the keyboard.
@interface CCSayField : NSTextField
@end
@implementation CCSayField
- (BOOL)becomeFirstResponder {
    const BOOL took = [super becomeFirstResponder];
    self.superview.needsDisplay = YES;
    return took;
}
- (void)textDidEndEditing:(NSNotification*)notification {
    [super textDidEndEditing:notification];
    self.superview.needsDisplay = YES;
}
@end

// ---------------------------------------------------------------- window body
// Toolbar, tab bar, the room (80% page and say bar, 20% members and body
// camera, the right column split 30/70) and the status bar.
@interface CCRootView : NSView <CCPlainWindow>
@property(nonatomic) const comic_native::TextTheme* plain;
@property(nonatomic, copy) void (^recolour)(void);  // the system turned light or dark
@property(nonatomic, strong) CCPanelView *toolbar, *tabs, *statusBar;
@property(nonatomic, strong) CCFrameView *conversation, *say, *members, *body;
@property(nonatomic, strong) NSView* notice;
@property(nonatomic, strong) NSArray<NSView*>* toolItems;  // buttons; NSNull-free, separators are plain views
@property(nonatomic, strong) NSTextField *status, *security, *count, *lag;
@property(nonatomic) BOOL showsSide, textMode, hidesMembers;
@property(nonatomic, copy) void (^arranged)(void);
@end
@implementation CCRootView {
    CGFloat _leftShare, _membersShare, _sayHeight;
    int _dragging;  // 1 left/right, 2 members/body, 3 page/say
}
- (instancetype)initWithFrame:(NSRect)frame {
    if (!(self = [super initWithFrame:frame])) return nil;
    _leftShare = 0.8;
    _membersShare = 0.3;
    _sayHeight = 44;
    return self;
}
- (BOOL)isFlipped { return YES; }
- (void)drawRect:(NSRect)dirty {
    [CCFaceColor() setFill];
    NSRectFill(self.bounds);
    if (self.plain) {  // the gaps between the panes are thin rules
        const CGFloat top = NSMaxY(self.tabs.frame);
        [CCThemeColor(self.plain->line) setFill];
        NSRectFill(NSMakeRect(0, top, NSWidth(self.bounds), NSMinY(self.statusBar.frame) - top));
    }
}
- (void)viewDidChangeEffectiveAppearance {
    [super viewDidChangeEffectiveAppearance];
    if (self.recolour) dispatch_async(dispatch_get_main_queue(), self.recolour);
}
- (void)layout {
    [super layout];
    const CGFloat width = NSWidth(self.bounds), height = NSHeight(self.bounds);
    // 24-point icons from 980 wide, 20 from 800, otherwise 16.
    const CGFloat icon = width >= 980 ? 24 : width >= 800 ? 20 : 16;
    const CGFloat toolHeight = icon + 6 + 6;
    self.toolbar.frame = NSMakeRect(0, 0, width, toolHeight);
    CGFloat x = 6;
    for (NSView* item in self.toolItems) {
        if (item.hidden) continue;
        if ([item isKindOfClass:NSButton.class]) {
            NSButton* button = (NSButton*)item;
            button.image.size = NSMakeSize(icon, icon);
            button.frame = NSMakeRect(x, 3, icon + 7, icon + 6);
            x += icon + 7;
        } else {
            item.frame = NSMakeRect(x + 4, 6, 1, icon);
            x += 9;
        }
    }
    self.tabs.frame = NSMakeRect(0, toolHeight, width, 29);
    self.statusBar.frame = NSMakeRect(0, height - 24, width, 24);
    self.count.frame = NSMakeRect(width - 89, 4, 83, 17);
    const CGFloat securityWidth = std::min<CGFloat>(std::ceil(self.security.intrinsicContentSize.width) + 4, width / 2);
    self.security.frame = NSMakeRect(width - 95 - securityWidth, 4, securityWidth, 17);
    const CGFloat lagWidth = self.lag.stringValue.length ? std::ceil(self.lag.intrinsicContentSize.width) + 16 : 0;
    self.lag.frame = NSMakeRect(width - 95 - securityWidth - lagWidth, 4, lagWidth, 17);
    self.status.frame = NSMakeRect(6, 4, std::max<CGFloat>(0, width - 110 - securityWidth - lagWidth), 17);

    const CGFloat top = toolHeight + 29 + 2, bottom = height - 24 - 2;
    const CGFloat body = std::max<CGFloat>(0, bottom - top), inner = width - 4;
    const CGFloat left = self.showsSide ? std::round(inner * _leftShare) : inner;
    const CGFloat say = std::min(_sayHeight, body / 2);
    const CGFloat noteH = self.notice && !self.notice.hidden ? 20 : 0;
    const CGFloat noteGap = noteH > 0 ? noteH + 2 : 0;
    self.conversation.frame = NSMakeRect(2, top, left, std::max<CGFloat>(0, body - say - noteGap - 4));
    if (self.notice) self.notice.frame = NSMakeRect(2, bottom - say - noteH - 2, left, noteH);
    self.say.frame = NSMakeRect(2, bottom - say, left, say);
    const CGFloat sideX = 2 + left + 4, side = std::max<CGFloat>(0, width - sideX - 2);
    self.members.hidden = !self.showsSide || self.hidesMembers;
    self.body.hidden = !self.showsSide || self.textMode;
    const CGFloat members = self.textMode ? body : self.hidesMembers ? 0 : std::round((body - 4) * _membersShare);
    self.members.frame = NSMakeRect(sideX, top, side, members);
    const CGFloat bodyTop = members > 0 ? top + members + 4 : top;
    self.body.frame = NSMakeRect(sideX, bodyTop, side, std::max<CGFloat>(0, bottom - bodyTop));
    if (self.plain) {  // a regular client: edge to edge, a narrow member list
        const CGFloat under = toolHeight + 29, floor = height - 24, list = self.showsSide && !self.hidesMembers ? 180 : 0;
        const CGFloat wide = width - (list > 0 ? list + 1 : 0);
        self.conversation.frame = NSMakeRect(0, under, wide, std::max<CGFloat>(0, floor - under - noteGap - 45));
        if (self.notice) self.notice.frame = NSMakeRect(0, floor - 44 - noteH - 1, wide, noteH);
        self.say.frame = NSMakeRect(0, floor - 44, wide, 44);
        self.members.frame = NSMakeRect(width - list, under, list, std::max<CGFloat>(0, floor - under));
        self.members.hidden = list == 0;
        self.body.hidden = YES;
    }
    for (NSView* pane in @[self.conversation, self.say, self.members, self.body]) {
        pane.needsLayout = YES;
        pane.needsDisplay = YES;
    }
    self.needsDisplay = YES;
    if (self.arranged) self.arranged();
}
- (int)splitterAt:(NSPoint)p {
    if (self.plain) return 0;
    const NSRect page = self.conversation.frame;
    if (self.showsSide && p.x >= NSMaxX(page) - 1 && p.x <= NSMaxX(page) + 5 && p.y >= NSMinY(page)) return 1;
    if (self.showsSide && !self.textMode && p.x > NSMaxX(page) && p.y >= NSMaxY(self.members.frame) - 1 &&
        p.y <= NSMaxY(self.members.frame) + 5) return 2;
    if (p.x < NSMaxX(page) && p.y >= NSMaxY(page) - 1 && p.y <= NSMaxY(page) + 5) return 3;
    return 0;
}
- (void)resetCursorRects {
    if (self.plain) return;
    const NSRect page = self.conversation.frame;
    if (self.showsSide) {
        [self addCursorRect:NSMakeRect(NSMaxX(page), NSMinY(page), 4, NSMaxY(self.say.frame) - NSMinY(page))
                     cursor:NSCursor.resizeLeftRightCursor];
        if (!self.textMode)
            [self addCursorRect:NSMakeRect(NSMinX(self.members.frame), NSMaxY(self.members.frame), NSWidth(self.members.frame), 4)
                         cursor:NSCursor.resizeUpDownCursor];
    }
    [self addCursorRect:NSMakeRect(NSMinX(page), NSMaxY(page), NSWidth(page), 4) cursor:NSCursor.resizeUpDownCursor];
}
- (void)mouseDown:(NSEvent*)event { _dragging = [self splitterAt:[self convertPoint:event.locationInWindow fromView:nil]]; }
- (void)mouseDragged:(NSEvent*)event {
    const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    const CGFloat top = NSMinY(self.conversation.frame), body = NSMaxY(self.say.frame) - top;
    if (_dragging == 1) _leftShare = std::clamp((p.x - 4) / (NSWidth(self.bounds) - 4), 0.4, 0.95);
    else if (_dragging == 2) _membersShare = std::clamp((p.y - top) / body, 0.1, 0.9);
    else if (_dragging == 3) _sayHeight = std::clamp(NSMaxY(self.say.frame) - p.y, CGFloat(44), body / 2);
    else return;
    self.needsLayout = YES;
    [self.window invalidateCursorRectsForView:self];
}
- (void)mouseUp:(NSEvent*)event { _dragging = 0; }
@end
