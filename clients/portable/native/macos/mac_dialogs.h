// SPDX-License-Identifier: MIT
#pragma once
// Room Properties (also used to create a room) and Notifications, after the
// Windows client's dialogs.
#import <Cocoa/Cocoa.h>

static NSPanel* CCPanelWindow(NSString* title, NSSize size, bool resizable) {
    NSPanel* panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, size.width, size.height)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | (resizable ? NSWindowStyleMaskResizable : 0)
        backing:NSBackingStoreBuffered defer:NO];
    panel.title = title;
    panel.releasedWhenClosed = NO;
    panel.hidesOnDeactivate = NO;
    [panel center];
    return panel;
}

// ---------------------------------------------------------------- room properties
@interface CCRoomProperties : NSWindowController
@property(nonatomic, copy) NSString* room;
@property(nonatomic, readonly) BOOL creating;
// name, topic (nil: unchanged), mode change such as "+m-t+l 10" (may be empty).
@property(nonatomic, copy) void (^apply)(NSString* name, NSString* topic, NSString* modes);
- (void)showRoom:(NSString*)room topic:(NSString*)topic operator:(BOOL)op;
- (void)showCreate;
- (void)modes:(NSString*)modes arguments:(NSArray<NSString*>*)arguments;
@end
@implementation CCRoomProperties {
    NSTextField *_name, *_topic, *_key, *_limit, *_note;
    NSMutableArray<NSButton*>* _flags;
    NSButton *_ok, *_cancel;
    NSString *_flagsWas, *_keyWas, *_topicWas;
    NSInteger _limitWas;
}
static NSString* const kCCFlags = @"tnmis";
- (instancetype)init {
    NSPanel* panel = CCPanelWindow(@"Room Properties", NSMakeSize(460, 360), false);
    if (!(self = [super initWithWindow:panel])) return nil;
    _name = [NSTextField textFieldWithString:@""];
    _topic = [NSTextField textFieldWithString:@""];
    _key = [NSTextField textFieldWithString:@""];
    _key.placeholderString = @"None";
    _limit = [NSTextField textFieldWithString:@""];
    _limit.placeholderString = @"No limit";
    _note = [NSTextField labelWithString:@"Only a room host can change these."];
    _note.textColor = NSColor.secondaryLabelColor;
    NSArray<NSString*>* titles = @[@"Only hosts set the topic", @"No messages from outside the room",
        @"Moderated: only hosts and voiced members talk", @"Invitation only", @"Secret: not shown in the room list"];
    _flags = [NSMutableArray array];
    for (NSString* title in titles) [_flags addObject:[NSButton checkboxWithTitle:title target:nil action:nil]];
    NSMutableArray<NSArray<NSView*>*>* rows = [NSMutableArray array];
    auto row = [&](NSString* label, NSView* view) { [rows addObject:@[[NSTextField labelWithString:label], view]]; };
    row(@"Room name:", _name);
    row(@"Topic:", _topic);
    for (NSButton* flag in _flags) row(@"", flag);
    row(@"Password:", _key);
    row(@"Most people:", _limit);
    NSGridView* grid = [NSGridView gridViewWithViews:rows];
    grid.rowSpacing = 8;
    [grid columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
    for (NSView* field in @[_name, _topic, _key, _limit])
        [field.widthAnchor constraintEqualToConstant:310].active = YES;
    _ok = [NSButton buttonWithTitle:@"OK" target:self action:@selector(accept:)];
    _ok.keyEquivalent = @"\r";
    _cancel = [NSButton buttonWithTitle:@"Cancel" target:self action:@selector(dismiss:)];
    _cancel.keyEquivalent = @"\033";
    NSView* content = panel.contentView;
    for (NSView* v in @[grid, _note, _ok, _cancel]) {
        v.translatesAutoresizingMaskIntoConstraints = NO;
        [content addSubview:v];
    }
    [NSLayoutConstraint activateConstraints:@[
        [grid.topAnchor constraintEqualToAnchor:content.topAnchor constant:16],
        [grid.centerXAnchor constraintEqualToAnchor:content.centerXAnchor],
        [_ok.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-16],
        [_ok.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-14],
        [_cancel.trailingAnchor constraintEqualToAnchor:_ok.leadingAnchor constant:-8],
        [_cancel.centerYAnchor constraintEqualToAnchor:_ok.centerYAnchor],
        [_note.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:16],
        [_note.centerYAnchor constraintEqualToAnchor:_ok.centerYAnchor]]];
    return self;
}
- (void)reset:(BOOL)editable {
    for (NSButton* flag in _flags) { flag.state = NSControlStateValueOff; flag.enabled = editable; }
    _key.stringValue = _limit.stringValue = @"";
    _key.enabled = _limit.enabled = editable;
    _topic.editable = editable;
    _note.hidden = editable;
    _ok.hidden = !editable;
    _cancel.title = editable ? @"Cancel" : @"Close";
    _flagsWas = _keyWas = @"";
    _limitWas = 0;
}
- (void)showRoom:(NSString*)room topic:(NSString*)topic operator:(BOOL)op {
    _creating = NO;
    self.room = room;
    [self reset:op];
    self.window.title = [@"Room Properties - " stringByAppendingString:room];
    _name.stringValue = room;
    _name.editable = NO;
    _topic.stringValue = _topicWas = topic ?: @"";
    [self showWindow:nil];
}
- (void)showCreate {
    _creating = YES;
    self.room = nil;
    [self reset:YES];
    self.window.title = @"Create Chat Room";
    _name.stringValue = @"#";
    _name.editable = YES;
    _topic.stringValue = _topicWas = @"";
    _flags[0].state = _flags[1].state = NSControlStateValueOn;
    [self showWindow:nil];
    [self.window makeFirstResponder:_name];
}
- (void)modes:(NSString*)modes arguments:(NSArray<NSString*>*)arguments {
    NSMutableString* on = [NSMutableString string];
    NSUInteger next = 0;
    for (NSUInteger i = 0; i < modes.length; ++i) {
        const unichar mode = [modes characterAtIndex:i];
        if (mode == '+') continue;
        if (mode == 'k' || mode == 'l') {
            NSString* value = next < arguments.count ? arguments[next++] : @"";
            if (mode == 'k') _keyWas = [value isEqualToString:@"*"] ? @"" : value;
            else _limitWas = value.integerValue;
            continue;
        }
        [on appendFormat:@"%C", mode];
    }
    _flagsWas = on;
    for (NSUInteger i = 0; i < _flags.count; ++i)
        _flags[i].state = [on containsString:[kCCFlags substringWithRange:NSMakeRange(i, 1)]] ? NSControlStateValueOn : NSControlStateValueOff;
    _key.stringValue = _keyWas;
    _limit.stringValue = _limitWas > 0 ? [NSString stringWithFormat:@"%ld", _limitWas] : @"";
}
- (void)accept:(id)sender {
    NSString* name = [_name.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
    if (_creating && (name.length < 2 || [name containsString:@" "] || [name containsString:@","])) { NSBeep(); return; }
    NSMutableString *add = [NSMutableString string], *remove = [NSMutableString string];
    NSMutableArray<NSString*>* arguments = [NSMutableArray array];
    for (NSUInteger i = 0; i < _flags.count; ++i) {
        NSString* mode = [kCCFlags substringWithRange:NSMakeRange(i, 1)];
        const BOOL was = [_flagsWas containsString:mode], now = _flags[i].state == NSControlStateValueOn;
        if (now && !was) [add appendString:mode];
        if (!now && was) [remove appendString:mode];
    }
    NSString* key = [_key.stringValue stringByReplacingOccurrencesOfString:@" " withString:@""];
    if (![key isEqualToString:_keyWas]) {
        if (key.length) { [add appendString:@"k"]; [arguments addObject:key]; }
        else if (_keyWas.length) { [remove appendString:@"k"]; }
    }
    const NSInteger limit = MAX(0, _limit.stringValue.integerValue);
    if (limit != _limitWas) {
        if (limit) { [add appendString:@"l"]; [arguments addObject:[NSString stringWithFormat:@"%ld", limit]]; }
        else [remove appendString:@"l"];
    }
    // Removing a password names it.
    NSArray<NSString*>* removed = [remove containsString:@"k"] ? @[_keyWas] : @[];
    NSMutableString* change = [NSMutableString string];
    if (add.length) [change appendFormat:@"+%@", add];
    if (remove.length) [change appendFormat:@"-%@", remove];
    for (NSString* argument in [arguments arrayByAddingObjectsFromArray:removed]) [change appendFormat:@" %@", argument];
    NSString* topic = [_topic.stringValue isEqualToString:_topicWas] ? nil : _topic.stringValue;
    [self.window orderOut:nil];
    if (self.apply) self.apply(name, topic, change);
}
- (void)dismiss:(id)sender { [self.window orderOut:nil]; }
@end

// ---------------------------------------------------------------- notifications
// People you want to hear about when they come online (IRCv3 MONITOR).
@interface CCNotifications : NSWindowController <NSTableViewDataSource>
@property(nonatomic, copy) void (^changed)(NSString* nick, BOOL added);
@property(nonatomic, readonly) NSMutableArray<NSString*>* nicks;
- (instancetype)initWithNicks:(NSArray<NSString*>*)nicks;
- (void)add:(NSString*)nick;
- (void)nick:(NSString*)nick online:(BOOL)online;
- (void)forgetPresence;
@end
@implementation CCNotifications {
    NSTableView* _table;
    NSTextField* _field;
    NSMutableSet<NSString*>* _online;
}
- (instancetype)initWithNicks:(NSArray<NSString*>*)nicks {
    NSPanel* panel = CCPanelWindow(@"Notifications", NSMakeSize(360, 320), true);
    if (!(self = [super initWithWindow:panel])) return nil;
    _nicks = [NSMutableArray arrayWithArray:nicks ?: @[]];
    _online = [NSMutableSet set];
    _table = [[NSTableView alloc] init];
    for (NSArray* c in @[@[@"nick", @"Nickname", @200], @[@"state", @"Status", @100]]) {
        NSTableColumn* column = [[NSTableColumn alloc] initWithIdentifier:c[0]];
        column.title = c[1];
        column.width = [c[2] doubleValue];
        column.editable = NO;
        [_table addTableColumn:column];
    }
    _table.dataSource = self;
    NSScrollView* scroll = [[NSScrollView alloc] init];
    scroll.documentView = _table;
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;
    _field = [NSTextField textFieldWithString:@""];
    _field.placeholderString = @"Nickname";
    NSButton* add = [NSButton buttonWithTitle:@"Add" target:self action:@selector(addNick:)];
    add.keyEquivalent = @"\r";
    NSButton* remove = [NSButton buttonWithTitle:@"Remove" target:self action:@selector(removeNick:)];
    NSView* content = panel.contentView;
    for (NSView* v in @[scroll, _field, add, remove]) {
        v.translatesAutoresizingMaskIntoConstraints = NO;
        [content addSubview:v];
    }
    [NSLayoutConstraint activateConstraints:@[
        [scroll.topAnchor constraintEqualToAnchor:content.topAnchor constant:10],
        [scroll.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:10],
        [scroll.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-10],
        [scroll.bottomAnchor constraintEqualToAnchor:_field.topAnchor constant:-8],
        [_field.leadingAnchor constraintEqualToAnchor:scroll.leadingAnchor],
        [_field.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-10],
        [add.leadingAnchor constraintEqualToAnchor:_field.trailingAnchor constant:8],
        [add.centerYAnchor constraintEqualToAnchor:_field.centerYAnchor],
        [remove.leadingAnchor constraintEqualToAnchor:add.trailingAnchor constant:8],
        [remove.trailingAnchor constraintEqualToAnchor:scroll.trailingAnchor],
        [remove.centerYAnchor constraintEqualToAnchor:_field.centerYAnchor]]];
    return self;
}
- (void)addNick:(id)sender {
    [self add:[_field.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet]];
}
- (void)add:(NSString*)nick {
    if (!nick.length || [nick containsString:@" "] || [nick containsString:@","] || _nicks.count >= 100) return;
    for (NSString* have in _nicks) if ([have caseInsensitiveCompare:nick] == NSOrderedSame) return;
    [_nicks addObject:nick];
    _field.stringValue = @"";
    [_table reloadData];
    if (self.changed) self.changed(nick, YES);
}
- (void)removeNick:(id)sender {
    const NSInteger row = _table.selectedRow;
    if (row < 0 || row >= NSInteger(_nicks.count)) return;
    NSString* nick = _nicks[NSUInteger(row)];
    [_nicks removeObjectAtIndex:NSUInteger(row)];
    [_table reloadData];
    if (self.changed) self.changed(nick, NO);
}
- (void)nick:(NSString*)nick online:(BOOL)online {
    if (online) [_online addObject:nick.lowercaseString];
    else [_online removeObject:nick.lowercaseString];
    [_table reloadData];
}
- (void)forgetPresence { [_online removeAllObjects]; [_table reloadData]; }
- (NSInteger)numberOfRowsInTableView:(NSTableView*)table { return NSInteger(_nicks.count); }
- (id)tableView:(NSTableView*)table objectValueForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    NSString* nick = _nicks[NSUInteger(row)];
    if ([column.identifier isEqualToString:@"nick"]) return nick;
    return [_online containsObject:nick.lowercaseString] ? @"Online" : @"Offline";
}
@end
