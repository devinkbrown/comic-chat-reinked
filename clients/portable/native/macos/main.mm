// SPDX-License-Identifier: MIT
// Comic Chat for macOS: a native AppKit app with the original client's
// layout. The comic page comes from the shared engine; the connection uses
// Network.framework, which races IPv6 and IPv4 (Happy Eyeballs) and can use
// Multipath TCP when the server offers it.
#import <Cocoa/Cocoa.h>
#import <Network/Network.h>
#import <Security/Security.h>
#include <arpa/inet.h>
#include <netinet/in.h>

#include "../../comic_data.h"
#include "../comic_engine.h"
#include "../irc_session.h"
#include "../room_call.h"
#include "../script_host.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <strings.h>
#include <vector>

using namespace comic_native;

static const char* gArgv0 = nullptr;
static NSString* gSelfTestDir = nil;
static NSString* gSelfTestHost = nil;
static int gSelfTestPort = 0;

static NSUserDefaults* Defaults() {
    static NSUserDefaults* defaults = nil;
    if (!defaults)
        defaults = gSelfTestDir ? [[NSUserDefaults alloc] initWithSuiteName:@"io.github.comic-chat.mac.selftest"]
                                : NSUserDefaults.standardUserDefaults;
    return defaults;
}
static NSString* NS(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()] ?: @""; }
static std::string STD(NSString* s) { return s ? std::string(s.UTF8String) : std::string(); }

// ---------------------------------------------------------------- settings
static std::vector<SavedServer> LoadServers(NSString* key = @"servers") {
    std::vector<SavedServer> out;
    NSArray* list = [Defaults() arrayForKey:key];
    for (NSDictionary* item in list) {
        if (![item isKindOfClass:NSDictionary.class]) continue;
        SavedServer s;
        s.network = STD(item[@"network"]);
        s.host = STD(item[@"host"]);
        s.port = [item[@"port"] intValue];
        s.tls = [item[@"tls"] boolValue];
        s.channel = STD(item[@"channel"]);
        s.insecure = [item[@"insecure"] boolValue];
        if ([item[@"account"] isKindOfClass:NSString.class]) s.account = STD(item[@"account"]);
        if (!s.host.empty()) out.push_back(s);
    }
    if (!list && [key isEqualToString:@"servers"]) out = defaultServers();
    return out;
}
static void SaveServers(const std::vector<SavedServer>& servers, NSString* key = @"servers") {
    NSMutableArray* list = [NSMutableArray array];
    for (const auto& s : servers)
        [list addObject:@{@"network": NS(s.network), @"host": NS(s.host), @"port": @(s.port), @"tls": @(s.tls),
                          @"channel": NS(s.channel), @"insecure": @(s.insecure),
                          @"account": NS(s.account)}];  // never the password
    [Defaults() setObject:list forKey:key];
}

// ---------------------------------------------------------------- pictures
static NSImage* ImageOf(const Image& image) {
    if (image.empty()) return nil;
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    // Premultiplied ARGB in native (little-endian) order: BGRA in memory.
    CGContextRef context = CGBitmapContextCreate(const_cast<std::uint32_t*>(image.pixels.data()), size_t(image.width),
        size_t(image.height), 8, size_t(image.width) * 4, space,
        kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
    CGImageRef cg = context ? CGBitmapContextCreateImage(context) : nullptr;
    NSImage* out = cg ? [[NSImage alloc] initWithCGImage:cg size:NSMakeSize(image.width / image.scale, image.height / image.scale)] : nil;
    if (cg) CGImageRelease(cg);
    if (context) CGContextRelease(context);
    CGColorSpaceRelease(space);
    return out;
}

// The About panel's credits: a line about the app, then the butterfly and the
// release's dedication.
static NSAttributedString* AboutCredits() {
    NSMutableParagraphStyle* centred = [[NSMutableParagraphStyle alloc] init];
    centred.alignment = NSTextAlignmentCenter;
    NSFont* small = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    NSDictionary* body = @{NSFontAttributeName: small, NSForegroundColorAttributeName: NSColor.labelColor,
                           NSParagraphStyleAttributeName: centred};
    NSMutableAttributedString* credits = [[NSMutableAttributedString alloc] initWithString:
        @"The comic-strip chat client, native on macOS.\nTLS 1.3 with post-quantum key exchange when the server offers it.\n\n"
        attributes:body];
    ComicEngine art(gArgv0);
    if (NSImage* butterfly = ImageOf(art.icon("butterfly", 48, 2))) {
        NSTextAttachment* attachment = [[NSTextAttachment alloc] init];
        attachment.image = butterfly;
        attachment.bounds = NSMakeRect(0, 0, 48, 48);
        NSMutableAttributedString* picture = [[NSAttributedString attributedStringWithAttachment:attachment] mutableCopy];
        [picture addAttribute:NSParagraphStyleAttributeName value:centred range:NSMakeRange(0, picture.length)];
        [credits appendAttributedString:picture];
        [credits appendAttributedString:[[NSAttributedString alloc] initWithString:@"\n" attributes:body]];
    }
    NSMutableDictionary* dedication = [body mutableCopy];
    dedication[NSFontAttributeName] = [[NSFontManager sharedFontManager] convertFont:small toHaveTrait:NSItalicFontMask];
    [credits appendAttributedString:[[NSAttributedString alloc] initWithString:@COMIC_CHAT_DEDICATION attributes:dedication]];
    return credits;
}

static std::vector<std::string> TrustRoots() {
    std::vector<std::string> roots;
    if (const char* custom = std::getenv("COMIC_CHAT_CA_FILE")) return readPemBundle(custom);
    CFArrayRef anchors = nullptr;
    if (SecTrustCopyAnchorCertificates(&anchors) == errSecSuccess && anchors) {
        for (CFIndex i = 0; i < CFArrayGetCount(anchors); ++i) {
            auto cert = (SecCertificateRef)CFArrayGetValueAtIndex(anchors, i);
            CFDataRef der = SecCertificateCopyData(cert);
            if (!der) continue;
            roots.emplace_back(reinterpret_cast<const char*>(CFDataGetBytePtr(der)), size_t(CFDataGetLength(der)));
            CFRelease(der);
        }
        CFRelease(anchors);
    }
    if (roots.empty()) roots = readPemBundle("/etc/ssl/cert.pem");
    return roots;
}

static bool DarkAppearance() {
    NSAppearanceName name = [NSApp.effectiveAppearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]];
    return [name isEqualToString:NSAppearanceNameDarkAqua];
}
static void ApplyTheme(NSString* theme) {
    if ([theme isEqualToString:@"dark"]) NSApp.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    else if ([theme isEqualToString:@"light"]) NSApp.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    else NSApp.appearance = nil;
}

// ---------------------------------------------------------------- views
@interface CCFlippedView : NSView
@end
@implementation CCFlippedView
- (BOOL)isFlipped { return YES; }
@end

@class CCChatWindow;
@interface CCWheelView : NSView
@property(nonatomic, weak) CCChatWindow* owner;
@end

@interface CCChatWindow : NSWindowController <NSWindowDelegate, NSToolbarDelegate, NSTableViewDataSource, NSTableViewDelegate, NSTextFieldDelegate, NSMenuDelegate>
- (void)showConnectSheet:(const SavedServer*)preset;
- (void)connectTo:(const SavedServer&)server nick:(const std::string&)nick;
- (void)connectTo:(const SavedServer&)server nick:(const std::string&)nick password:(std::string)password;
- (void)drawWheelIn:(NSRect)bounds;
- (void)wheelClickedAt:(NSPoint)point inBounds:(NSRect)bounds;
- (void)setBubbles:(int)style;
- (void)setPanelColumns:(int)columns;
- (void)setPanelSize:(int)size;
- (void)quitServer;
- (void)selfTest;
- (comic_flood::Guard*)floodGuard;
- (void)saveFlood;
- (comic_script::Manager*)scriptManager;
- (void)fillScriptCommands:(NSMenu*)menu;
@property(nonatomic, strong) id sheetController;  // the open Flood Protection or Scripts sheet
@end

@implementation CCWheelView
- (BOOL)isFlipped { return YES; }
- (void)drawRect:(NSRect)dirty { [self.owner drawWheelIn:self.bounds]; }
- (void)mouseDown:(NSEvent*)event {
    [self.owner wheelClickedAt:[self convertPoint:event.locationInWindow fromView:nil] inBounds:self.bounds];
}
@end

static NSMutableArray<CCChatWindow*>* gWindows;
static NSWindow* gSettings;

// A view controller around a view, for the split view's panes.
static NSViewController* Pane(NSView* view) {
    NSViewController* controller = [[NSViewController alloc] init];
    controller.view = view;
    return controller;
}
static NSTextField* SectionLabel(NSString* text) {
    NSTextField* label = [NSTextField labelWithString:text];
    label.font = [NSFont systemFontOfSize:11 weight:NSFontWeightSemibold];
    label.textColor = NSColor.secondaryLabelColor;
    return label;
}

// ---------------------------------------------------------------- connect sheet
@interface CCConnectSheet : NSObject <NSTableViewDataSource, NSTableViewDelegate>
@property(nonatomic, strong) NSPanel* panel;
@property(nonatomic, strong) NSTableView* table;
@property(nonatomic, strong) NSTextField *host, *port, *nick, *room, *account;
@property(nonatomic, strong) NSSecureTextField* password;
@property(nonatomic, strong) NSButton *tls, *insecure;
@property(nonatomic, weak) CCChatWindow* owner;
@end

@implementation CCConnectSheet {
    std::vector<SavedServer> _servers;
}
- (instancetype)initWithOwner:(CCChatWindow*)owner {
    if (!(self = [super init])) return nil;
    _owner = owner;
    _servers = LoadServers();
    _panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 500, 460)
                                        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskDocModalWindow
                                          backing:NSBackingStoreBuffered defer:NO];
    _panel.title = @"Chat Connection";

    NSTextField* heading = [NSTextField labelWithString:@"Connect to a chat server"];
    heading.font = [NSFont systemFontOfSize:17 weight:NSFontWeightSemibold];
    NSTextField* intro = [NSTextField wrappingLabelWithString:
        @"Pick a server or type an address. Each server opens with its own status tab; use File › New Connection to be on another at the same time."];
    intro.textColor = NSColor.secondaryLabelColor;

    _table = [[NSTableView alloc] init];
    NSTableColumn* column = [[NSTableColumn alloc] initWithIdentifier:@"server"];
    column.title = @"Server";
    [_table addTableColumn:column];
    _table.headerView = nil;
    _table.dataSource = self;
    _table.delegate = self;
    _table.doubleAction = @selector(connect:);
    _table.target = self;
    _table.style = NSTableViewStyleInset;
    NSScrollView* tableScroll = [[NSScrollView alloc] init];
    tableScroll.documentView = _table;
    tableScroll.hasVerticalScroller = YES;
    tableScroll.borderType = NSBezelBorder;
    [tableScroll.heightAnchor constraintEqualToConstant:130].active = YES;
    NSButton* add = [NSButton buttonWithTitle:@"Add" target:self action:@selector(addServer:)];
    NSButton* remove = [NSButton buttonWithTitle:@"Remove" target:self action:@selector(removeServer:)];
    NSStackView* side = [NSStackView stackViewWithViews:@[add, remove]];
    side.orientation = NSUserInterfaceLayoutOrientationVertical;
    side.alignment = NSLayoutAttributeLeading;
    side.distribution = NSStackViewDistributionGravityAreas;
    [side setHuggingPriority:NSLayoutPriorityDefaultHigh forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView* listRow = [NSStackView stackViewWithViews:@[tableScroll, side]];
    listRow.alignment = NSLayoutAttributeTop;

    _host = [NSTextField textFieldWithString:@""];
    _host.placeholderString = @"Server address, such as eshmaki.me";
    _port = [NSTextField textFieldWithString:@"6697"];
    _nick = [NSTextField textFieldWithString:[Defaults() stringForKey:@"nick"] ?: @"ComicGuest"];
    _room = [NSTextField textFieldWithString:@""];
    _room.placeholderString = @"Leave empty to just connect";
    // Account sign-in: the account is saved with the server, the password never.
    _account = [NSTextField textFieldWithString:@""];
    _account.placeholderString = @"Leave empty to connect without an account";
    _password = [[NSSecureTextField alloc] init];
    _tls = [NSButton checkboxWithTitle:@"Use TLS encryption (post-quantum when the server offers it)" target:self action:@selector(tlsChanged:)];
    _tls.state = NSControlStateValueOn;
    _insecure = [NSButton checkboxWithTitle:@"Accept an invalid server certificate (not verified)" target:nil action:nil];
    auto label = [](NSString* text) {
        NSTextField* l = [NSTextField labelWithString:text];
        l.alignment = NSTextAlignmentRight;
        return l;
    };
    NSGridView* grid = [NSGridView gridViewWithViews:@[
        @[label(@"Server:"), _host], @[label(@"Port:"), _port], @[label(@"Nickname:"), _nick],
        @[label(@"Go to room:"), _room], @[NSGridCell.emptyContentView, _tls], @[NSGridCell.emptyContentView, _insecure],
        @[label(@"Account:"), _account], @[label(@"Password:"), _password]]];
    grid.rowSpacing = 8;
    grid.columnSpacing = 10;
    [grid columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
    [_port.widthAnchor constraintEqualToConstant:80].active = YES;
    [grid cellForView:_port].xPlacement = NSGridCellPlacementLeading;

    NSButton* cancel = [NSButton buttonWithTitle:@"Cancel" target:self action:@selector(cancel:)];
    cancel.keyEquivalent = @"\033";
    NSButton* connect = [NSButton buttonWithTitle:@"Connect" target:self action:@selector(connect:)];
    connect.keyEquivalent = @"\r";
    NSStackView* buttons = [NSStackView stackViewWithViews:@[cancel, connect]];

    NSStackView* stack = [NSStackView stackViewWithViews:@[heading, intro, listRow, grid, buttons]];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 12;
    stack.edgeInsets = NSEdgeInsetsMake(20, 20, 20, 20);
    [stack setCustomSpacing:4 afterView:heading];
    _panel.contentView = stack;
    [listRow.widthAnchor constraintEqualToAnchor:stack.widthAnchor constant:-40].active = YES;
    [grid.widthAnchor constraintEqualToAnchor:stack.widthAnchor constant:-40].active = YES;
    [intro.widthAnchor constraintEqualToAnchor:stack.widthAnchor constant:-40].active = YES;
    [buttons.trailingAnchor constraintEqualToAnchor:stack.trailingAnchor constant:-20].active = YES;
    [_table reloadData];
    return self;
}
- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView { return NSInteger(_servers.size()); }
- (NSView*)tableView:(NSTableView*)tableView viewForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    NSTextField* cell = [tableView makeViewWithIdentifier:@"cell" owner:self];
    if (!cell) {
        cell = [NSTextField labelWithString:@""];
        cell.identifier = @"cell";
    }
    cell.stringValue = NS(serverLabel(_servers[size_t(row)]));
    return cell;
}
- (void)tableViewSelectionDidChange:(NSNotification*)note {
    const NSInteger row = _table.selectedRow;
    if (row >= 0 && row < NSInteger(_servers.size())) [self use:_servers[size_t(row)]];
}
- (void)use:(const SavedServer&)s {
    _host.stringValue = NS(s.host);
    _port.stringValue = [NSString stringWithFormat:@"%d", s.port];
    _tls.state = s.tls ? NSControlStateValueOn : NSControlStateValueOff;
    _insecure.state = s.tls && s.insecure ? NSControlStateValueOn : NSControlStateValueOff;
    _insecure.enabled = s.tls;
    _room.stringValue = NS(s.channel);
    _account.stringValue = NS(s.account);
}
- (SavedServer)current {
    SavedServer s;
    s.host = STD([_host.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet]);
    s.port = _port.intValue > 0 && _port.intValue < 65536 ? _port.intValue : 6697;
    s.tls = _tls.state == NSControlStateValueOn;
    s.insecure = s.tls && _insecure.state == NSControlStateValueOn;
    s.channel = STD(_room.stringValue);
    s.account = STD([_account.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet]);
    for (const auto& saved : _servers)
        if (saved.host == s.host) s.network = saved.network;
    return s;
}
- (void)tlsChanged:(id)sender {
    const bool on = _tls.state == NSControlStateValueOn;
    _insecure.enabled = on;
    if (on && _port.intValue == 6667) _port.stringValue = @"6697";
    if (!on && _port.intValue == 6697) _port.stringValue = @"6667";
}
- (void)addServer:(id)sender {
    SavedServer s = [self current];
    if (s.host.empty()) { [_panel makeFirstResponder:_host]; return; }
    s.network = s.host;
    _servers.insert(_servers.begin(), s);
    SaveServers(_servers);
    [_table reloadData];
    [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
}
- (void)removeServer:(id)sender {
    const NSInteger row = _table.selectedRow;
    if (row < 0 || row >= NSInteger(_servers.size())) return;
    _servers.erase(_servers.begin() + row);
    SaveServers(_servers);
    [_table reloadData];
}
- (void)cancel:(id)sender { [_panel.sheetParent endSheet:_panel returnCode:NSModalResponseCancel]; }
- (void)connect:(id)sender {
    const SavedServer chosen = [self current];
    NSString* nick = [_nick.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
    if (chosen.host.empty() || nick.length == 0) { [_panel makeFirstResponder:chosen.host.empty() ? _host : _nick]; return; }
    std::string secret = STD(_password.stringValue);
    if (!chosen.account.empty() && secret.empty()) { [_panel makeFirstResponder:_password]; return; }
    _password.stringValue = @"";
    [Defaults() setObject:nick forKey:@"nick"];
    [_panel.sheetParent endSheet:_panel returnCode:NSModalResponseOK];
    [_owner connectTo:chosen nick:STD(nick) password:std::move(secret)];
}
- (void)present:(NSWindow*)parent preset:(const SavedServer*)preset {
    if (preset) [self use:*preset];
    else if (!_servers.empty()) [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
    [parent beginSheet:_panel completionHandler:^(NSModalResponse) {}];
}
@end


// ---------------------------------------------------------------- flood and scripts panels
static NSPanel* SheetPanel(NSString* title, NSView* content) {
    NSPanel* panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, content.fittingSize.width, content.fittingSize.height)
                                                styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:YES];
    panel.title = title;
    panel.contentView = content;
    return panel;
}

static NSStackView* PaddedStack(NSArray<NSView*>* views) {
    NSStackView* stack = [NSStackView stackViewWithViews:views];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 8;
    stack.edgeInsets = NSEdgeInsetsMake(16, 18, 16, 18);
    return stack;
}

static NSTextField* NumberField(int value) {
    NSTextField* field = [NSTextField textFieldWithString:[NSString stringWithFormat:@"%d", value]];
    field.alignment = NSTextAlignmentRight;
    [field.widthAnchor constraintEqualToConstant:64].active = YES;
    return field;
}

static NSButton* PlainButton(NSString* title, id target, SEL action) {
    NSButton* button = [NSButton buttonWithTitle:title target:target action:action];
    return button;
}

struct FloodLimit {
    NSString* label;
    int comic_flood::Settings::*count;
    int comic_flood::Settings::*seconds;
    int most;
};

static const FloodLimit* FloodLimits(size_t& count) {
    static const FloodLimit limits[] = {
        {@"Lines from one person", &comic_flood::Settings::lines, &comic_flood::Settings::lineSeconds, 100},
        {@"Bytes of text from one person", &comic_flood::Settings::bytes, &comic_flood::Settings::byteSeconds, 100000},
        {@"The same line again", &comic_flood::Settings::repeats, &comic_flood::Settings::repeatSeconds, 100},
        {@"The same line from several people", &comic_flood::Settings::spam, &comic_flood::Settings::spamSeconds, 100},
        {@"CTCP requests from one person", &comic_flood::Settings::ctcps, &comic_flood::Settings::ctcpSeconds, 100},
        {@"Nick changes", &comic_flood::Settings::nicks, &comic_flood::Settings::nickSeconds, 100},
        {@"Joins and leaves", &comic_flood::Settings::cycles, &comic_flood::Settings::cycleSeconds, 100},
        {@"Lines from everyone in the room", &comic_flood::Settings::roomLines, &comic_flood::Settings::roomSeconds, 1000},
    };
    count = sizeof(limits) / sizeof(limits[0]);
    return limits;
}

@interface CCFloodPanel : NSObject <NSTableViewDataSource, NSTableViewDelegate>
@property(nonatomic, strong) NSPanel* panel;
@property(nonatomic, weak) CCChatWindow* owner;
- (instancetype)initWithOwner:(CCChatWindow*)owner;
@end

@implementation CCFloodPanel {
    NSButton *_enabled, *_pace, *_remove, *_clear;
    NSMutableArray<NSTextField*>* _fields;
    NSGridView* _grid;
    NSTableView* _table;
    std::vector<std::string> _masks;
    std::vector<std::string> _lines;
    NSTimer* _timer;
}
- (instancetype)initWithOwner:(CCChatWindow*)owner {
    if (!(self = [super init])) return nil;
    _owner = owner;
    _fields = [NSMutableArray array];
    _enabled = [NSButton checkboxWithTitle:@"Ignore people who flood" target:self action:@selector(enabledChanged:)];
    _pace = [NSButton checkboxWithTitle:@"Pace what I send, so the server never drops me for flooding" target:nil action:nil];
    NSMutableArray<NSArray<NSView*>*>* rows = [NSMutableArray array];
    size_t count = 0;
    const FloodLimit* limits = FloodLimits(count);
    for (size_t i = 0; i < count; ++i) {
        NSTextField* times = NumberField(0);
        NSTextField* seconds = NumberField(0);
        [_fields addObject:times];
        [_fields addObject:seconds];
        [rows addObject:@[[NSTextField labelWithString:limits[i].label], times, [NSTextField labelWithString:@"in"], seconds,
                          [NSTextField labelWithString:@"s"]]];
    }
    NSTextField* newcomer = NumberField(0);
    NSTextField* minutes = NumberField(0);
    [_fields addObject:newcomer];
    [_fields addObject:minutes];
    [rows addObject:@[[NSTextField labelWithString:@"Hold back newcomers while the room floods for"], NSGridCell.emptyContentView,
                      NSGridCell.emptyContentView, newcomer, [NSTextField labelWithString:@"s"]]];
    [rows addObject:@[[NSTextField labelWithString:@"Ignore a flooder for"], NSGridCell.emptyContentView,
                      NSGridCell.emptyContentView, minutes, [NSTextField labelWithString:@"min"]]];
    _grid = [NSGridView gridViewWithViews:rows];
    _grid.rowSpacing = 6;
    _grid.columnSpacing = 8;
    for (NSInteger r = count; r < NSInteger(count) + 2; ++r) [_grid mergeCellsInHorizontalRange:NSMakeRange(0, 3) verticalRange:NSMakeRange(r, 1)];

    _table = [[NSTableView alloc] init];
    NSTableColumn* column = [[NSTableColumn alloc] initWithIdentifier:@"ignore"];
    column.title = @"Ignored now";
    column.width = 360;
    [_table addTableColumn:column];
    _table.allowsMultipleSelection = YES;
    _table.dataSource = self;
    _table.delegate = self;
    NSScrollView* scroll = [[NSScrollView alloc] init];
    scroll.documentView = _table;
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;
    [scroll.heightAnchor constraintEqualToConstant:120].active = YES;
    [scroll.widthAnchor constraintEqualToConstant:380].active = YES;
    _remove = PlainButton(@"Remove", self, @selector(removeIgnores:));
    _clear = PlainButton(@"Remove All", self, @selector(clearIgnores:));
    NSStackView* ignoreButtons = [NSStackView stackViewWithViews:@[_remove, _clear]];
    ignoreButtons.orientation = NSUserInterfaceLayoutOrientationVertical;
    ignoreButtons.alignment = NSLayoutAttributeLeading;
    NSStackView* ignores = [NSStackView stackViewWithViews:@[scroll, ignoreButtons]];
    ignores.alignment = NSLayoutAttributeTop;

    NSButton* defaults = PlainButton(@"Restore Defaults", self, @selector(restoreDefaults:));
    NSButton* cancel = PlainButton(@"Cancel", self, @selector(cancel:));
    cancel.keyEquivalent = @"\033";
    NSButton* ok = PlainButton(@"OK", self, @selector(ok:));
    ok.keyEquivalent = @"\r";
    NSView* spring = [[NSView alloc] init];
    [spring setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView* buttons = [NSStackView stackViewWithViews:@[defaults, spring, cancel, ok]];
    NSTextField* floodHeading = SectionLabel(@"A FLOOD IS");
    NSTextField* ignoreHeading = SectionLabel(@"IGNORED NOW");
    NSStackView* content = PaddedStack(@[_enabled, floodHeading, _grid, _pace, ignoreHeading, ignores, buttons]);
    [buttons.widthAnchor constraintEqualToAnchor:ignores.widthAnchor].active = YES;
    _panel = SheetPanel(@"Flood Protection", content);
    [self fill:[owner floodGuard]->settings()];
    [self refresh];
    __weak CCFloodPanel* weakSelf = self;
    _timer = [NSTimer scheduledTimerWithTimeInterval:1 repeats:YES block:^(NSTimer*) { [weakSelf refresh]; }];
    return self;
}
- (void)fill:(const comic_flood::Settings&)s {
    _enabled.state = s.enabled ? NSControlStateValueOn : NSControlStateValueOff;
    _pace.state = s.pace ? NSControlStateValueOn : NSControlStateValueOff;
    size_t count = 0, at = 0;
    const FloodLimit* limits = FloodLimits(count);
    for (size_t i = 0; i < count; ++i) {
        _fields[at++].integerValue = s.*limits[i].count;
        _fields[at++].integerValue = s.*limits[i].seconds;
    }
    _fields[at++].integerValue = s.newcomerSeconds;
    _fields[at++].integerValue = s.ignoreMinutes;
    [self enabledChanged:nil];
}
- (void)enabledChanged:(id)sender {
    const BOOL on = _enabled.state == NSControlStateValueOn;
    for (NSTextField* field in _fields) field.enabled = on;
}
- (void)refresh {
    CCChatWindow* owner = _owner;
    if (!owner) return;
    __block std::vector<std::string> chosen;
    [_table.selectedRowIndexes enumerateIndexesUsingBlock:^(NSUInteger row, BOOL*) {
        if (row < self->_masks.size()) chosen.push_back(self->_masks[row]);
    }];
    _masks.clear();
    _lines.clear();
    const auto now = comic_flood::Clock::now();
    for (const auto& ignore : [owner floodGuard]->ignores(now)) {
        std::string when = "until removed";
        if (ignore.until) {
            const long long left = std::chrono::duration_cast<std::chrono::seconds>(*ignore.until - now).count();
            when = left >= 60 ? std::to_string((left + 59) / 60) + " min left" : std::to_string(std::max(left, 0LL)) + " s left";
        }
        _masks.push_back(ignore.mask);
        _lines.push_back(ignore.mask + " — " + ignore.reason + " (" + when + ")");
    }
    if (_masks.empty()) _lines.push_back("Nobody is ignored.");
    [_table reloadData];
    NSMutableIndexSet* keep = [NSMutableIndexSet indexSet];
    for (size_t i = 0; i < _masks.size(); ++i)
        if (std::find(chosen.begin(), chosen.end(), _masks[i]) != chosen.end()) [keep addIndex:i];
    [_table selectRowIndexes:keep byExtendingSelection:NO];
    _clear.enabled = !_masks.empty();
    _remove.enabled = keep.count > 0;
}
- (NSInteger)numberOfRowsInTableView:(NSTableView*)table { return NSInteger(_lines.size()); }
- (id)tableView:(NSTableView*)table objectValueForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    return row >= 0 && size_t(row) < _lines.size() ? NS(_lines[size_t(row)]) : @"";
}
- (BOOL)tableView:(NSTableView*)table shouldSelectRow:(NSInteger)row { return !_masks.empty(); }
- (BOOL)tableView:(NSTableView*)table shouldEditTableColumn:(NSTableColumn*)column row:(NSInteger)row { return NO; }
- (void)tableViewSelectionDidChange:(NSNotification*)note { _remove.enabled = _table.selectedRowIndexes.count > 0 && !_masks.empty(); }
- (void)removeIgnores:(id)sender {
    CCChatWindow* owner = _owner;
    if (!owner) return;
    [_table.selectedRowIndexes enumerateIndexesUsingBlock:^(NSUInteger row, BOOL*) {
        if (row < self->_masks.size()) [owner floodGuard]->unignore(self->_masks[row]);
    }];
    [self refresh];
}
- (void)clearIgnores:(id)sender {
    if (CCChatWindow* owner = _owner) [owner floodGuard]->clearIgnores();
    [self refresh];
}
- (void)restoreDefaults:(id)sender { [self fill:comic_flood::Settings{}]; }
- (void)close {
    [_timer invalidate];
    _timer = nil;
    [_panel.sheetParent endSheet:_panel];
}
- (void)cancel:(id)sender { [self close]; }
- (void)ok:(id)sender {
    CCChatWindow* owner = _owner;
    if (owner) {
        comic_flood::Settings s = [owner floodGuard]->settings();
        s.enabled = _enabled.state == NSControlStateValueOn;
        s.pace = _pace.state == NSControlStateValueOn;
        size_t count = 0, at = 0;
        const FloodLimit* limits = FloodLimits(count);
        auto value = [&](int least, int most) { return std::clamp(int(_fields[at++].integerValue), least, most); };
        for (size_t i = 0; i < count; ++i) {
            s.*limits[i].count = value(1, limits[i].most);
            s.*limits[i].seconds = value(1, 3600);
        }
        s.newcomerSeconds = value(0, 3600);
        s.ignoreMinutes = value(1, 1440);
        [owner floodGuard]->settings() = comic_flood::load(comic_flood::save(s));
        [owner saveFlood];
    }
    [self close];
}
@end

@interface CCScriptsPanel : NSObject <NSTableViewDataSource, NSTableViewDelegate>
@property(nonatomic, strong) NSPanel* panel;
@property(nonatomic, weak) CCChatWindow* owner;
- (instancetype)initWithOwner:(CCChatWindow*)owner;
@end

@implementation CCScriptsPanel {
    NSTableView* _table;
    NSTextView* _log;
    NSButton *_edit, *_reload, *_remove;
    std::vector<comic_script::ScriptInfo> _scripts;
    NSTimer* _timer;
}
- (comic_script::Manager*)manager {
    CCChatWindow* owner = _owner;
    return owner ? [owner scriptManager] : nullptr;
}
- (instancetype)initWithOwner:(CCChatWindow*)owner {
    if (!(self = [super init])) return nil;
    _owner = owner;
    _table = [[NSTableView alloc] init];
    for (NSArray* c in @[@[@"on", @"", @28], @[@"name", @"Script", @220], @[@"language", @"Language", @90], @[@"status", @"Status", @170]]) {
        NSTableColumn* column = [[NSTableColumn alloc] initWithIdentifier:c[0]];
        column.title = c[1];
        column.width = [c[2] doubleValue];
        if ([c[0] isEqual:@"on"]) {
            NSButtonCell* check = [[NSButtonCell alloc] init];
            check.buttonType = NSButtonTypeSwitch;
            check.title = @"";
            column.dataCell = check;
        }
        [_table addTableColumn:column];
    }
    _table.dataSource = self;
    _table.delegate = self;
    _table.doubleAction = @selector(editScript:);
    _table.target = self;
    NSScrollView* scroll = [[NSScrollView alloc] init];
    scroll.documentView = _table;
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;
    [scroll.widthAnchor constraintEqualToConstant:520].active = YES;
    [scroll.heightAnchor constraintEqualToConstant:200].active = YES;
    NSButton* create = PlainButton(@"New…", self, @selector(newScript:));
    _edit = PlainButton(@"Edit", self, @selector(editScript:));
    _reload = PlainButton(@"Reload", self, @selector(reloadScript:));
    NSButton* reloadAll = PlainButton(@"Reload All", self, @selector(reloadAll:));
    _remove = PlainButton(@"Remove…", self, @selector(removeScript:));
    NSButton* folder = PlainButton(@"Open Folder", self, @selector(openFolder:));
    NSStackView* side = [NSStackView stackViewWithViews:@[create, _edit, _reload, reloadAll, _remove, folder]];
    side.orientation = NSUserInterfaceLayoutOrientationVertical;
    side.alignment = NSLayoutAttributeLeading;
    [side setCustomSpacing:24 afterView:_remove];
    NSStackView* top = [NSStackView stackViewWithViews:@[scroll, side]];
    top.alignment = NSLayoutAttributeTop;
    comic_script::Manager* scripts = [owner scriptManager];
    NSTextField* where = [NSTextField wrappingLabelWithString:[@"Scripts folder: " stringByAppendingString:NS(scripts ? scripts->folder() : std::string())]];
    where.selectable = YES;
    [where.widthAnchor constraintEqualToConstant:620].active = YES;
    NSScrollView* logScroll = [NSTextView scrollableTextView];
    _log = logScroll.documentView;
    _log.editable = NO;
    _log.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    [logScroll.heightAnchor constraintEqualToConstant:130].active = YES;
    [logScroll.widthAnchor constraintEqualToConstant:620].active = YES;
    NSButton* close = PlainButton(@"Close", self, @selector(closePanel:));
    close.keyEquivalent = @"\033";
    NSStackView* closeRow = [NSStackView stackViewWithViews:@[[[NSView alloc] init], close]];
    [closeRow.widthAnchor constraintEqualToConstant:620].active = YES;
    NSStackView* content = PaddedStack(@[top, where, SectionLabel(@"WHAT SCRIPTS PRINTED AND REPORTED"), logScroll, closeRow]);
    _panel = SheetPanel(@"Scripts", content);
    [self refresh];
    __weak CCScriptsPanel* weakSelf = self;
    _timer = [NSTimer scheduledTimerWithTimeInterval:1 repeats:YES block:^(NSTimer*) { [weakSelf refresh]; }];
    return self;
}
- (std::string)selected {
    const NSInteger row = _table.selectedRow;
    return row >= 0 && size_t(row) < _scripts.size() ? _scripts[size_t(row)].name : std::string();
}
- (void)refresh {
    comic_script::Manager* scripts = [self manager];
    if (!scripts) return;
    const std::string chosen = [self selected];
    _scripts = scripts->scripts();
    [_table reloadData];
    for (size_t i = 0; i < _scripts.size(); ++i)
        if (_scripts[i].name == chosen) [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:i] byExtendingSelection:NO];
    std::string text;
    for (const auto& line : scripts->log()) text += line + "\n";
    NSString* shown = NS(text);
    if (![_log.string isEqualToString:shown]) {
        _log.string = shown;
        [_log scrollToEndOfDocument:nil];
    }
    [self tableViewSelectionDidChange:nil];
}
- (NSInteger)numberOfRowsInTableView:(NSTableView*)table { return NSInteger(_scripts.size()); }
- (id)tableView:(NSTableView*)table objectValueForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    if (row < 0 || size_t(row) >= _scripts.size()) return nil;
    const auto& info = _scripts[size_t(row)];
    if ([column.identifier isEqual:@"on"]) return @(info.enabled ? NSControlStateValueOn : NSControlStateValueOff);
    if ([column.identifier isEqual:@"name"]) return NS(info.name);
    if ([column.identifier isEqual:@"language"]) return NS(info.language);
    return NS(info.status);
}
- (BOOL)tableView:(NSTableView*)table shouldEditTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    return [column.identifier isEqual:@"on"];
}
- (void)tableView:(NSTableView*)table setObjectValue:(id)value forTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    comic_script::Manager* scripts = [self manager];
    if (!scripts || row < 0 || size_t(row) >= _scripts.size() || ![column.identifier isEqual:@"on"]) return;
    scripts->setEnabled(_scripts[size_t(row)].name, [value integerValue] == NSControlStateValueOn);
    [self refresh];
}
- (void)tableViewSelectionDidChange:(NSNotification*)note {
    const BOOL any = !self.selected.empty();
    _edit.enabled = _reload.enabled = _remove.enabled = any;
}
- (void)openForEditing:(const std::string&)path {
    NSURL* url = [NSURL fileURLWithPath:NS(path)];
    NSURL* editor = [NSWorkspace.sharedWorkspace URLForApplicationWithBundleIdentifier:@"com.apple.TextEdit"];
    if (editor) {
        [NSWorkspace.sharedWorkspace openURLs:@[url] withApplicationAtURL:editor
                                configuration:[NSWorkspaceOpenConfiguration configuration] completionHandler:nil];
    } else {
        [NSWorkspace.sharedWorkspace openURL:url];
    }
}
- (void)editScript:(id)sender {
    comic_script::Manager* scripts = [self manager];
    const std::string name = self.selected;
    if (scripts && !name.empty()) [self openForEditing:scripts->path(name)];
}
- (void)reloadScript:(id)sender {
    comic_script::Manager* scripts = [self manager];
    const std::string name = self.selected;
    if (scripts && !name.empty()) scripts->reload(name);
    [self refresh];
}
- (void)reloadAll:(id)sender {
    if (comic_script::Manager* scripts = [self manager]) scripts->reload();
    [self refresh];
}
- (void)removeScript:(id)sender {
    const std::string name = self.selected;
    if (name.empty()) return;
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = [NSString stringWithFormat:@"Delete %@?", NS(name)];
    alert.informativeText = @"This cannot be undone.";
    [alert addButtonWithTitle:@"Delete"];
    [alert addButtonWithTitle:@"Cancel"];
    if (@available(macOS 11.0, *)) alert.buttons[0].hasDestructiveAction = YES;
    __weak CCScriptsPanel* weakSelf = self;
    [alert beginSheetModalForWindow:_panel completionHandler:^(NSModalResponse response) {
        CCScriptsPanel* panel = weakSelf;
        if (!panel || response != NSAlertFirstButtonReturn) return;
        if (comic_script::Manager* scripts = [panel manager]) scripts->remove(name);
        [panel refresh];
    }];
}
- (void)openFolder:(id)sender {
    comic_script::Manager* scripts = [self manager];
    if (!scripts) return;
    NSString* folder = NS(scripts->folder());
    [NSFileManager.defaultManager createDirectoryAtPath:folder withIntermediateDirectories:YES attributes:nil error:nil];
    [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:folder isDirectory:YES]];
}
- (void)newScript:(id)sender {
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = @"New Script";
    alert.informativeText = @"mIRC scripts run inside Comic Chat. Python, JavaScript, Java and Rust scripts run with the "
                            @"language installed on this Mac.";
    NSTextField* name = [NSTextField textFieldWithString:@""];
    name.placeholderString = @"Name, such as greeter";
    NSPopUpButton* language = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    for (const auto& l : comic_script::languages()) [language addItemWithTitle:NS(l)];
    NSStackView* fields = [NSStackView stackViewWithViews:@[name, language]];
    fields.orientation = NSUserInterfaceLayoutOrientationVertical;
    fields.alignment = NSLayoutAttributeLeading;
    fields.frame = NSMakeRect(0, 0, 260, 56);
    [name.widthAnchor constraintEqualToConstant:260].active = YES;
    alert.accessoryView = fields;
    [alert addButtonWithTitle:@"Create"];
    [alert addButtonWithTitle:@"Cancel"];
    alert.window.initialFirstResponder = name;
    __weak CCScriptsPanel* weakSelf = self;
    [alert beginSheetModalForWindow:_panel completionHandler:^(NSModalResponse response) {
        CCScriptsPanel* panel = weakSelf;
        comic_script::Manager* scripts = panel ? [panel manager] : nullptr;
        if (!scripts || response != NSAlertFirstButtonReturn || name.stringValue.length == 0) return;
        std::string error;
        const std::string made = scripts->create(STD(name.stringValue), STD(language.titleOfSelectedItem), error);
        if (made.empty()) {
            NSAlert* failed = [[NSAlert alloc] init];
            failed.messageText = @"The script could not be made";
            failed.informativeText = NS(error);
            [failed beginSheetModalForWindow:panel.panel completionHandler:nil];
            return;
        }
        [panel refresh];
        [panel openForEditing:scripts->path(made)];
    }];
}
- (void)closePanel:(id)sender {
    [_timer invalidate];
    _timer = nil;
    [_panel.sheetParent endSheet:_panel];
}
@end

// ---------------------------------------------------------------- window
// A room on this connection. The one in front shows its transcript in the
// window's text view; the others keep theirs here until they come forward.
struct MacRoom {
    std::string name;
    std::unique_ptr<ComicEngine> engine;
    NSMutableAttributedString* transcript = [[NSMutableAttributedString alloc] init];
    bool unread = false;
};

@implementation CCChatWindow {
    // There is always one room; before you join anywhere it has no name.
    std::vector<std::unique_ptr<MacRoom>> _rooms;
    size_t _active;
    ComicEngine* _engine;  // the room in front's
    int _bubbles, _panelSize, _panelColumns;
    std::unique_ptr<IrcSession> _session;
    comic_flood::Guard _flood;    // flood protection; ignores outlast a connection
    // Scripts: mIRC scripts run inside, Python, JavaScript, Java and Rust ones
    // as their own processes. They outlast a connection too.
    ScriptHost _scriptHost;
    std::unique_ptr<comic_script::Manager> _scripts;
    nw_connection_t _connection;
    SavedServer _server;
    NSSplitViewController* _split;
    NSTableView* _sidebar;
    NSView* _roomPane;
    NSToolbarItemGroup* _modeGroup;
    bool _showingStatus;
    NSScrollView *_pageScroll, *_textScroll, *_statusScroll;
    CCFlippedView* _pageHolder;
    NSImageView* _page;
    NSTextView *_statusView, *_roomView;
    NSTextField* _input;
    NSTableView* _members;
    NSImageView* _preview;
    CCWheelView* _wheel;
    NSTextField *_statusLabel, *_tlsLabel, *_countLabel;
    NSTimer* _timer;
    std::vector<std::string> _memberNames;
    bool _pageDirty, _textMode, _dark;
    NSSize _pageSize;
    int _emotion;
    CCConnectSheet* _sheet;
    // Making a dropped connection again: after 2, 4, 8 … up to 120 seconds,
    // to the rooms it was in. Leaving on purpose stops it.
    unsigned _connectionId;
    NSTimer* _reconnectTimer;
    int _reconnectAttempt;
    bool _userClosed;
    std::vector<std::string> _reconnectRooms;
    std::string _reconnectNick, _peerAddress;
    // A room call (Onyx), run by the Qt client's call engine.
    std::unique_ptr<RoomCall> _call;
    NSPanel* _callPanel;
    NSTextField* _callStatus;
    NSImageView* _callPicture;
    NSButton *_callVoice, *_callVideo, *_callLeave;
    NSPopUpButton *_callMic, *_callSpeaker, *_callCamera;
    std::vector<std::string> _callMics, _callSpeakers, _callCameras;
    NSTimer* _callPump;
}

- (instancetype)init {
    NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1180, 760)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable |
                  NSWindowStyleMaskResizable | NSWindowStyleMaskFullSizeContentView
        backing:NSBackingStoreBuffered defer:NO];
    if (!(self = [super initWithWindow:window])) return nil;
    _rooms.push_back(std::make_unique<MacRoom>());
    _rooms[0]->engine = std::make_unique<ComicEngine>(gArgv0);
    _active = 0;
    _engine = _rooms[0]->engine.get();
    _emotion = -1;
    _pageDirty = true;
    _dark = DarkAppearance();
    _bubbles = int([Defaults() integerForKey:@"bubbles"]);
    _panelSize = [Defaults() objectForKey:@"panelSize"] ? int([Defaults() integerForKey:@"panelSize"]) : 1;
    _panelColumns = int([Defaults() integerForKey:@"panelColumns"]);
    _engine->setDark(_dark);
    _engine->setBubbleStyle(_bubbles);
    _engine->setPanelSize(_panelSize);
    _engine->setPanelColumns(_panelColumns);
    if (NSString* character = [Defaults() stringForKey:@"character"]) _engine->selectLocalAvatar(STD(character));
    window.title = @"Comic Chat";
    window.delegate = self;
    window.minSize = NSMakeSize(820, 520);
    window.tabbingMode = NSWindowTabbingModeDisallowed;
    [self buildContent];
    [self buildToolbar];
    [window center];
    [self appendStatus:@"Disconnected · choose Connect to pick a server"];
    [self refreshMembers];
    [self updateTitle];
    _timer = [NSTimer scheduledTimerWithTimeInterval:0.04 target:self selector:@selector(idle:) userInfo:nil repeats:YES];
    [gWindows addObject:self];
    [self loadFlood];
    [self startScripts];
    return self;
}

// --- scripts and flood settings
- (void)startScripts {
    __weak CCChatWindow* weakSelf = self;
    _scriptHost.toolkit = "macOS";
    _scriptHost.show = [weakSelf](const std::string& line) { [weakSelf appendStatus:NS(line)]; };
    _scriptHost.run = [weakSelf](const std::string& line) { return bool([weakSelf ownCommand:line]); };
    _scriptHost.roomMembers = [weakSelf] { return weakSelf ? [weakSelf roomMembers] : std::vector<std::string>{}; };
    std::string folder;
    if (const char* chosen = getenv("COMIC_CHAT_SCRIPTS_DIR"); chosen && *chosen) folder = chosen;
    else {
        NSString* support = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject;
        folder = STD([support stringByAppendingPathComponent:@"Comic Chat/Scripts"]);
    }
    _scripts = std::make_unique<comic_script::Manager>(_scriptHost, folder);
    _scripts->start();
}
- (std::vector<std::string>)roomMembers { return _engine->members(); }
// Flood settings are one line in the defaults; before there was one, only on or off.
- (void)loadFlood {
    if (NSString* saved = [Defaults() stringForKey:@"flood"]) {
        _flood.settings() = comic_flood::load(STD(saved));
    } else {
        _flood.settings() = {};
        _flood.settings().enabled = ![Defaults() boolForKey:@"floodProtectionOff"];
    }
}
- (void)saveFlood { [Defaults() setObject:NS(comic_flood::save(_flood.settings())) forKey:@"flood"]; }
// The window's own commands, for scripts: NO when it has no such command.
- (BOOL)ownCommand:(const std::string&)line {
    if (line.size() < 2 || line[0] != '/') return NO;
    const auto space = line.find(' ');
    std::string verb = line.substr(1, space == std::string::npos ? std::string::npos : space - 1);
    for (char& c : verb) c = char(std::tolower(static_cast<unsigned char>(c)));
    const std::string rest = space == std::string::npos ? std::string() : line.substr(space + 1);
    if (comic_sysinfo::isCommand(verb)) { [self systemInfo:verb arguments:rest]; return YES; }
    if (comic_flood::isCommand(verb)) {
        for (const auto& reply : comic_flood::command(_flood, verb, rest)) [self appendStatus:NS(reply)];
        [self saveFlood];
        return YES;
    }
    if (!_session || !_session->registered()) return NO;
    if (verb == "join" && !rest.empty()) { [self joinRoom:rest]; return YES; }
    if (verb == "part" || verb == "leave") { _session->part(rest.substr(0, rest.find(' '))); return YES; }
    return NO;
}

- (void)windowWillClose:(NSNotification*)note {
    if (note.object != self.window) {
        // Closing the call panel leaves the call.
        if (_callPanel && note.object == _callPanel) {
            _callPanel = nil;
            [self endCall:nil];
        }
        return;
    }
    _userClosed = true;
    [_reconnectTimer invalidate];
    _reconnectTimer = nil;
    [self endCall:nil];
    [_timer invalidate];
    if (_scripts) _scripts->stop();
    if (_session) _session->quit();
    [self closeConnection];
    [gWindows removeObject:self];
}

// --- toolbar: the unified macOS toolbar, with the sidebar and inspector
// toggles where the system puts them.
static NSString* const kToolItems[][3] = {
    {@"connect", @"icons/tosrv", @"Connect"},   {@"join", @"glyphs/enter", @"Join Room"},
    {@"leave", @"glyphs/exit", @"Leave Room"},  {@"character", @"icons/avatar", @"Character"},
    {@"backdrop", @"icons/backgd", @"Backdrop"}, {@"favorite", @"glyphs/favorites", @"Favorite"},
};
- (void)buildToolbar {
    NSToolbar* toolbar = [[NSToolbar alloc] initWithIdentifier:@"comic-chat-main"];
    toolbar.delegate = self;
    toolbar.displayMode = NSToolbarDisplayModeIconOnly;
    toolbar.allowsUserCustomization = YES;
    self.window.toolbar = toolbar;
    self.window.toolbarStyle = NSWindowToolbarStyleUnified;
}
- (NSArray<NSToolbarItemIdentifier>*)toolbarDefaultItemIdentifiers:(NSToolbar*)toolbar {
    NSMutableArray* items = [@[NSToolbarToggleSidebarItemIdentifier, NSToolbarSidebarTrackingSeparatorItemIdentifier,
                               @"connect", @"join", @"leave", NSToolbarFlexibleSpaceItemIdentifier, @"mode",
                               NSToolbarFlexibleSpaceItemIdentifier, @"favorite"] mutableCopy];
    if (@available(macOS 14.0, *))
        [items addObjectsFromArray:@[NSToolbarInspectorTrackingSeparatorItemIdentifier, @"character", @"backdrop",
                                     NSToolbarFlexibleSpaceItemIdentifier, NSToolbarToggleInspectorItemIdentifier]];
    else
        [items addObjectsFromArray:@[@"character", @"backdrop"]];
    return items;
}
- (NSArray<NSToolbarItemIdentifier>*)toolbarAllowedItemIdentifiers:(NSToolbar*)toolbar {
    NSMutableArray* items = [[self toolbarDefaultItemIdentifiers:toolbar] mutableCopy];
    [items addObjectsFromArray:@[NSToolbarSpaceItemIdentifier, NSToolbarFlexibleSpaceItemIdentifier]];
    return items;
}
- (NSToolbarItem*)toolbar:(NSToolbar*)toolbar itemForItemIdentifier:(NSToolbarItemIdentifier)identifier willBeInsertedIntoToolbar:(BOOL)flag {
    if ([identifier isEqualToString:@"mode"]) {
        NSToolbarItemGroup* group = [NSToolbarItemGroup groupWithItemIdentifier:identifier
            images:@[ImageOf(_engine->icon("glyphs/comic", 18, 2)), ImageOf(_engine->icon("glyphs/textmode", 18, 2))]
            selectionMode:NSToolbarItemGroupSelectionModeSelectOne labels:@[@"Comic Strip", @"Plain Text"]
            target:self action:@selector(modeChanged:)];
        group.label = @"View";
        group.toolTip = @"Comic strip or plain text";
        group.selectedIndex = _textMode ? 1 : 0;
        _modeGroup = group;
        return group;
    }
    for (const auto& entry : kToolItems) {
        if (![entry[0] isEqualToString:identifier]) continue;
        NSToolbarItem* item = [[NSToolbarItem alloc] initWithItemIdentifier:identifier];
        item.label = entry[2];
        item.paletteLabel = entry[2];
        item.toolTip = entry[2];
        item.image = ImageOf(_engine->icon(STD(entry[1]), 20, 2));
        item.bordered = YES;
        item.target = self;
        item.action = NSSelectorFromString([identifier stringByAppendingString:@"Action:"]);
        return item;
    }
    return nil;
}
- (void)modeChanged:(NSToolbarItemGroup*)sender { [self setTextMode:sender.selectedIndex == 1]; }

// --- content
- (NSScrollView*)textScroll:(NSTextView* __strong*)view {
    NSScrollView* scroll = [NSTextView scrollableTextView];
    *view = scroll.documentView;
    (*view).editable = NO;
    (*view).font = [NSFont systemFontOfSize:13];
    (*view).textContainerInset = NSMakeSize(6, 6);
    return scroll;
}
- (NSButton*)glyphButton:(NSString*)glyph title:(NSString*)title tip:(NSString*)tip mode:(SpeechMode)mode {
    NSButton* button = title ? [NSButton buttonWithTitle:title target:self action:@selector(sendButton:)]
                             : [NSButton buttonWithImage:ImageOf(_engine->icon(STD(glyph), 18, 2)) target:self action:@selector(sendButton:)];
    if (title) {
        button.image = ImageOf(_engine->icon(STD(glyph), 18, 2));
        button.imagePosition = NSImageLeading;
    }
    button.toolTip = tip;
    button.tag = int(mode);
    return button;
}
- (void)buildContent {
    // Sidebar: the server's status and the room, as a source list.
    _sidebar = [[NSTableView alloc] init];
    [_sidebar addTableColumn:[[NSTableColumn alloc] initWithIdentifier:@"place"]];
    _sidebar.headerView = nil;
    _sidebar.style = NSTableViewStyleSourceList;
    _sidebar.floatsGroupRows = NO;
    _sidebar.dataSource = self;
    _sidebar.delegate = self;
    NSScrollView* sidebarScroll = [[NSScrollView alloc] init];
    sidebarScroll.documentView = _sidebar;
    sidebarScroll.drawsBackground = NO;
    sidebarScroll.hasVerticalScroller = YES;
    sidebarScroll.autohidesScrollers = YES;

    // Conversation: the status log or the room (comic page or plain text).
    NSView* content = [[NSView alloc] init];
    _statusScroll = [self textScroll:&_statusView];
    _roomPane = [[NSView alloc] init];
    _pageScroll = [[NSScrollView alloc] init];
    _pageScroll.hasVerticalScroller = YES;
    _pageScroll.autohidesScrollers = YES;
    _pageScroll.drawsBackground = YES;
    _pageScroll.backgroundColor = NSColor.textBackgroundColor;
    _pageHolder = [[CCFlippedView alloc] initWithFrame:NSMakeRect(0, 0, 600, 400)];
    _page = [[NSImageView alloc] initWithFrame:_pageHolder.bounds];
    _page.imageScaling = NSImageScaleAxesIndependently;
    [_pageHolder addSubview:_page];
    _pageScroll.documentView = _pageHolder;
    _textScroll = [self textScroll:&_roomView];
    _textScroll.hidden = YES;
    auto fill = [](NSView* view, NSView* into) {
        view.translatesAutoresizingMaskIntoConstraints = NO;
        [into addSubview:view];
        [NSLayoutConstraint activateConstraints:@[
            [view.leadingAnchor constraintEqualToAnchor:into.leadingAnchor], [view.trailingAnchor constraintEqualToAnchor:into.trailingAnchor],
            [view.topAnchor constraintEqualToAnchor:into.topAnchor], [view.bottomAnchor constraintEqualToAnchor:into.bottomAnchor]]];
    };
    fill(_pageScroll, _roomPane);
    fill(_textScroll, _roomPane);
    NSView* conversation = [[NSView alloc] init];
    fill(_roomPane, conversation);
    fill(_statusScroll, conversation);
    _statusScroll.hidden = YES;

    // Compose bar.
    _input = [NSTextField textFieldWithString:@""];
    _input.placeholderString = @"Say something, then press Return";
    _input.bezelStyle = NSTextFieldRoundedBezel;
    _input.controlSize = NSControlSizeLarge;
    _input.target = self;
    _input.action = @selector(sayAction:);
    NSButton* say = [self glyphButton:@"glyphs/say" title:@"Say" tip:@"Say it (Return)" mode:SpeechMode::say];
    say.controlSize = NSControlSizeLarge;
    NSStackView* compose = [NSStackView stackViewWithViews:@[
        _input, say,
        [self glyphButton:@"glyphs/think" title:nil tip:@"Think it" mode:SpeechMode::think],
        [self glyphButton:@"glyphs/whisper" title:nil tip:@"Whisper it" mode:SpeechMode::whisper],
        [self glyphButton:@"glyphs/action" title:nil tip:@"Do it (an action)" mode:SpeechMode::action]]];
    compose.spacing = 6;
    [_input setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];

    // Status line under the compose bar.
    _statusLabel = [NSTextField labelWithString:@""];
    _statusLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [_statusLabel setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    _tlsLabel = [NSTextField labelWithString:@""];
    for (NSTextField* f in @[_statusLabel, _tlsLabel]) {
        f.font = [NSFont systemFontOfSize:11];
        f.textColor = NSColor.secondaryLabelColor;
    }
    NSStackView* footer = [NSStackView stackViewWithViews:@[_statusLabel, _tlsLabel]];
    footer.spacing = 14;
    NSBox* rule = [[NSBox alloc] init];
    rule.boxType = NSBoxSeparator;
    for (NSView* v in @[conversation, rule, compose, footer]) {
        v.translatesAutoresizingMaskIntoConstraints = NO;
        [content addSubview:v];
    }
    [NSLayoutConstraint activateConstraints:@[
        [conversation.topAnchor constraintEqualToAnchor:content.safeAreaLayoutGuide.topAnchor],
        [conversation.leadingAnchor constraintEqualToAnchor:content.leadingAnchor],
        [conversation.trailingAnchor constraintEqualToAnchor:content.trailingAnchor],
        [rule.topAnchor constraintEqualToAnchor:conversation.bottomAnchor],
        [rule.leadingAnchor constraintEqualToAnchor:content.leadingAnchor],
        [rule.trailingAnchor constraintEqualToAnchor:content.trailingAnchor],
        [compose.topAnchor constraintEqualToAnchor:rule.bottomAnchor constant:10],
        [compose.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:12],
        [compose.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-12],
        [footer.topAnchor constraintEqualToAnchor:compose.bottomAnchor constant:6],
        [footer.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:14],
        [footer.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-14],
        [footer.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-8]]];

    // Inspector: the people in the room, then you (character and emotion wheel).
    _members = [[NSTableView alloc] init];
    [_members addTableColumn:[[NSTableColumn alloc] initWithIdentifier:@"member"]];
    _members.headerView = nil;
    _members.rowHeight = 44;
    _members.style = NSTableViewStyleInset;
    _members.backgroundColor = NSColor.clearColor;
    _members.dataSource = self;
    _members.delegate = self;
    _members.menu = [[NSMenu alloc] initWithTitle:@"Member"];
    _members.menu.delegate = self;  // filled from the scripts' nicklist menu as it opens
    NSScrollView* memberScroll = [[NSScrollView alloc] init];
    memberScroll.documentView = _members;
    memberScroll.drawsBackground = NO;
    memberScroll.hasVerticalScroller = YES;
    memberScroll.autohidesScrollers = YES;
    _countLabel = SectionLabel(@"PEOPLE");
    NSTextField* you = SectionLabel(@"YOU");
    _preview = [[NSImageView alloc] init];
    _preview.imageScaling = NSImageScaleProportionallyUpOrDown;
    _preview.toolTip = @"Your character";
    _wheel = [[CCWheelView alloc] init];
    _wheel.owner = self;
    _wheel.toolTip = @"Emotion wheel: pick the face for your next line";
    NSView* inspector = [[NSView alloc] init];
    for (NSView* v in @[_countLabel, memberScroll, you, _preview, _wheel]) {
        v.translatesAutoresizingMaskIntoConstraints = NO;
        [inspector addSubview:v];
        if (v == _countLabel || v == you) {
            [v.leadingAnchor constraintEqualToAnchor:inspector.leadingAnchor constant:16].active = YES;
        } else {
            [v.leadingAnchor constraintEqualToAnchor:inspector.leadingAnchor constant:4].active = YES;
            [v.trailingAnchor constraintEqualToAnchor:inspector.trailingAnchor constant:-4].active = YES;
        }
    }
    [NSLayoutConstraint activateConstraints:@[
        [_countLabel.topAnchor constraintEqualToAnchor:inspector.safeAreaLayoutGuide.topAnchor constant:10],
        [memberScroll.topAnchor constraintEqualToAnchor:_countLabel.bottomAnchor constant:4],
        [memberScroll.heightAnchor constraintGreaterThanOrEqualToConstant:120],
        [you.topAnchor constraintEqualToAnchor:memberScroll.bottomAnchor constant:10],
        [_preview.topAnchor constraintEqualToAnchor:you.bottomAnchor constant:4],
        [_preview.heightAnchor constraintEqualToConstant:200],
        [_wheel.topAnchor constraintEqualToAnchor:_preview.bottomAnchor constant:4],
        [_wheel.heightAnchor constraintEqualToConstant:170],
        [_wheel.bottomAnchor constraintEqualToAnchor:inspector.bottomAnchor constant:-10]]];

    _split = [[NSSplitViewController alloc] init];
    NSSplitViewItem* side = [NSSplitViewItem sidebarWithViewController:Pane(sidebarScroll)];
    side.minimumThickness = 170;
    side.maximumThickness = 300;
    NSSplitViewItem* middle = [NSSplitViewItem splitViewItemWithViewController:Pane(content)];
    middle.minimumThickness = 420;
    NSSplitViewItem* right = nil;
    if (@available(macOS 14.0, *)) right = [NSSplitViewItem inspectorWithViewController:Pane(inspector)];
    else right = [NSSplitViewItem splitViewItemWithViewController:Pane(inspector)];
    right.canCollapse = YES;
    right.minimumThickness = 230;
    right.maximumThickness = 360;
    for (NSSplitViewItem* item in @[side, middle, right]) [_split addSplitViewItem:item];
    self.window.contentViewController = _split;
    [self.window setContentSize:NSMakeSize(1180, 760)];
    [_split.splitView layoutSubtreeIfNeeded];
    [_split.splitView setPosition:200 ofDividerAtIndex:0];
    [_split.splitView setPosition:1180 - 270 ofDividerAtIndex:1];
    [self showStatus];
}

// --- sidebar: server status, then the room
- (bool)inRoom { return _session && !_session->channel().empty(); }
- (size_t)namedRooms { return _rooms.size() == 1 && _rooms[0]->name.empty() ? 0 : _rooms.size(); }
- (NSInteger)sidebarRows { return 3 + NSInteger([self namedRooms]); }
- (void)showStatus {
    _showingStatus = true;
    _statusScroll.hidden = NO;
    _roomPane.hidden = YES;
    if (_sidebar.numberOfRows > 1 && _sidebar.selectedRow != 1) [_sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
}
- (void)showRoom {
    if (![self inRoom]) return;
    _showingStatus = false;
    _statusScroll.hidden = YES;
    _roomPane.hidden = NO;
    _pageDirty = true;
    const NSInteger row = 3 + NSInteger(_active);
    if (_sidebar.numberOfRows > row && _sidebar.selectedRow != row) [_sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
}
- (BOOL)tableView:(NSTableView*)tableView isGroupRow:(NSInteger)row {
    return tableView == _sidebar && (row == 0 || row == 2);
}
- (BOOL)tableView:(NSTableView*)tableView shouldSelectRow:(NSInteger)row {
    return tableView != _sidebar || row == 1 || row >= 3;
}
- (void)tableViewSelectionDidChange:(NSNotification*)note {
    if (note.object != _sidebar) return;
    const NSInteger row = _sidebar.selectedRow;
    if (row == 1) [self showStatus];
    else if (row >= 3 && size_t(row - 3) < _rooms.size()) {
        if (size_t(row - 3) == _active) [self showRoom];
        else [self activateRoom:size_t(row - 3) keep:true];
    }
}
- (NSView*)sidebarCell:(NSInteger)row {
    if (row == 0 || row == 2) {
        NSTableCellView* head = [_sidebar makeViewWithIdentifier:@"head" owner:self];
        if (!head) {
            head = [[NSTableCellView alloc] init];
            head.identifier = @"head";
            NSTextField* text = [NSTextField labelWithString:@""];
            text.translatesAutoresizingMaskIntoConstraints = NO;
            head.textField = text;
            [head addSubview:text];
            [NSLayoutConstraint activateConstraints:@[
                [text.leadingAnchor constraintEqualToAnchor:head.leadingAnchor constant:2],
                [text.trailingAnchor constraintLessThanOrEqualToAnchor:head.trailingAnchor],
                [text.centerYAnchor constraintEqualToAnchor:head.centerYAnchor]]];
        }
        std::string network = _session ? _session->networkName() : std::string{};
        if (network.empty()) network = _server.network.empty() ? _server.host : _server.network;
        head.textField.stringValue = row == 0 ? (network.empty() ? @"Not Connected" : NS(network)) : @"Rooms";
        return head;
    }
    NSTableCellView* cell = [_sidebar makeViewWithIdentifier:@"place" owner:self];
    if (!cell) {
        cell = [[NSTableCellView alloc] init];
        cell.identifier = @"place";
        NSImageView* image = [[NSImageView alloc] init];
        NSTextField* text = [NSTextField labelWithString:@""];
        text.lineBreakMode = NSLineBreakByTruncatingTail;
        cell.imageView = image;
        cell.textField = text;
        for (NSView* v in @[image, text]) {
            v.translatesAutoresizingMaskIntoConstraints = NO;
            [cell addSubview:v];
        }
        [NSLayoutConstraint activateConstraints:@[
            [image.widthAnchor constraintEqualToConstant:18], [image.heightAnchor constraintEqualToConstant:18],
            [image.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:4],
            [image.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
            [text.leadingAnchor constraintEqualToAnchor:image.trailingAnchor constant:6],
            [text.trailingAnchor constraintLessThanOrEqualToAnchor:cell.trailingAnchor constant:-4],
            [text.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor]]];
    }
    if (row == 1) {
        cell.textField.stringValue = @"Status";
        cell.imageView.image = ImageOf(_engine->icon("icons/tosrv", 18, 2));
        cell.textField.font = [NSFont systemFontOfSize:NSFont.systemFontSize];
    } else {
        // A room with news since you last looked at it is in bold.
        const MacRoom& room = *_rooms[size_t(row - 3)];
        cell.textField.stringValue = NS(room.name);
        cell.textField.font = room.unread ? [NSFont boldSystemFontOfSize:NSFont.systemFontSize]
                                          : [NSFont systemFontOfSize:NSFont.systemFontSize];
        cell.imageView.image = ImageOf(_engine->icon("glyphs/comic", 18, 2));
    }
    return cell;
}
- (void)refreshSidebar {
    const bool status = _showingStatus || ![self inRoom];
    [_sidebar reloadData];
    if (status) [self showStatus];
    else [self showRoom];
}


// --- rooms
- (int)roomAt:(const std::string&)name {
    if (name.empty()) return -1;
    for (size_t i = 0; i < _rooms.size(); ++i)
        if (strcasecmp(_rooms[i]->name.c_str(), name.c_str()) == 0) return int(i);
    return -1;
}
// The room the session's event concerns: the one in front when it names none.
- (MacRoom*)eventRoom {
    const int at = _session ? [self roomAt:_session->eventRoom()] : -1;
    return at < 0 ? _rooms[_active].get() : _rooms[size_t(at)].get();
}
- (NSAttributedString*)lineFor:(NSString*)text {
    NSDateFormatter* format = [[NSDateFormatter alloc] init];
    format.dateFormat = @"HH:mm ";
    NSString* line = [NSString stringWithFormat:@"%@%@\n", [format stringFromDate:NSDate.date], text];
    NSDictionary* attributes = @{NSFontAttributeName: [NSFont systemFontOfSize:13], NSForegroundColorAttributeName: NSColor.textColor};
    return [[NSAttributedString alloc] initWithString:line attributes:attributes];
}
- (void)append:(NSString*)text toRoom:(MacRoom*)room {
    if (room == _rooms[_active].get()) [self append:text to:_roomView];
    else [room->transcript appendAttributedString:[self lineFor:text]];
}
// News in a room: redraw it if in front, otherwise mark it in the sidebar.
- (void)touched:(MacRoom*)room {
    if (room == _rooms[_active].get()) { _pageDirty = true; return; }
    if (room->unread) return;
    room->unread = true;
    [self refreshSidebar];
}
- (MacRoom*)addRoom {
    auto room = std::make_unique<MacRoom>();
    room->engine = std::make_unique<ComicEngine>(gArgv0);
    ComicEngine& art = *room->engine;
    art.setDark(_dark);
    art.setBubbleStyle(_bubbles);
    art.setPanelSize(_panelSize);
    art.setPanelColumns(_panelColumns);
    art.selectLocalAvatar(_engine->localAvatar());
    art.setBackdrop(_engine->backdrop());
    _rooms.push_back(std::move(room));
    return _rooms.back().get();
}
- (void)forEachEngine:(void (^)(ComicEngine&))apply {
    for (auto& room : _rooms) apply(*room->engine);
    _pageDirty = true;
}
// Brings a room to the front. keep: the room now in front keeps its
// transcript (false when it has just been closed).
- (void)activateRoom:(size_t)at keep:(bool)keep {
    if (keep && at != _active)
        _rooms[_active]->transcript = [[NSMutableAttributedString alloc] initWithAttributedString:_roomView.textStorage];
    if (!keep || at != _active) {
        [_roomView.textStorage setAttributedString:_rooms[at]->transcript];
        _rooms[at]->transcript = [[NSMutableAttributedString alloc] init];
        [_roomView scrollRangeToVisible:NSMakeRange(_roomView.string.length, 0)];
    }
    _active = at;
    MacRoom& room = *_rooms[at];
    _engine = room.engine.get();
    room.unread = false;
    if (_session && !room.name.empty()) _session->focus(room.name);
    // A call belongs to the room it was made in, as in the Qt client.
    if (_call && strcasecmp(_call->room().c_str(), room.name.c_str()) != 0)
        [self endCall:NS("Left the call in " + _call->room())];
    _pageDirty = true;
    _showingStatus = false;
    [self updateTitle];
    [self refreshMembers];
}
- (void)joinRoom:(const std::string&)name {
    if (!_session || name.empty()) return;
    const int at = [self roomAt:name];
    if (at >= 0) [self activateRoom:size_t(at) keep:true];
    else _session->join(name);
}
- (void)roomJoined:(const std::string&)name {
    int at = [self roomAt:name];
    if (at < 0) {
        if ([self namedRooms] == 0) at = 0;
        else { [self addRoom]; at = int(_rooms.size() - 1); }
    }
    MacRoom& room = *_rooms[size_t(at)];
    room.name = name;
    room.engine->beginChannel(_session->nick());
    room.transcript = [[NSMutableAttributedString alloc] init];
    if (size_t(at) == _active) _roomView.string = @"";
    [self activateRoom:size_t(at) keep:true];
}
- (void)roomLeft:(const std::string&)name {
    const int at = [self roomAt:name];
    if (at < 0) return;
    if (_rooms.size() == 1) {
        // The last room: it stays, without a name, for the next one.
        _rooms[0]->name.clear();
        _rooms[0]->unread = false;
        _rooms[0]->engine->beginChannel({});
        _pageDirty = true;
        [self updateTitle];
        [self refreshMembers];
        return;
    }
    const size_t gone = size_t(at);
    const bool front = gone == _active;
    _rooms.erase(_rooms.begin() + std::ptrdiff_t(gone));
    if (front) {
        _active = std::min(gone, _rooms.size() - 1);
        [self activateRoom:_active keep:false];
    } else {
        if (_active > gone) --_active;
        [self updateTitle];
    }
}

// --- members
- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView {
    return tableView == _sidebar ? [self sidebarRows] : NSInteger(_memberNames.size());
}
- (NSView*)tableView:(NSTableView*)tableView viewForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    if (tableView == _sidebar) return [self sidebarCell:row];
    NSTableCellView* cell = [tableView makeViewWithIdentifier:@"member" owner:self];
    if (!cell) {
        cell = [[NSTableCellView alloc] init];
        cell.identifier = @"member";
        NSImageView* image = [[NSImageView alloc] init];
        NSTextField* text = [NSTextField labelWithString:@""];
        cell.imageView = image;
        cell.textField = text;
        NSStackView* row = [NSStackView stackViewWithViews:@[image, text]];
        row.translatesAutoresizingMaskIntoConstraints = NO;
        [cell addSubview:row];
        [NSLayoutConstraint activateConstraints:@[
            [image.widthAnchor constraintEqualToConstant:40], [image.heightAnchor constraintEqualToConstant:40],
            [row.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:4],
            [row.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor]]];
    }
    const std::string& nick = _memberNames[size_t(row)];
    cell.textField.stringValue = NS(nick);
    cell.imageView.image = ImageOf(_engine->memberIcon(nick, 40, 2));
    return cell;
}
- (void)refreshMembers {
    _memberNames = _session && !_session->channel().empty() ? _engine->members() : std::vector<std::string>{};
    [_members reloadData];
    _countLabel.stringValue = _memberNames.empty() ? @"PEOPLE" : [NSString stringWithFormat:@"PEOPLE · %zu", _memberNames.size()];
    [self refreshPreview];
}
- (void)refreshPreview {
    const int width = std::max(160, int(_preview.bounds.size.width));
    // The art's mask operations need an opaque backdrop: the window colour.
    __block std::uint32_t background = 0xffffffffu;
    [self.window.effectiveAppearance performAsCurrentDrawingAppearance:^{
        NSColor* color = [NSColor.windowBackgroundColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
        if (color)
            background = 0xff000000u | (std::uint32_t(color.redComponent * 255 + 0.5) << 16) |
                         (std::uint32_t(color.greenComponent * 255 + 0.5) << 8) | std::uint32_t(color.blueComponent * 255 + 0.5);
    }];
    _preview.image = ImageOf(_engine->character({}, _emotion, width, 210, self.window.backingScaleFactor ?: 2, background));
}

// --- wheel
- (void)wheelGeometry:(NSRect)b center:(NSPoint*)c radius:(double*)r {
    *c = NSMakePoint(NSMidX(b), NSMidY(b));
    *r = std::min(b.size.width, b.size.height) * 0.36;
}
- (void)drawWheelIn:(NSRect)bounds {
    NSPoint c; double r;
    [self wheelGeometry:bounds center:&c radius:&r];
    [[NSColor.tertiaryLabelColor colorWithAlphaComponent:0.25] setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(c.x - r * 0.45, c.y - r * 0.45, r * 0.9, r * 0.9)] fill];
    auto face = [&](NSPoint p, const char* glyph, bool chosen) {
        const double size = 26;
        if (chosen) {
            [[NSColor.controlAccentColor colorWithAlphaComponent:0.85] setFill];
            [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(p.x - size * 0.75, p.y - size * 0.75, size * 1.5, size * 1.5)] fill];
        }
        [ImageOf(_engine->icon(glyph, int(size), 2)) drawInRect:NSMakeRect(p.x - size / 2, p.y - size / 2, size, size)
                                                       fromRect:NSZeroRect operation:NSCompositingOperationSourceOver
                                                       fraction:1 respectFlipped:YES hints:nil];
    };
    for (int i = 0; i < 8; ++i) {
        const double angle = -M_PI / 2 + i * M_PI / 4;
        face(NSMakePoint(c.x + r * std::cos(angle), c.y + r * std::sin(angle)), kWheelFaces[i].glyph, kWheelFaces[i].emotion == _emotion);
    }
    face(c, "glyphs/neutral", _emotion < 0);
}
- (void)wheelClickedAt:(NSPoint)p inBounds:(NSRect)bounds {
    NSPoint c; double r;
    [self wheelGeometry:bounds center:&c radius:&r];
    int chosen = -1;
    double best = 18 * 18;
    if ((p.x - c.x) * (p.x - c.x) + (p.y - c.y) * (p.y - c.y) < best) chosen = -2;
    for (int i = 0; i < 8; ++i) {
        const double angle = -M_PI / 2 + i * M_PI / 4;
        const double dx = p.x - (c.x + r * std::cos(angle)), dy = p.y - (c.y + r * std::sin(angle));
        if (dx * dx + dy * dy < best) { best = dx * dx + dy * dy; chosen = i; }
    }
    if (chosen == -1) return;
    _emotion = chosen == -2 ? -1 : kWheelFaces[chosen].emotion;
    _wheel.needsDisplay = YES;
    [self refreshPreview];
}

// --- page
- (void)idle:(NSTimer*)timer {
    _engine->pump();
    if (_session) _session->tick();
    if (_session && _session->wasReady()) _reconnectAttempt = 0;
    if (_scripts) _scripts->tick();
    const bool dark = DarkAppearance();
    if (dark != _dark) {
        _dark = dark;
        [self forEachEngine:^(ComicEngine& art) { art.setDark(dark); }];
        [self refreshPreview];
    }
    const NSSize visible = _pageScroll.contentSize;
    if (!NSEqualSizes(visible, _pageSize)) { _pageSize = visible; _pageDirty = true; }
    if (!_pageDirty || _textMode || _roomPane.hidden || visible.width < 10) return;
    _pageDirty = false;
    const NSRect shown = _pageScroll.documentVisibleRect;
    const bool atBottom = NSMaxY(shown) >= NSHeight(_pageHolder.frame) - 8;
    _engine->setViewport(int(visible.width), int(visible.height), self.window.backingScaleFactor ?: 2);
    NSImage* image = ImageOf(_engine->renderPage());
    if (!image) return;
    _page.image = image;
    [_pageHolder setFrameSize:image.size];
    _page.frame = _pageHolder.bounds;
    if (atBottom) [_pageHolder scrollPoint:NSMakePoint(0, image.size.height - visible.height)];
}

// --- transcript and status
- (void)append:(NSString*)text to:(NSTextView*)view {
    [view.textStorage appendAttributedString:[self lineFor:text]];
    [view scrollRangeToVisible:NSMakeRange(view.string.length, 0)];
}
- (void)appendStatus:(NSString*)text {
    [self append:text to:_statusView];
    _statusLabel.stringValue = text;
}
- (void)updateTitle {
    std::string network = _session ? _session->networkName() : std::string{};
    if (network.empty()) network = _server.network.empty() ? _server.host : _server.network;
    const std::string room = _session ? _session->channel() : std::string{};
    self.window.title = network.empty() ? @"Comic Chat" : [NSString stringWithFormat:@"%@ - %@", NS(network), room.empty() ? @"Status" : NS(room)];
    if (!_session) self.window.subtitle = @"Not connected";
    else if (!_connection) self.window.subtitle = @"Disconnected";
    else if (!_session || !_session->registered()) self.window.subtitle = @"Connecting…";
    else if (_tlsLabel.stringValue.length) self.window.subtitle = _tlsLabel.stringValue;
    else self.window.subtitle = _server.tls ? @"Connected" : @"Connected · not encrypted";
    [self refreshSidebar];
}

// --- sending
- (void)sayAction:(id)sender { [self send:SpeechMode::say]; }
- (void)sendButton:(NSButton*)sender { [self send:SpeechMode(sender.tag)]; }
- (void)send:(SpeechMode)how {
    const std::string text = STD(_input.stringValue);
    if (text.empty()) return;
    // Scripts first: on INPUT, aliases and /script.
    if (_scripts && _scripts->input(text)) {
        _input.stringValue = @"";
        return;
    }
    if (text[0] == '/') {
        const auto space = text.find(' ');
        const std::string verb = text.substr(1, space == std::string::npos ? std::string::npos : space - 1);
        if (comic_sysinfo::isCommand(verb)) {
            [self systemInfo:verb arguments:space == std::string::npos ? std::string() : text.substr(space + 1)];
            _input.stringValue = @"";
            return;
        }
        // /flood [on|off|list|clear], /ignore [nick [minutes]], /unignore nick|all
        if (comic_flood::isCommand(verb)) {
            for (const auto& line : comic_flood::command(_flood, verb, space == std::string::npos ? std::string() : text.substr(space + 1)))
                [self appendStatus:NS(line)];
            [self saveFlood];
            _input.stringValue = @"";
            return;
        }
    }
    if (!_session || _session->channel().empty()) { [self appendStatus:@"Join a room first"]; return; }
    if (text[0] == '/') {
        [self command:text.substr(1)];
    } else if (how == SpeechMode::action) {
        _session->say(text, how);
    } else {
        std::string announcement;
        const std::string annotation = _engine->annotate(_emotion, how == SpeechMode::think ? 1 : how == SpeechMode::whisper ? 2 : 0, announcement, !_textMode);
        _session->say(text, how, annotation, announcement);
    }
    _input.stringValue = @"";
}
// /sysinfo [section] [-l] and /uptime: system and client statistics, said in
// the room (like mIRC's moo.dll) or shown only to you with -l.
- (void)systemInfo:(const std::string&)verb arguments:(const std::string&)rest {
    const auto request = comic_sysinfo::parse(verb, rest);
    if (!request.valid) {
        [self appendStatus:NS(comic_sysinfo::usage())];
        [self showStatus];
        return;
    }
    auto system = comic_sysinfo::collect();
    if (NSScreen* screen = NSScreen.mainScreen; screen && !system.screenWidth) {
        const NSRect pixels = [screen convertRectToBacking:screen.frame];
        system.screenWidth = int(pixels.size.width);
        system.screenHeight = int(pixels.size.height);
        system.refreshHz = int(screen.maximumFramesPerSecond);
        system.screens = int(NSScreen.screens.count);
    }
    const bool online = _session && _session->registered();
    comic_sysinfo::ClientStats client = online ? _session->stats() : comic_sysinfo::ClientStats{};
    client.client = COMIC_CHAT_PRODUCT_VERSION " (macOS)";
    const bool inRoom = online && !_session->channel().empty();
    if (inRoom) client.people = int(_memberNames.size());
    if (request.local || !inRoom) {
        for (const auto& line : comic_sysinfo::format(system, &client, request.section, false)) [self appendStatus:NS(line)];
        if (!request.local) [self appendStatus:@"Not in a room: system information shown here only"];
        [self showStatus];
        return;
    }
    for (const auto& line : comic_sysinfo::format(system, &client, request.section, true))
        _session->say(line, SpeechMode::say);
}
- (void)command:(const std::string&)line {
    const auto space = line.find(' ');
    const std::string verb = STD([NS(line.substr(0, space)) lowercaseString]);
    const std::string rest = space == std::string::npos ? "" : line.substr(space + 1);
    if (verb == "me") _session->say(rest, SpeechMode::action);
    else if (verb == "join") [self joinRoom:rest];
    else if (verb == "part" || verb == "leave") _session->part(rest.substr(0, rest.find(' ')));
    else if (verb == "nick") _session->raw("NICK " + rest);
    else if (verb == "quote" || verb == "raw") _session->raw(rest);
    else _session->raw(STD([NS(verb) uppercaseString]) + (rest.empty() ? "" : " " + rest));
}

// --- connection
- (void)closeConnection {
    if (_connection) {
        nw_connection_cancel(_connection);
        _connection = nil;
    }
    _tlsLabel.stringValue = @"";
}
- (void)lost:(NSString*)reason {
    const auto rooms = _session ? _session->rooms() : std::vector<std::string>{};
    const bool live = _session && _session->wasReady();
    [self endCall:nil];
    if (_session) _session->disconnected(STD(reason));
    if (_scripts) _scripts->disconnected();
    [self closeConnection];
    [self updateTitle];
    [self refreshMembers];
    [self connectionEnded:rooms live:live];
}

// --- asking for a line (a two-factor code, a password); done gets nil
// when it was cancelled.
- (void)ask:(NSString*)title text:(NSString*)text secret:(bool)secret done:(void (^)(NSString* answer))done {
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = title;
    alert.informativeText = text;
    NSTextField* field = secret ? [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 0, 260, 24)]
                                : [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 260, 24)];
    field.accessibilityLabel = text;
    alert.accessoryView = field;
    [alert addButtonWithTitle:@"OK"];
    [alert addButtonWithTitle:@"Cancel"];
    alert.window.initialFirstResponder = field;
    [alert beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
        NSString* answer = response == NSAlertFirstButtonReturn ? [field.stringValue copy] : nil;
        field.stringValue = @"";
        done(answer);
    }];
}

// --- making a dropped connection again
- (void)cancelReconnect {
    [_reconnectTimer invalidate];
    _reconnectTimer = nil;
}
- (void)connectionEnded:(const std::vector<std::string>&)rooms live:(bool)live {
    if (_userClosed || (!live && _reconnectAttempt == 0)) return;
    [self scheduleReconnect:rooms.empty() ? _reconnectRooms : rooms];
}
- (void)scheduleReconnect:(std::vector<std::string>)rooms {
    if (_userClosed || _reconnectTimer || _server.host.empty()) return;
    _reconnectRooms = std::move(rooms);
    const int delay = std::min(120, 2 << std::min(_reconnectAttempt, 6));
    ++_reconnectAttempt;
    [self appendStatus:[NSString stringWithFormat:@"Connection lost; connecting again in %d seconds (Disconnect stops this)", delay]];
    __weak CCChatWindow* weakSelf = self;
    _reconnectTimer = [NSTimer scheduledTimerWithTimeInterval:delay repeats:NO block:^(NSTimer*) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        w->_reconnectTimer = nil;
        [w reconnect];
    }];
}
- (void)reconnect {
    if (_userClosed) return;
    if (_server.account.empty()) {
        [self connectTo:_server nick:_reconnectNick password:std::string() again:true];
        return;
    }
    // The password is never kept: ask for it again.
    __weak CCChatWindow* weakSelf = self;
    [self ask:@"Sign In Again"
         text:NS("The connection to " + _server.host + " was lost. Enter the password for " + _server.account + " to connect again.")
       secret:true
         done:^(NSString* password) {
             CCChatWindow* w = weakSelf;
             if (!w || w->_userClosed || w->_reconnectTimer) return;
             if (password.length == 0) {
                 w->_reconnectAttempt = 0;
                 [w appendStatus:@"Not connecting again"];
                 return;
             }
             [w connectTo:w->_server nick:w->_reconnectNick password:STD(password) again:true];
         }];
}

// --- room calls
- (bool)callAllowed {
    return _call && _session && _session->canCall() && strcasecmp(_session->channel().c_str(), _call->room().c_str()) == 0;
}
- (void)endCall:(NSString*)reason {
    if (!_call && !_callPanel) return;
    [_callPump invalidate];
    _callPump = nil;
    auto old = std::move(_call);
    if (old) old->leave();
    old.reset();
    NSPanel* panel = _callPanel;
    _callPanel = nil;
    [panel close];
    _callStatus = nil;
    _callPicture = nil;
    if (reason.length) [self appendStatus:reason];
}
- (void)setCallBusy:(bool)busy {
    if (!_callPanel) return;
    const bool may = !busy && [self callAllowed];
    _callVoice.enabled = may;
    _callVideo.enabled = may;
    _callLeave.enabled = busy;
    _callMic.enabled = _callSpeaker.enabled = _callCamera.enabled = !busy;
}
static NSPopUpButton* DevicePicker(NSString* none, const std::vector<CallDevice>& devices, std::vector<std::string>& ids) {
    NSPopUpButton* pick = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    // Through the menu, so devices with the same name are all listed.
    [pick.menu addItemWithTitle:none action:nil keyEquivalent:@""];
    ids.assign(1, std::string());
    for (const auto& device : devices) {
        [pick.menu addItemWithTitle:NS(device.name) action:nil keyEquivalent:@""];
        ids.push_back(device.id);
    }
    [pick selectItemAtIndex:0];
    pick.accessibilityLabel = none;
    return pick;
}
static std::string Picked(NSPopUpButton* pick, const std::vector<std::string>& ids) {
    const NSInteger at = pick.indexOfSelectedItem;
    return at >= 0 && size_t(at) < ids.size() ? ids[size_t(at)] : std::string();
}
- (IBAction)roomCallAction:(id)sender {
    if (_callPanel) { [_callPanel makeKeyAndOrderFront:nil]; return; }
    if (!RoomCall::available()) { [self appendStatus:@"This build has no call support (Qt Multimedia was not found)"]; return; }
    if (!_session || !_session->canCall()) {
        [self appendStatus:@"Calls need a joined Onyx room, over TLS with a verified certificate, whose policy allows plain media"];
        return;
    }
    const std::string room = _session->channel();
    const unsigned generation = _connectionId;
    __weak CCChatWindow* weakSelf = self;
    RoomCall::Events ev;
    ev.send = [weakSelf, generation](const std::string& line) {
        CCChatWindow* w = weakSelf;
        if (!w || !w->_session || generation != w->_connectionId || !w->_session->registered()) return false;
        w->_session->raw(line);
        return true;
    };
    ev.allowed = [weakSelf, generation] {
        CCChatWindow* w = weakSelf;
        return w && generation == w->_connectionId && [w callAllowed];
    };
    ev.status = [weakSelf](const std::string& text) {
        CCChatWindow* w = weakSelf;
        if (w && w->_callStatus) w->_callStatus.stringValue = NS(text);
    };
    ev.busy = [weakSelf](bool busy) { [weakSelf setCallBusy:busy]; };
    ev.picture = [weakSelf](const Image& image) {
        CCChatWindow* w = weakSelf;
        if (w && w->_callPicture) w->_callPicture.image = ImageOf(image);
    };
    _call = std::make_unique<RoomCall>(room, _session->nick(), _session->serverName(), _server.host, _peerAddress, std::move(ev));

    NSPanel* panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 360, 470)
                                                styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskUtilityWindow
                                                  backing:NSBackingStoreBuffered defer:NO];
    panel.title = NS("Room Call · " + room);
    panel.releasedWhenClosed = NO;
    panel.delegate = self;
    _callStatus = [NSTextField wrappingLabelWithString:NS("Join the native call in " + room)];
    NSTextField* privacy = [NSTextField wrappingLabelWithString:
        @"Native UDP calls send audio and video unencrypted. Other people on the network can receive them."];
    privacy.textColor = NSColor.secondaryLabelColor;
    _callPicture = [NSImageView imageViewWithImage:[[NSImage alloc] initWithSize:NSMakeSize(320, 240)]];
    _callPicture.imageScaling = NSImageScaleProportionallyUpOrDown;
    [_callPicture.widthAnchor constraintEqualToConstant:320].active = YES;
    [_callPicture.heightAnchor constraintEqualToConstant:240].active = YES;
    _callMic = DevicePicker(@"System default microphone", RoomCall::microphones(), _callMics);
    _callSpeaker = DevicePicker(@"System default speaker", RoomCall::speakers(), _callSpeakers);
    _callCamera = DevicePicker(@"System default camera", RoomCall::cameras(), _callCameras);
    NSGridView* grid = [NSGridView gridViewWithViews:@[
        @[[NSTextField labelWithString:@"Microphone"], _callMic],
        @[[NSTextField labelWithString:@"Speaker"], _callSpeaker],
        @[[NSTextField labelWithString:@"Camera"], _callCamera]]];
    _callVoice = [NSButton buttonWithTitle:@"Join with Microphone" target:self action:@selector(callVoiceAction:)];
    _callVideo = [NSButton buttonWithTitle:@"Join with Microphone and Camera" target:self action:@selector(callVideoAction:)];
    _callLeave = [NSButton buttonWithTitle:@"Leave Call" target:self action:@selector(callLeaveAction:)];
    _callLeave.enabled = NO;
    NSStackView* stack = [NSStackView stackViewWithViews:@[_callStatus, privacy, _callPicture, grid, _callVoice, _callVideo, _callLeave]];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 8;
    stack.edgeInsets = NSEdgeInsetsMake(14, 14, 14, 14);
    panel.contentView = stack;
    _callPanel = panel;
    // Qt runs the call: pump it often enough for 20 ms audio blocks.
    _callPump = [NSTimer scheduledTimerWithTimeInterval:0.01 repeats:YES block:^(NSTimer*) {
        CCChatWindow* w = weakSelf;
        if (w && w->_engine) w->_engine->pump();
    }];
    [panel center];
    [panel makeKeyAndOrderFront:nil];
}
- (IBAction)callVoiceAction:(id)sender {
    if (_call) _call->start(false, Picked(_callMic, _callMics), Picked(_callSpeaker, _callSpeakers));
}
- (IBAction)callVideoAction:(id)sender {
    if (_call) _call->start(true, Picked(_callMic, _callMics), Picked(_callSpeaker, _callSpeakers), Picked(_callCamera, _callCameras));
}
- (IBAction)callLeaveAction:(id)sender { [self endCall:nil]; }
- (void)write:(std::string_view)bytes {
    if (!_connection) return;
    dispatch_data_t data = dispatch_data_create(bytes.data(), bytes.size(), dispatch_get_main_queue(), DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    nw_connection_t connection = _connection;
    __weak CCChatWindow* weakSelf = self;
    nw_connection_send(connection, data, NW_CONNECTION_DEFAULT_MESSAGE_CONTEXT, true, ^(nw_error_t error) {
        CCChatWindow* strong = weakSelf;
        if (error && strong && strong->_connection == connection) [strong lost:@"Could not send"];
    });
}
- (void)readFrom:(nw_connection_t)connection {
    __weak CCChatWindow* weakSelf = self;
    nw_connection_receive(connection, 1, 65536, ^(dispatch_data_t content, nw_content_context_t, bool complete, nw_error_t error) {
        CCChatWindow* strong = weakSelf;
        if (!strong || strong->_connection != connection) return;
        if (content) {
            __block std::string bytes;
            dispatch_data_apply(content, ^bool(dispatch_data_t, size_t, const void* buffer, size_t size) {
                bytes.append(static_cast<const char*>(buffer), size);
                return true;
            });
            if (strong->_session) strong->_session->receive(bytes);
        }
        if (strong->_connection != connection) return;
        if (error || (complete && !content)) {
            [strong lost:error ? @"The connection failed" : @"The server closed the connection"];
            return;
        }
        [strong readFrom:connection];
    });
}
- (IrcSession::Events)events {
    IrcSession::Events e;
    __weak CCChatWindow* weakSelf = self;
    e.send = [weakSelf](std::string_view bytes) { [weakSelf write:bytes]; };
    e.status = [weakSelf](const std::string& text) { [weakSelf appendStatus:NS(text)]; };
    e.secured = [weakSelf](const std::string& protection, bool verified, bool pq) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        NSString* label = verified ? @"TLS verified" : @"TLS not verified";
        if (pq) label = [label stringByAppendingString:@" · post-quantum"];
        w->_tlsLabel.stringValue = label;
        w->_tlsLabel.toolTip = NS(protection);
        [w updateTitle];
    };
    e.network = [weakSelf](const std::string&) { [weakSelf updateTitle]; };
    e.joined = [weakSelf](const std::string& room) { [weakSelf roomJoined:room]; };
    e.left = [weakSelf](const std::string& room) { [weakSelf roomLeft:room]; };
    e.names = [weakSelf](const std::vector<std::string>& nicks) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        MacRoom* room = [w eventRoom];
        for (const auto& nick : nicks) room->engine->join(nick);
        if (room == w->_rooms[w->_active].get()) { w->_pageDirty = true; [w refreshMembers]; }
    };
    e.userJoined = [weakSelf](const std::string& nick) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        MacRoom* room = [w eventRoom];
        room->engine->join(nick);
        [w append:[NS(nick) stringByAppendingString:@" has joined"] toRoom:room];
        [w touched:room];
        if (room == w->_rooms[w->_active].get()) [w refreshMembers];
    };
    e.userLeft = [weakSelf](const std::string& nick, const std::string& reason) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        MacRoom* room = [w eventRoom];
        room->engine->leave(nick);
        NSString* line = [NS(nick) stringByAppendingString:@" has left"];
        if (!reason.empty()) line = [line stringByAppendingFormat:@" (%@)", NS(reason)];
        [w append:line toRoom:room];
        [w touched:room];
        if (room == w->_rooms[w->_active].get()) [w refreshMembers];
    };
    e.renamed = [weakSelf](const std::string& from, const std::string& to) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        // The new name shows in every room that person is in.
        for (auto& room : w->_rooms) {
            const auto members = room->engine->members();
            if (std::none_of(members.begin(), members.end(),
                             [&](const std::string& nick) { return strcasecmp(nick.c_str(), from.c_str()) == 0; }))
                continue;
            room->engine->rename(from, to);
            [w append:[NSString stringWithFormat:@"%@ is now known as %@", NS(from), NS(to)] toRoom:room.get()];
        }
        w->_pageDirty = true;
        [w refreshMembers];
        [w updateTitle];
    };
    e.message = [weakSelf](const std::string& nick, const std::string& text, bool action, bool) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        MacRoom* room = [w eventRoom];
        if (action) {
            room->engine->addAction(nick, text);
            [w append:[NSString stringWithFormat:@"* %@ %@", NS(nick), NS(text)] toRoom:room];
        } else {
            room->engine->addMessage(nick, text);
            if (text.rfind("# Appears as ", 0) != 0)
                [w append:[NSString stringWithFormat:@"%@: %@", NS(nick), NS(room->engine->plainText(text))] toRoom:room];
        }
        [w touched:room];
    };
    e.closed = [weakSelf](const std::string&) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        const auto rooms = w->_session ? w->_session->rooms() : std::vector<std::string>{};
        const bool live = w->_session && w->_session->wasReady();
        [w endCall:nil];
        [w closeConnection];
        [w connectionEnded:rooms live:live];
    };
    e.secondFactor = [weakSelf](const std::string& account) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        const unsigned generation = w->_connectionId;
        [w ask:@"Two-Factor Sign-In" text:NS("Enter the code from your authenticator app for " + account + ".") secret:false
          done:^(NSString* code) {
              CCChatWindow* s = weakSelf;
              if (!s || !s->_session || generation != s->_connectionId || !s->_session->waitingForSecondFactor()) return;
              if (!code) {
                  s->_userClosed = true;  // cancelled: do not connect again
                  s->_session->cancelSecondFactor();
                  return;
              }
              std::string digits;
              for (char c : STD(code)) if (c != ' ' && c != '-') digits += c;
              if (!s->_session->submitSecondFactor(digits)) {
                  [s appendStatus:@"A two-factor code is 6 to 8 digits"];
                  s->_userClosed = true;
                  s->_session->cancelSecondFactor();
              }
          }];
    };
    e.history = [weakSelf](const std::vector<ircv3::HistoryEntry>& entries) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        MacRoom* room = [w eventRoom];
        room->engine->prependHistory(entries);
        NSDictionary* attributes = @{NSFontAttributeName: [NSFont systemFontOfSize:13], NSForegroundColorAttributeName: NSColor.secondaryLabelColor};
        NSISO8601DateFormatter* precise = [[NSISO8601DateFormatter alloc] init];
        precise.formatOptions = NSISO8601DateFormatWithInternetDateTime | NSISO8601DateFormatWithFractionalSeconds;
        NSISO8601DateFormatter* plain = [[NSISO8601DateFormatter alloc] init];
        NSDateFormatter* local = [[NSDateFormatter alloc] init];
        local.dateFormat = @"HH:mm ";
        NSMutableAttributedString* block = [[NSMutableAttributedString alloc] init];
        for (const auto& entry : entries) {
            if (entry.text.rfind("# Appears as ", 0) == 0 || comic_data::is_backdrop(entry.text)) continue;
            NSDate* when = [precise dateFromString:NS(entry.time)] ?: [plain dateFromString:NS(entry.time)];
            std::string text = entry.text, line;
            if (text.rfind("\001ACTION ", 0) == 0) {
                text = text.substr(8);
                if (!text.empty() && text.back() == '\001') text.pop_back();
                line = "* " + entry.sender + " " + text;
            } else {
                line = entry.sender + ": " + room->engine->plainText(text);
            }
            NSString* row = [NSString stringWithFormat:@"%@%@\n", when ? [local stringFromDate:when] : @"", NS(line)];
            [block appendAttributedString:[[NSAttributedString alloc] initWithString:row attributes:attributes]];
        }
        if (block.length) {
            [block appendAttributedString:[[NSAttributedString alloc] initWithString:@"— earlier messages above —\n" attributes:attributes]];
            if (room == w->_rooms[w->_active].get()) [w->_roomView.textStorage insertAttributedString:block atIndex:0];
            else [room->transcript insertAttributedString:block atIndex:0];
        }
        if (room == w->_rooms[w->_active].get()) w->_pageDirty = true;
    };
    e.policy = [weakSelf](const std::string& room, ircv3::RoomEncryption encryption) {
        CCChatWindow* w = weakSelf;
        if (!w || !w->_session || room.empty() || !w->_session->onyx()) return;
        if (encryption == ircv3::RoomEncryption::required) {
            NSString* why = NS(w->_session->speechBlocked());
            const int at = [w roomAt:room];
            if (at >= 0) [w append:why toRoom:w->_rooms[size_t(at)].get()];
            [w appendStatus:why];
        }
        if (w->_call && ![w callAllowed]) [w endCall:@"Left the call: the room's policy changed"];
    };
    e.line = [weakSelf](const ircv3::Message& m) {
        CCChatWindow* w = weakSelf;
        if (!w || !w->_call || !w->_session) return;
        const std::string owner = m.prefix.substr(0, m.prefix.find('!'));
        const bool accountChanged =
            ((m.command == "900" || m.command == "901") && m.prefix == w->_session->serverName()) ||
            (m.command == "ACCOUNT" && strcasecmp(owner.c_str(), w->_session->nick().c_str()) == 0);
        if (accountChanged || ![w callAllowed]) { [w endCall:@"Left the call"]; return; }
        w->_call->receive(m);
    };
    e.announce = [weakSelf]() -> std::string { CCChatWindow* w = weakSelf; return w ? [w eventRoom]->engine->announcement() : std::string(); };
    e.character = [weakSelf]() -> std::string { CCChatWindow* w = weakSelf; return w ? [w eventRoom]->engine->characterName() : std::string(); };
    e.profile = []() -> std::string { return STD([Defaults() stringForKey:@"profile"]); };
    e.profileArrived = [weakSelf](const std::string& nick, const std::string& profile) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        [w appendRoom:NS(nick + "'s profile:  " + profile)];
    };
    e.backdrop = [weakSelf](const std::string& who, const std::string& backdrop) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        const std::string title = comic_data::backdrop_title(backdrop);
        MacRoom* room = [w eventRoom];
        if (!room->engine->setRoomBackdrop(backdrop)) {
            [w appendStatus:NS((who.empty() ? room->name : who) + " uses the backdrop " + title +
                               ", which your art doesn't have")];
            return;
        }
        if (!who.empty()) [w append:NS(who + " changed the room's backdrop to " + title) toRoom:room];
        [w touched:room];
    };
    return e;
}
- (void)connectTo:(const SavedServer&)target nick:(const std::string&)nick {
    [self connectTo:target nick:nick password:std::string()];
}
- (void)connectTo:(const SavedServer&)target nick:(const std::string&)nick password:(std::string)password {
    [self connectTo:target nick:nick password:std::move(password) again:false];
}
// again: making a dropped connection again, to the rooms it was in.
- (void)connectTo:(const SavedServer&)target nick:(const std::string&)nick password:(std::string)password again:(bool)again {
    // Ending the old connection on purpose: it is not made again.
    _userClosed = true;
    if (_session) { _session->quit(); [self lost:@"Disconnected"]; }
    _userClosed = false;
    [self cancelReconnect];
    if (!again) {
        _reconnectAttempt = 0;
        _reconnectRooms.clear();
    }
    _reconnectNick = nick;
    _peerAddress.clear();
    ++_connectionId;
    _server = target;
    IrcSession::Options options{target.host, nick, target.channel, target.tls, target.tls && target.insecure,
                                target.tls ? TrustRoots() : std::vector<std::string>{}};
    options.flood = &_flood;
    options.scripts = _scripts.get();
    options.multipleRooms = true;  // a sidebar row for each room you join
    options.account = target.account;
    options.password = std::move(password);
    std::fill(password.begin(), password.end(), '\0');
    if (again) options.rooms = _reconnectRooms;
    _scriptHost.connectTo(nullptr, {});
    _session = std::make_unique<IrcSession>(options, [self events]);
    _scriptHost.connectTo(_session.get(), target.host);
    [self updateTitle];
    [self appendStatus:[NSString stringWithFormat:@"Connecting to %@:%d %@…", NS(target.host), target.port,
                                                  target.tls ? @"(TLS)" : @"(not encrypted)"]];
    // TLS runs inside the session (ArmorTLS, post-quantum key exchange), so
    // the connection is plain TCP tuned for chat.
    nw_parameters_t parameters = nw_parameters_create_secure_tcp(NW_PARAMETERS_DISABLE_PROTOCOL, ^(nw_protocol_options_t tcp) {
        nw_tcp_options_set_no_delay(tcp, true);
        nw_tcp_options_set_enable_keepalive(tcp, true);
        nw_tcp_options_set_keepalive_idle_time(tcp, 60);
        nw_tcp_options_set_keepalive_interval(tcp, 15);
        nw_tcp_options_set_keepalive_count(tcp, 4);
        nw_tcp_options_set_connection_timeout(tcp, 30);
    });
    if (!gSelfTestDir) nw_parameters_set_multipath_service(parameters, nw_multipath_service_handover);
    nw_endpoint_t endpoint = nw_endpoint_create_host(target.host.c_str(), std::to_string(target.port).c_str());
    nw_connection_t connection = nw_connection_create(endpoint, parameters);
    _connection = connection;
    [self updateTitle];
    nw_connection_set_queue(connection, dispatch_get_main_queue());
    __weak CCChatWindow* weakSelf = self;
    nw_connection_set_state_changed_handler(connection, ^(nw_connection_state_t state, nw_error_t error) {
        CCChatWindow* w = weakSelf;
        if (!w || w->_connection != connection) return;
        if (state == nw_connection_state_ready) {
            nw_path_t path = nw_connection_copy_current_path(connection);
            nw_endpoint_t remote = path ? nw_path_copy_effective_remote_endpoint(path) : nil;
            const sockaddr* address = remote && nw_endpoint_get_type(remote) == nw_endpoint_type_address ? nw_endpoint_get_address(remote) : nullptr;
            if (address) [w appendStatus:address->sa_family == AF_INET6 ? @"Connected over IPv6" : @"Connected over IPv4"];
            // Room calls compare the server's media address with this one.
            char text[INET6_ADDRSTRLEN] = {};
            if (address && address->sa_family == AF_INET6)
                inet_ntop(AF_INET6, &reinterpret_cast<const sockaddr_in6*>(address)->sin6_addr, text, sizeof text);
            else if (address && address->sa_family == AF_INET)
                inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(address)->sin_addr, text, sizeof text);
            w->_peerAddress = text;
            [w readFrom:connection];
            if (w->_session) w->_session->connected();
        } else if (state == nw_connection_state_waiting || state == nw_connection_state_failed) {
            NSString* reason = @"Could not connect";
            if (error) {
                CFErrorRef cf = nw_error_copy_cf_error(error);
                if (cf) {
                    reason = [@"Could not connect: " stringByAppendingString:((__bridge NSError*)cf).localizedDescription];
                    CFRelease(cf);
                }
            }
            [w appendStatus:reason];
            [w lost:reason];
        }
    });
    nw_connection_start(connection);
}
- (void)quitServer {
    _userClosed = true;
    [self cancelReconnect];
    if (_session) _session->quit();
}

// --- menu and toolbar actions
- (void)showConnectSheet:(const SavedServer*)preset {
    _sheet = [[CCConnectSheet alloc] initWithOwner:self];
    [_sheet present:self.window preset:preset];
}
- (IBAction)connectAction:(id)sender { [self showConnectSheet:nullptr]; }
- (IBAction)disconnectAction:(id)sender {
    _userClosed = true;
    _reconnectAttempt = 0;
    if (_reconnectTimer) { [self cancelReconnect]; [self appendStatus:@"Not connecting again"]; }
    if (_session) { _session->quit(); [self lost:@"Disconnected"]; }
}
- (comic_flood::Guard*)floodGuard { return &_flood; }
- (comic_script::Manager*)scriptManager { return _scripts.get(); }

// --- script menus (mIRC "menu" blocks)
- (void)addScriptItems:(const std::vector<comic_script::MenuItem>&)items to:(NSMenu*)menu {
    for (const auto& entry : items) {
        if (entry.separator) { [menu addItem:NSMenuItem.separatorItem]; continue; }
        NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:NS(entry.label) action:nil keyEquivalent:@""];
        if (entry.id == 0) {
            item.submenu = [[NSMenu alloc] initWithTitle:item.title];
            [self addScriptItems:entry.children to:item.submenu];
        } else {
            item.action = @selector(scriptMenuAction:);
            item.target = self;
            item.tag = entry.id;
        }
        [menu addItem:item];
    }
}
- (BOOL)fillMenu:(NSMenu*)menu kind:(const char*)kind selection:(const std::vector<std::string>&)selection {
    if (!_scripts) return NO;
    const auto items = _scripts->menu(kind, selection, _session ? _session->channel() : std::string());
    if (items.empty()) return NO;
    [self addScriptItems:items to:menu];
    return YES;
}
- (void)fillScriptCommands:(NSMenu*)menu {
    [menu removeAllItems];
    if (![self fillMenu:menu kind:"menubar" selection:std::vector<std::string>()])
        [menu addItem:[[NSMenuItem alloc] initWithTitle:@"(No script commands)" action:nil keyEquivalent:@""]];
}
- (void)menuNeedsUpdate:(NSMenu*)menu {
    if (menu != _members.menu) return;
    [menu removeAllItems];
    const NSInteger row = _members.clickedRow;
    if (row < 0 || size_t(row) >= _memberNames.size()) return;
    NSMenuItem* profile = [[NSMenuItem alloc] initWithTitle:@"Get Profile" action:@selector(getProfileAction:) keyEquivalent:@""];
    profile.target = self;
    profile.representedObject = NS(_memberNames[size_t(row)]);
    [menu addItem:profile];
    NSMenu* scripted = [[NSMenu alloc] initWithTitle:@""];
    if ([self fillMenu:scripted kind:"nicklist" selection:std::vector<std::string>(1, _memberNames[size_t(row)])]) {
        [menu addItem:NSMenuItem.separatorItem];
        for (NSMenuItem* item in [scripted.itemArray copy]) {
            [scripted removeItem:item];
            [menu addItem:item];
        }
    }
}
- (IBAction)getProfileAction:(id)sender {
    NSString* nick = [sender representedObject];
    if (!_session || ![nick isKindOfClass:NSString.class]) return;
    const bool own = [nick caseInsensitiveCompare:NS(_session->nick())] == NSOrderedSame;
    if (!_session->requestProfile(STD(nick)))
        [self appendRoom:[NSString stringWithFormat:@"Still waiting for %@'s profile", nick]];
    else if (!own)
        [self appendStatus:[NSString stringWithFormat:@"Asked %@ for their profile. Only Comic Chat users answer.", nick]];
}
// A line in the room's transcript, or the status view outside a room.
- (void)appendRoom:(NSString*)line {
    if (_session && !_session->channel().empty()) [self append:line to:_roomView];
    [self appendStatus:line];
}
// Tools > Your Profile: what others see when they ask for it ("# GetInfo").
- (IBAction)profileAction:(id)sender {
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = @"Your Profile";
    alert.informativeText = @"People see this when they choose Get Profile on you. Leave it empty for Comic Chat's usual line.";
    NSTextField* field = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 380, 24)];
    field.stringValue = [Defaults() stringForKey:@"profile"] ?: @"";
    field.placeholderString = NS(std::string(comic_data::default_profile));
    alert.accessoryView = field;
    [alert addButtonWithTitle:@"Save"];
    [alert addButtonWithTitle:@"Cancel"];
    alert.window.initialFirstResponder = field;
    [alert beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
        if (response != NSAlertFirstButtonReturn) return;
        // Trimmed to one line of at most max_profile bytes when it is sent.
        [Defaults() setObject:[field.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]
                       forKey:@"profile"];
    }];
}
// Room > Send Backdrop to Room: the original's operator backdrop sync.
- (IBAction)syncBackdropAction:(id)sender {
    if (!_session || _session->channel().empty()) { [self appendStatus:@"Join a room first"]; return; }
    const std::string backdrop = _engine->backdrop();
    if (_session->syncBackdrop(backdrop))
        [self appendRoom:NS("You gave " + _session->channel() + " the backdrop " + comic_data::backdrop_title(backdrop))];
    else
        [self appendRoom:@"Only room operators can set the room's backdrop"];
}
- (BOOL)validateMenuItem:(NSMenuItem*)item {
    // The original's backdrop sync is for room operators only.
    if (item.action == @selector(syncBackdropAction:)) return _session && _session->isOperator();
    if (item.action == @selector(getProfileAction:)) return _session && _session->registered();
    return YES;
}
- (IBAction)scriptMenuAction:(id)sender {
    if (_scripts) _scripts->runMenu(int([sender tag]));
}
- (void)presentSheetOf:(id)controller panel:(NSPanel*)panel {
    if (self.sheetController || self.window.attachedSheet) return;
    self.sheetController = controller;
    __weak CCChatWindow* weakSelf = self;
    [self.window beginSheet:panel completionHandler:^(NSModalResponse) { weakSelf.sheetController = nil; }];
}
- (IBAction)floodAction:(id)sender {
    CCFloodPanel* sheet = [[CCFloodPanel alloc] initWithOwner:self];
    [self presentSheetOf:sheet panel:sheet.panel];
}
- (IBAction)scriptsAction:(id)sender {
    if (!_scripts) return;
    CCScriptsPanel* sheet = [[CCScriptsPanel alloc] initWithOwner:self];
    [self presentSheetOf:sheet panel:sheet.panel];
}
- (IBAction)joinAction:(id)sender {
    if (!_session || !_session->registered()) { [self appendStatus:@"Connect to a server first"]; return; }
    _input.stringValue = @"/join #";
    [self.window makeFirstResponder:_input];
    _input.currentEditor.selectedRange = NSMakeRange(_input.stringValue.length, 0);
}
- (IBAction)leaveAction:(id)sender { if (_session) _session->part(); }
- (void)setTextMode:(bool)on {
    _textMode = on;
    _textScroll.hidden = !on;
    _pageScroll.hidden = on;
    _modeGroup.selectedIndex = on ? 1 : 0;
    [self showRoom];
    _pageDirty = true;
}
- (IBAction)comicAction:(id)sender { [self setTextMode:false]; }
- (IBAction)textAction:(id)sender { [self setTextMode:true]; }
- (IBAction)statusTabAction:(id)sender { [self showStatus]; }
- (IBAction)roomTabAction:(id)sender { [self showRoom]; }
- (IBAction)favoriteAction:(id)sender {
    if (!_session || !_session->registered()) return;
    auto list = LoadServers(@"favorites");
    SavedServer favorite = _server;
    favorite.channel = _session->channel();
    list.push_back(favorite);
    SaveServers(list, @"favorites");
    [self appendStatus:[NSString stringWithFormat:@"Added %@ to your favorites", NS(favorite.channel.empty() ? favorite.host : favorite.channel)]];
}
- (IBAction)openFavoritesAction:(id)sender {
    auto list = LoadServers(@"favorites");
    [self showConnectSheet:list.empty() ? nullptr : &list.back()];
}
- (void)choose:(NSString*)title from:(const std::vector<std::string>&)choices current:(const std::string&)current
          then:(void (^)(NSString*))apply {
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = title;
    NSPopUpButton* popup = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 0, 260, 26) pullsDown:NO];
    for (const auto& choice : choices) [popup addItemWithTitle:NS(choice)];
    if (!current.empty()) [popup selectItemWithTitle:NS(current)];
    alert.accessoryView = popup;
    [alert addButtonWithTitle:@"Choose"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
        if (response == NSAlertFirstButtonReturn && popup.titleOfSelectedItem) apply(popup.titleOfSelectedItem);
    }];
}
- (IBAction)characterAction:(id)sender {
    __weak CCChatWindow* weakSelf = self;
    [self choose:@"Choose a character" from:_engine->avatars() current:_engine->localAvatar() then:^(NSString* name) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        const std::string chosen = STD(name);
        [w forEachEngine:^(ComicEngine& art) { art.selectLocalAvatar(chosen); }];
        if (w->_session) w->_session->announceCharacter();
        [Defaults() setObject:name forKey:@"character"];
        w->_pageDirty = true;
        [w refreshMembers];
    }];
}
- (IBAction)backdropAction:(id)sender {
    __weak CCChatWindow* weakSelf = self;
    [self choose:@"Choose a backdrop" from:_engine->backdrops() current:_engine->backdrop() then:^(NSString* name) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        const std::string chosen = STD(name);
        [w forEachEngine:^(ComicEngine& art) { art.setBackdrop(chosen); }];
        w->_pageDirty = true;
    }];
}
- (void)setBubbles:(int)style { _bubbles = style; [self forEachEngine:^(ComicEngine& art) { art.setBubbleStyle(style); }]; }
- (void)setPanelColumns:(int)columns { _panelColumns = columns; [self forEachEngine:^(ComicEngine& art) { art.setPanelColumns(columns); }]; }
- (void)setPanelSize:(int)size { _panelSize = size; [self forEachEngine:^(ComicEngine& art) { art.setPanelSize(size); }]; }

// --- self test: screenshots of each view, then quit
- (void)snapshot:(NSString*)name of:(NSWindow*)window {
    NSView* frame = window.contentView.superview ?: window.contentView;
    [frame layoutSubtreeIfNeeded];
    NSBitmapImageRep* rep = [frame bitmapImageRepForCachingDisplayInRect:frame.bounds];
    [frame cacheDisplayInRect:frame.bounds toBitmapImageRep:rep];
    NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    [png writeToFile:[gSelfTestDir stringByAppendingPathComponent:name] atomically:YES];
}
- (void)selfTest {
    __block int step = 0;
    __weak CCChatWindow* weakSelf = self;
    [NSTimer scheduledTimerWithTimeInterval:1.5 repeats:YES block:^(NSTimer* timer) {
        CCChatWindow* w = weakSelf;
        if (!w) { [timer invalidate]; return; }
        switch (step++) {
        case 0: [w snapshot:@"mac-room.png" of:w.window]; [w setBubbles:1]; break;
        case 1: [w snapshot:@"mac-rounded.png" of:w.window]; [w setBubbles:0]; [w setPanelColumns:3]; break;
        case 2: [w snapshot:@"mac-three-per-row.png" of:w.window]; [w setPanelColumns:0]; [w setTextMode:true]; break;
        case 3: [w snapshot:@"mac-text.png" of:w.window]; [w setTextMode:false]; [w setBubbles:0]; ApplyTheme(@"dark"); break;
        case 4: [w snapshot:@"mac-dark.png" of:w.window]; ApplyTheme(@"light"); [w statusTabAction:nil]; break;
        case 5: [w snapshot:@"mac-status.png" of:w.window]; [w connectAction:nil]; break;
        case 6:
            if (NSWindow* sheet = w.window.attachedSheet) {
                [w snapshot:@"mac-connect.png" of:sheet];
                [w.window endSheet:sheet];
            }
            [NSApp sendAction:NSSelectorFromString(@"showSettings:") to:nil from:nil];
            break;
        case 7:
            if (gSettings) {
                [w snapshot:@"mac-settings.png" of:gSettings];
                ((NSTabViewController*)gSettings.contentViewController).selectedTabViewItemIndex = 1;
            }
            break;
        case 8: if (gSettings) [w snapshot:@"mac-settings-comics.png" of:gSettings]; break;
        default:
            [timer invalidate];
            printf("self-test screenshots written to %s\n", gSelfTestDir.UTF8String);
            fflush(stdout);
            [Defaults() removePersistentDomainForName:@"io.github.comic-chat.mac.selftest"];
            [NSApp terminate:nil];
        }
    }];
}
@end

// ---------------------------------------------------------------- application
@interface CCAppDelegate : NSObject <NSApplicationDelegate, NSMenuDelegate>
@end

static NSMenuItem* Chosen(id sender) {
    return [sender isKindOfClass:NSPopUpButton.class] ? [(NSPopUpButton*)sender selectedItem] : (NSMenuItem*)sender;
}

@implementation CCAppDelegate
- (void)menuNeedsUpdate:(NSMenu*)menu {
    CCChatWindow* window = [self active];
    if (window) { [window fillScriptCommands:menu]; return; }
    [menu removeAllItems];
    [menu addItem:[[NSMenuItem alloc] initWithTitle:@"(No script commands)" action:nil keyEquivalent:@""]];
}
- (CCChatWindow*)active {
    for (CCChatWindow* w in gWindows)
        if (w.window.isKeyWindow || w.window.isMainWindow) return w;
    return gWindows.lastObject;
}
- (NSMenuItem*)item:(NSString*)title action:(SEL)action key:(NSString*)key {
    NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:key ?: @""];
    return item;
}
- (NSMenu*)menu:(NSString*)title items:(NSArray<NSMenuItem*>*)items {
    NSMenu* menu = [[NSMenu alloc] initWithTitle:title];
    for (NSMenuItem* item in items) [menu addItem:item];
    return menu;
}
- (void)buildMenu {
    NSMenu* bar = [[NSMenu alloc] init];
    auto top = [&](NSMenu* menu) {
        NSMenuItem* holder = [[NSMenuItem alloc] init];
        holder.submenu = menu;
        [bar addItem:holder];
    };
    top([self menu:@"Comic Chat" items:@[
        [self item:@"About Comic Chat" action:@selector(about:) key:nil], NSMenuItem.separatorItem,
        [self item:@"Settings…" action:@selector(showSettings:) key:@","], NSMenuItem.separatorItem,
        [self item:@"Hide Comic Chat" action:@selector(hide:) key:@"h"], NSMenuItem.separatorItem,
        [self item:@"Quit Comic Chat" action:@selector(terminate:) key:@"q"]]]);
    top([self menu:@"File" items:@[
        [self item:@"New Connection" action:@selector(newWindow:) key:@"n"],
        [self item:@"Connect…" action:@selector(connectAction:) key:@"k"],
        [self item:@"Disconnect" action:@selector(disconnectAction:) key:nil], NSMenuItem.separatorItem,
        [self item:@"Close" action:@selector(performClose:) key:@"w"]]]);
    top([self menu:@"Edit" items:@[
        [self item:@"Undo" action:@selector(undo:) key:@"z"], [self item:@"Redo" action:@selector(redo:) key:@"Z"],
        NSMenuItem.separatorItem,
        [self item:@"Cut" action:@selector(cut:) key:@"x"], [self item:@"Copy" action:@selector(copy:) key:@"c"],
        [self item:@"Paste" action:@selector(paste:) key:@"v"], [self item:@"Select All" action:@selector(selectAll:) key:@"a"]]]);
    NSMutableArray* themes = [NSMutableArray array];
    for (NSArray* t in @[@[@"Match System", @"system"], @[@"Light", @"light"], @[@"Dark", @"dark"]]) {
        NSMenuItem* item = [self item:t[0] action:@selector(theme:) key:nil];
        item.representedObject = t[1];
        [themes addObject:item];
    }
    NSMutableArray* bubbles = [NSMutableArray array];
    NSArray* bubbleNames = @[@"Classic", @"Rounded", @"Square", @"Soft"];
    for (NSInteger i = 0; i < 4; ++i) {
        NSMenuItem* item = [self item:bubbleNames[i] action:@selector(bubbles:) key:nil];
        item.tag = i;
        [bubbles addObject:item];
    }
    NSMenuItem* themeItem = [self item:@"Theme" action:nil key:nil];
    themeItem.submenu = [self menu:@"Theme" items:themes];
    NSMenuItem* bubbleItem = [self item:@"Chat Bubbles" action:nil key:nil];
    bubbleItem.submenu = [self menu:@"Chat Bubbles" items:bubbles];
    NSMutableArray* columns = [NSMutableArray array];
    for (NSInteger i = 0; i <= 6; ++i) {
        NSMenuItem* item = [self item:i == 0 ? @"Automatic (fit the window)" : [NSString stringWithFormat:@"%ld per row", (long)i]
                               action:@selector(panelColumns:) key:nil];
        item.tag = i;
        [columns addObject:item];
        if (i == 0) [columns addObject:NSMenuItem.separatorItem];
    }
    [columns addObject:NSMenuItem.separatorItem];
    NSArray* sizeNames = @[@"Small Panels (more per row)", @"Classic Panels", @"Large Panels (fewer per row)"];
    for (NSInteger i = 0; i < 3; ++i) {
        NSMenuItem* item = [self item:sizeNames[i] action:@selector(panelSize:) key:nil];
        item.tag = i;
        item.toolTip = @"How small a panel may get when the row count is automatic";
        [columns addObject:item];
    }
    NSMenuItem* columnItem = [self item:@"Panels per Row" action:nil key:nil];
    columnItem.submenu = [self menu:@"Panels per Row" items:columns];
    NSMenuItem* comic = [self item:@"Comic Strip" action:@selector(comicAction:) key:@"C"];
    NSMenuItem* text = [self item:@"Plain Text" action:@selector(textAction:) key:@"T"];
    NSMenuItem* sidebar = [self item:@"Toggle Sidebar" action:@selector(toggleSidebar:) key:@"s"];
    sidebar.keyEquivalentModifierMask = NSEventModifierFlagControl | NSEventModifierFlagCommand;
    NSMutableArray* panes = [NSMutableArray arrayWithObject:sidebar];
    if (@available(macOS 14.0, *)) {
        NSMenuItem* inspector = [self item:@"Toggle Inspector" action:@selector(toggleInspector:) key:@"i"];
        inspector.keyEquivalentModifierMask = NSEventModifierFlagControl | NSEventModifierFlagCommand;
        [panes addObject:inspector];
    }
    [panes addObject:NSMenuItem.separatorItem];
    top([self menu:@"View" items:[panes arrayByAddingObjectsFromArray:@[comic, text, NSMenuItem.separatorItem, themeItem, bubbleItem, columnItem,
        [self item:@"Choose Character…" action:@selector(characterAction:) key:nil],
        [self item:@"Choose Backdrop…" action:@selector(backdropAction:) key:nil]]]]);
    top([self menu:@"Room" items:@[
        [self item:@"Join Room…" action:@selector(joinAction:) key:@"j"],
        [self item:@"Leave Room" action:@selector(leaveAction:) key:nil], NSMenuItem.separatorItem,
        [self item:@"Send Backdrop to Room" action:@selector(syncBackdropAction:) key:nil], NSMenuItem.separatorItem,
        [self item:@"Room Call…" action:@selector(roomCallAction:) key:nil]]]);
    NSMenuItem* commandsItem = [self item:@"Script Commands" action:nil key:nil];
    commandsItem.submenu = [[NSMenu alloc] initWithTitle:@"Script Commands"];
    commandsItem.submenu.delegate = self;  // the scripts' menubar menu, as it opens
    top([self menu:@"Tools" items:@[
        [self item:@"Your Profile…" action:@selector(profileAction:) key:nil], NSMenuItem.separatorItem,
        [self item:@"Flood Protection…" action:@selector(floodAction:) key:nil],
        [self item:@"Scripts…" action:@selector(scriptsAction:) key:nil], commandsItem]]);
    top([self menu:@"Favorites" items:@[
        [self item:@"Add to Favorites" action:@selector(favoriteAction:) key:@"d"],
        [self item:@"Open Favorites…" action:@selector(openFavoritesAction:) key:nil]]]);
    NSMenu* window = [self menu:@"Window" items:@[
        [self item:@"Status" action:@selector(statusTabAction:) key:@"1"],
        [self item:@"Room" action:@selector(roomTabAction:) key:@"2"], NSMenuItem.separatorItem,
        [self item:@"Minimize" action:@selector(performMiniaturize:) key:@"m"]]];
    top(window);
    NSApp.windowsMenu = window;
    top([self menu:@"Help" items:@[[self item:@"Comic Chat Help" action:@selector(about:) key:@"?"]]]);
    NSApp.mainMenu = bar;
}
- (void)applicationDidFinishLaunching:(NSNotification*)note {
    gWindows = [NSMutableArray array];
    [self buildMenu];
    ApplyTheme([Defaults() stringForKey:@"theme"] ?: @"system");
    {
        ComicEngine art(gArgv0);
        if (NSImage* icon = ImageOf(art.appIcon(512))) NSApp.applicationIconImage = icon;
    }
    CCChatWindow* first = [[CCChatWindow alloc] init];
    [first showWindow:nil];
    [NSApp activateIgnoringOtherApps:YES];
    if (gSelfTestDir) {
        SavedServer fixture{"Fixture", STD(gSelfTestHost), gSelfTestPort, false, "#root", false};
        [first connectTo:fixture nick:"Inkwell"];
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 6 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{ [first selfTest]; });
    } else {
        [first showConnectSheet:nullptr];
    }
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)app { return YES; }
- (void)applicationWillTerminate:(NSNotification*)note {
    for (CCChatWindow* w in gWindows) [w quitServer];
}
- (IBAction)newWindow:(id)sender {
    CCChatWindow* w = [[CCChatWindow alloc] init];
    NSPoint origin = self.active.window.frame.origin;
    [w.window setFrameOrigin:NSMakePoint(origin.x + 28, origin.y - 28)];
    [w showWindow:nil];
    [w showConnectSheet:nullptr];
}
- (IBAction)theme:(id)sender {
    NSMenuItem* chosen = Chosen(sender);
    [Defaults() setObject:chosen.representedObject forKey:@"theme"];
    ApplyTheme(chosen.representedObject);
}
- (IBAction)bubbles:(id)sender {
    const NSInteger tag = Chosen(sender).tag;
    [Defaults() setInteger:tag forKey:@"bubbles"];
    for (CCChatWindow* w in gWindows) [w setBubbles:int(tag)];
}
- (IBAction)panelColumns:(id)sender {
    const NSInteger tag = Chosen(sender).tag;
    [Defaults() setInteger:tag forKey:@"panelColumns"];
    for (CCChatWindow* w in gWindows) [w setPanelColumns:int(tag)];
}
- (IBAction)panelSize:(id)sender {
    const NSInteger tag = Chosen(sender).tag;
    [Defaults() setInteger:tag forKey:@"panelSize"];
    for (CCChatWindow* w in gWindows) [w setPanelSize:int(tag)];
}

// --- Settings window (Comic Chat > Settings…, Command-comma)
- (NSPopUpButton*)popup:(NSArray<NSString*>*)titles values:(NSArray*)values action:(SEL)action selected:(id)current {
    NSPopUpButton* popup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    popup.autoenablesItems = NO;
    for (NSUInteger i = 0; i < titles.count; ++i) {
        [popup addItemWithTitle:titles[i]];
        NSMenuItem* item = popup.lastItem;
        if ([values[i] isKindOfClass:NSString.class]) item.representedObject = values[i];
        else item.tag = [values[i] integerValue];
        if ([values[i] isEqual:current]) [popup selectItem:item];
    }
    popup.target = self;
    popup.action = action;
    return popup;
}
- (NSViewController*)settingsPane:(NSArray<NSArray*>*)rows note:(NSString*)note {
    NSMutableArray* cells = [NSMutableArray array];
    for (NSArray* row in rows) {
        NSTextField* label = [NSTextField labelWithString:row[0]];
        label.alignment = NSTextAlignmentRight;
        [cells addObject:@[label, row[1]]];
    }
    NSGridView* grid = [NSGridView gridViewWithViews:cells];
    grid.rowSpacing = 10;
    grid.columnSpacing = 8;
    [grid columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
    grid.rowAlignment = NSGridRowAlignmentFirstBaseline;
    NSTextField* hint = [NSTextField wrappingLabelWithString:note];
    hint.font = [NSFont systemFontOfSize:11];
    hint.textColor = NSColor.secondaryLabelColor;
    NSView* view = [[NSView alloc] init];
    for (NSView* v in @[grid, hint]) {
        v.translatesAutoresizingMaskIntoConstraints = NO;
        [view addSubview:v];
    }
    [NSLayoutConstraint activateConstraints:@[
        [view.widthAnchor constraintEqualToConstant:460],
        [grid.topAnchor constraintEqualToAnchor:view.topAnchor constant:22],
        [grid.centerXAnchor constraintEqualToAnchor:view.centerXAnchor],
        [hint.topAnchor constraintEqualToAnchor:grid.bottomAnchor constant:14],
        [hint.leadingAnchor constraintEqualToAnchor:view.leadingAnchor constant:40],
        [hint.trailingAnchor constraintEqualToAnchor:view.trailingAnchor constant:-40],
        [hint.bottomAnchor constraintEqualToAnchor:view.bottomAnchor constant:-22]]];
    // Size each pane to its contents; the window follows the selected pane.
    [grid setContentHuggingPriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationVertical];
    [view layoutSubtreeIfNeeded];
    NSViewController* controller = Pane(view);
    controller.preferredContentSize = view.fittingSize;
    return controller;
}
- (IBAction)showSettings:(id)sender {
    // Rebuilt when it opens, so the choices match changes made from the menus.
    if (gSettings && !gSettings.visible) gSettings = nil;
    if (!gSettings) {
        NSUserDefaults* d = Defaults();
        NSViewController* look = [self settingsPane:@[
            @[@"Appearance:", [self popup:@[@"Match System", @"Light", @"Dark"] values:@[@"system", @"light", @"dark"]
                                   action:@selector(theme:) selected:[d stringForKey:@"theme"] ?: @"system"]],
            @[@"Chat bubbles:", [self popup:@[@"Classic", @"Rounded", @"Square", @"Soft"] values:@[@0, @1, @2, @3]
                                     action:@selector(bubbles:) selected:@([d integerForKey:@"bubbles"])]]]
            note:@"Classic bubbles are the 1996 shapes; the others are drawn with the remastered art."];
        NSViewController* comics = [self settingsPane:@[
            @[@"Panels per row:", [self popup:@[@"Automatic (fit the window)", @"1", @"2", @"3", @"4", @"5", @"6"]
                                       values:@[@0, @1, @2, @3, @4, @5, @6] action:@selector(panelColumns:)
                                     selected:@([d integerForKey:@"panelColumns"])]],
            @[@"Panel size:", [self popup:@[@"Small (more per row)", @"Classic", @"Large (fewer per row)"] values:@[@0, @1, @2]
                                   action:@selector(panelSize:)
                                 selected:@([d objectForKey:@"panelSize"] ? [d integerForKey:@"panelSize"] : 1)]]]
            note:@"Automatic fits as many whole panels across the page as the window allows; the panel size sets how small they may get."];
        NSTabViewController* tabs = [[NSTabViewController alloc] init];
        tabs.tabStyle = NSTabViewControllerTabStyleToolbar;
        NSArray* specs = @[@[look, @"General", @"gearshape"], @[comics, @"Comics", @"square.grid.3x2"]];
        for (NSArray* spec in specs) {
            ((NSViewController*)spec[0]).title = spec[1];  // the window shows the pane's name
            NSTabViewItem* item = [NSTabViewItem tabViewItemWithViewController:spec[0]];
            item.label = spec[1];
            item.image = [NSImage imageWithSystemSymbolName:spec[2] accessibilityDescription:spec[1]];
            [tabs addTabViewItem:item];
        }
        gSettings = [NSWindow windowWithContentViewController:tabs];
        gSettings.styleMask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable;
        gSettings.title = @"Settings";
        gSettings.releasedWhenClosed = NO;
        [gSettings center];
    }
    [gSettings makeKeyAndOrderFront:nil];
}
- (BOOL)validateMenuItem:(NSMenuItem*)item {
    if (item.action == @selector(panelColumns:)) item.state = [Defaults() integerForKey:@"panelColumns"] == item.tag;
    if (item.action == @selector(panelSize:))
        item.state = ([Defaults() objectForKey:@"panelSize"] ? [Defaults() integerForKey:@"panelSize"] : 1) == item.tag;
    if (item.action == @selector(theme:))
        item.state = [([Defaults() stringForKey:@"theme"] ?: @"system") isEqualToString:item.representedObject];
    if (item.action == @selector(bubbles:)) item.state = [Defaults() integerForKey:@"bubbles"] == item.tag;
    return YES;
}
- (IBAction)about:(id)sender {
    [NSApp orderFrontStandardAboutPanelWithOptions:@{
        NSAboutPanelOptionApplicationName: @COMIC_CHAT_PRODUCT,
        NSAboutPanelOptionApplicationVersion: @COMIC_CHAT_VERSION,
        NSAboutPanelOptionCredits: AboutCredits(),
    }];
}
@end

int main(int argc, const char* argv[]) {
    @autoreleasepool {
        gArgv0 = argv[0];
        // Comic Chat --self-test DIR HOST PORT: connect to a local fixture,
        // save screenshots of each view and quit.
        if (argc == 5 && std::string(argv[1]) == "--self-test") {
            gSelfTestDir = [NSString stringWithUTF8String:argv[2]];
            gSelfTestHost = [NSString stringWithUTF8String:argv[3]];
            gSelfTestPort = std::atoi(argv[4]);
        }
        NSApplication* app = NSApplication.sharedApplication;
        app.activationPolicy = NSApplicationActivationPolicyRegular;
        CCAppDelegate* delegate = [[CCAppDelegate alloc] init];
        app.delegate = delegate;
        [app run];
    }
    return 0;
}
