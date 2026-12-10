// SPDX-License-Identifier: MIT
#pragma once
// The Room List window: every public room the server reports, filtered as you
// type, with Join and Refresh, as in the Windows client's Room List dialog.
#import <Cocoa/Cocoa.h>

@interface CCRoomList : NSWindowController <NSTableViewDataSource, NSTableViewDelegate, NSSearchFieldDelegate>
@property(nonatomic, copy) void (^join)(NSString* room);
@property(nonatomic, copy) void (^refresh)(void);
- (void)begin;
- (void)add:(NSString*)room people:(NSInteger)people topic:(NSString*)topic;
- (void)end;
@end

@implementation CCRoomList {
    NSMutableArray<NSDictionary*>* _all;
    NSArray<NSDictionary*>* _shown;
    NSTableView* _table;
    NSSearchField* _filter;
    NSTextField* _summary;
}
- (instancetype)init {
    NSPanel* panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 620, 420)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    if (!(self = [super initWithWindow:panel])) return nil;
    panel.title = @"Room List";
    panel.releasedWhenClosed = NO;
    panel.minSize = NSMakeSize(420, 280);
    panel.hidesOnDeactivate = NO;
    _all = [NSMutableArray array];
    _shown = @[];

    _filter = [[NSSearchField alloc] init];
    _filter.placeholderString = @"Show rooms containing";
    _filter.delegate = self;
    _table = [[NSTableView alloc] init];
    auto column = [&](NSString* key, NSString* title, CGFloat width) {
        NSTableColumn* c = [[NSTableColumn alloc] initWithIdentifier:key];
        c.title = title;
        c.width = width;
        c.editable = NO;
        c.sortDescriptorPrototype = [NSSortDescriptor sortDescriptorWithKey:key ascending:![key isEqualToString:@"people"]];
        [_table addTableColumn:c];
    };
    column(@"room", @"Room", 160);
    column(@"people", @"Members", 70);
    column(@"topic", @"Topic", 340);
    _table.dataSource = self;
    _table.delegate = self;
    _table.usesAlternatingRowBackgroundColors = YES;
    _table.target = self;
    _table.doubleAction = @selector(joinSelected:);
    NSScrollView* scroll = [[NSScrollView alloc] init];
    scroll.documentView = _table;
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;
    _summary = [NSTextField labelWithString:@""];
    NSButton* again = [NSButton buttonWithTitle:@"Update List" target:self action:@selector(update:)];
    NSButton* go = [NSButton buttonWithTitle:@"Enter Room" target:self action:@selector(joinSelected:)];
    go.keyEquivalent = @"\r";

    NSView* content = panel.contentView;
    for (NSView* v in @[_filter, scroll, _summary, again, go]) {
        v.translatesAutoresizingMaskIntoConstraints = NO;
        [content addSubview:v];
    }
    [NSLayoutConstraint activateConstraints:@[
        [_filter.topAnchor constraintEqualToAnchor:content.topAnchor constant:12],
        [_filter.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:12],
        [_filter.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-12],
        [scroll.topAnchor constraintEqualToAnchor:_filter.bottomAnchor constant:8],
        [scroll.leadingAnchor constraintEqualToAnchor:_filter.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:_filter.trailingAnchor],
        [go.topAnchor constraintEqualToAnchor:scroll.bottomAnchor constant:10],
        [go.trailingAnchor constraintEqualToAnchor:_filter.trailingAnchor],
        [go.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-12],
        [again.trailingAnchor constraintEqualToAnchor:go.leadingAnchor constant:-8],
        [again.centerYAnchor constraintEqualToAnchor:go.centerYAnchor],
        [_summary.leadingAnchor constraintEqualToAnchor:_filter.leadingAnchor],
        [_summary.centerYAnchor constraintEqualToAnchor:go.centerYAnchor]]];
    [panel center];
    return self;
}
- (void)show {
    NSString* needle = _filter.stringValue;
    NSArray<NSDictionary*>* rows = _all;
    if (needle.length)
        rows = [rows filteredArrayUsingPredicate:[NSPredicate predicateWithBlock:^BOOL(NSDictionary* row, NSDictionary*) {
            return [row[@"room"] localizedCaseInsensitiveContainsString:needle] ||
                   [row[@"topic"] localizedCaseInsensitiveContainsString:needle];
        }]];
    _shown = [rows sortedArrayUsingDescriptors:_table.sortDescriptors];
    [_table reloadData];
}
- (void)begin {
    [_all removeAllObjects];
    [self show];
    _summary.stringValue = @"Getting the room list…";
}
- (void)add:(NSString*)room people:(NSInteger)people topic:(NSString*)topic {
    // Bounded: large networks report tens of thousands of rooms.
    if (_all.count < 20000) [_all addObject:@{@"room": room, @"people": @(people), @"topic": topic}];
}
- (void)end {
    [self show];
    _summary.stringValue = [NSString stringWithFormat:@"%lu room%@", _all.count, _all.count == 1 ? @"" : @"s"];
}
- (void)update:(id)sender { if (self.refresh) self.refresh(); }
- (void)joinSelected:(id)sender {
    const NSInteger row = _table.selectedRow;
    if (row >= 0 && row < NSInteger(_shown.count) && self.join) self.join(_shown[NSUInteger(row)][@"room"]);
}
- (void)controlTextDidChange:(NSNotification*)note { [self show]; }
- (NSInteger)numberOfRowsInTableView:(NSTableView*)table { return NSInteger(_shown.count); }
- (id)tableView:(NSTableView*)table objectValueForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    id value = _shown[NSUInteger(row)][column.identifier];
    return [value isKindOfClass:NSNumber.class] ? [value stringValue] : value;
}
- (void)tableView:(NSTableView*)table sortDescriptorsDidChange:(NSArray<NSSortDescriptor*>*)old { [self show]; }
@end
