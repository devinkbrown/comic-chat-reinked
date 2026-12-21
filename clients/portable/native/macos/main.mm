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
#include "../protected_bridge.h"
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

#include <map>
#include "classic_ui.h"
#include "room_list.h"
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include "mac_transcript.h"
#include "mac_dialogs.h"
#include "mac_protected.h"
#include "mac_art_picker.h"
#include "mac_script_dialog.h"
static NSMenuItem* gCallMenuItem = nil;
static NSMenuItem* gCallMenuSep = nil;
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include "../../../windows/comic_wire.h"
#include "../../portable_help.h"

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
        if ([item[@"certificate"] isKindOfClass:NSString.class]) s.certificate = STD(item[@"certificate"]);
        if ([item[@"pin"] isKindOfClass:NSString.class]) s.pin = STD(item[@"pin"]);
        if ([item[@"mechanism"] isKindOfClass:NSString.class]) s.mechanism = STD(item[@"mechanism"]);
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
                          @"account": NS(s.account), @"certificate": NS(s.certificate),
                          @"pin": NS(s.pin), @"mechanism": NS(s.mechanism)}];  // never the password
    [Defaults() setObject:list forKey:key];
}

// ---------------------------------------------------------------- pictures
static NSImage* ImageOf(const Image& image) {
    if (image.empty()) return nil;
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    // Premultiplied ARGB in native (little-endian) order: BGRA in memory.
    CGContextRef context = CGBitmapContextCreate(const_cast<std::uint32_t*>(image.pixels.data()), size_t(image.width),
        size_t(image.height), 8, size_t(image.width) * 4, space,
        uint32_t(kCGImageAlphaPremultipliedFirst) | uint32_t(kCGBitmapByteOrder32Little));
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

@interface CCChatWindow : NSWindowController <NSWindowDelegate, NSTextFieldDelegate, NSMenuDelegate>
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
- (void)applyTextTheme;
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
- (void)mouseDragged:(NSEvent*)event { [self mouseDown:event]; }
@end

static NSMutableArray<CCChatWindow*>* gWindows;
static NSWindow* gSettings;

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
@property(nonatomic, strong) NSTextField *host, *port, *nick, *realName, *ident, *room, *account, *certificate, *pin;
@property(nonatomic, strong) NSSecureTextField* password;
@property(nonatomic, strong) NSButton *tls, *insecure, *externalAuth, *browseCert;
@property(nonatomic, weak) CCChatWindow* owner;
@end

@implementation CCConnectSheet {
    std::vector<SavedServer> _servers;
}
- (instancetype)initWithOwner:(CCChatWindow*)owner {
    if (!(self = [super init])) return nil;
    _owner = owner;
    _servers = LoadServers();
    _panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 540, 560)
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
    _realName = [NSTextField textFieldWithString:[Defaults() stringForKey:@"realName"] ?: @""];
    _realName.placeholderString = @COMIC_CHAT_PRODUCT;
    _ident = [NSTextField textFieldWithString:[Defaults() stringForKey:@"ident"] ?: @""];
    _ident.placeholderString = @"Leave empty to use your nickname";
    _room = [NSTextField textFieldWithString:@""];
    _room.placeholderString = @"Leave empty to just connect";
    // Account sign-in: the account is saved with the server, the password never.
    _account = [NSTextField textFieldWithString:@""];
    _account.placeholderString = @"Leave empty to connect without an account";
    _password = [[NSSecureTextField alloc] init];
    _tls = [NSButton checkboxWithTitle:@"Use TLS encryption (post-quantum when the server offers it)" target:self action:@selector(tlsChanged:)];
    _tls.state = NSControlStateValueOn;
    _insecure = [NSButton checkboxWithTitle:@"Accept an invalid server certificate (not verified)" target:nil action:nil];
    _certificate = [NSTextField textFieldWithString:@""];
    _certificate.placeholderString = @"Client certificate PEM path (optional)";
    _browseCert = [NSButton buttonWithTitle:@"Browse…" target:self action:@selector(browseCertificate:)];
    NSStackView* certRow = [NSStackView stackViewWithViews:@[_certificate, _browseCert]];
    certRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    certRow.spacing = 6;
    [_certificate setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    _externalAuth = [NSButton checkboxWithTitle:@"Sign in with client certificate (SASL EXTERNAL)" target:self action:@selector(externalChanged:)];
    _pin = [NSTextField textFieldWithString:@""];
    _pin.placeholderString = @"SHA-256 fingerprint (optional)";
    auto label = [](NSString* text) {
        NSTextField* l = [NSTextField labelWithString:text];
        l.alignment = NSTextAlignmentRight;
        return l;
    };
    NSGridView* grid = [NSGridView gridViewWithViews:@[
        @[label(@"Server:"), _host], @[label(@"Port:"), _port], @[label(@"Nickname:"), _nick],
        @[label(@"Full name:"), _realName], @[label(@"Ident:"), _ident],
        @[label(@"Go to room:"), _room], @[NSGridCell.emptyContentView, _tls], @[NSGridCell.emptyContentView, _insecure],
        @[label(@"Account:"), _account], @[label(@"Password:"), _password],
        @[label(@"Client cert:"), certRow], @[NSGridCell.emptyContentView, _externalAuth],
        @[label(@"Pinned SHA-256:"), _pin]]];
    grid.rowSpacing = 8;
    grid.columnSpacing = 10;
    [grid columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
    [_port.widthAnchor constraintEqualToConstant:80].active = YES;
    [grid cellForView:_port].xPlacement = NSGridCellPlacementLeading;

    NSButton* cancel = [NSButton buttonWithTitle:@"Cancel" target:self action:@selector(cancel:)];
    cancel.keyEquivalent = @"\033";
    NSButton* connect = [NSButton buttonWithTitle:@"Connect" target:self action:@selector(connect:)];
    connect.keyEquivalent = @"\r";
    // A spring first, so the pair sits at the right as in every Mac dialog.
    NSView* spring = [[NSView alloc] init];
    [spring setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView* buttons = [NSStackView stackViewWithViews:@[spring, cancel, connect]];
    buttons.distribution = NSStackViewDistributionFill;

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
    [buttons.widthAnchor constraintEqualToAnchor:stack.widthAnchor constant:-40].active = YES;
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
    _certificate.stringValue = NS(s.certificate);
    _pin.stringValue = NS(s.pin);
    _externalAuth.state = s.mechanism == "EXTERNAL" ? NSControlStateValueOn : NSControlStateValueOff;
    _certificate.enabled = _browseCert.enabled = _externalAuth.enabled = _pin.enabled = s.tls;
    _password.enabled = _externalAuth.state != NSControlStateValueOn;
}
- (SavedServer)current {
    SavedServer s;
    s.host = STD([_host.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet]);
    s.port = _port.intValue > 0 && _port.intValue < 65536 ? _port.intValue : 6697;
    s.tls = _tls.state == NSControlStateValueOn;
    s.insecure = s.tls && _insecure.state == NSControlStateValueOn;
    s.channel = STD(_room.stringValue);
    s.account = STD([_account.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet]);
    s.certificate = s.tls ? STD([_certificate.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet]) : std::string();
    s.pin = s.tls ? STD([_pin.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet]) : std::string();
    s.mechanism = s.tls && _externalAuth.state == NSControlStateValueOn ? "EXTERNAL" : "";
    for (const auto& saved : _servers)
        if (saved.host == s.host) s.network = saved.network;
    return s;
}
- (void)browseCertificate:(id)sender {
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.canChooseDirectories = NO;
    panel.allowsMultipleSelection = NO;
    panel.allowedContentTypes = @[[UTType typeWithFilenameExtension:@"pem"] ?: UTTypeData,
                                  [UTType typeWithFilenameExtension:@"crt"] ?: UTTypeData, UTTypeData];
    [panel beginSheetModalForWindow:_panel completionHandler:^(NSModalResponse response) {
        if (response == NSModalResponseOK && panel.URL.path) self->_certificate.stringValue = panel.URL.path;
    }];
}
- (void)externalChanged:(id)sender {
    _password.enabled = _externalAuth.state != NSControlStateValueOn;
}
- (void)tlsChanged:(id)sender {
    const bool on = _tls.state == NSControlStateValueOn;
    _insecure.enabled = _certificate.enabled = _browseCert.enabled = _externalAuth.enabled = _pin.enabled = on;
    _password.enabled = !on || _externalAuth.state != NSControlStateValueOn;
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
    if (!chosen.pin.empty() && parseFingerprint(chosen.pin).empty()) {
        NSAlert* alert = [[NSAlert alloc] init];
        alert.messageText = @"Invalid Certificate Fingerprint";
        alert.informativeText = @"Enter 64 hexadecimal digits for the server certificate's SHA-256 fingerprint (colons allowed), or leave it blank.";
        [alert beginSheetModalForWindow:_panel completionHandler:^(NSModalResponse) {}];
        [_panel makeFirstResponder:_pin];
        return;
    }
    if (chosen.mechanism == "EXTERNAL" && chosen.certificate.empty()) {
        [_panel makeFirstResponder:_certificate];
        return;
    }
    std::string secret = STD(_password.stringValue);
    if (chosen.mechanism != "EXTERNAL" && !chosen.account.empty() && secret.empty()) {
        [_panel makeFirstResponder:_password];
        return;
    }
    _password.stringValue = @"";
    [Defaults() setObject:nick forKey:@"nick"];
    NSString* realName = [_realName.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    NSString* ident = [_ident.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    [Defaults() setObject:realName forKey:@"realName"];
    [Defaults() setObject:ident forKey:@"ident"];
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
    NSButton *_permSockets, *_permRun, *_permDll;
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
    _permSockets = [NSButton checkboxWithTitle:@"Allow outbound sockets (/sock*)" target:self action:@selector(permissionChanged:)];
    _permRun = [NSButton checkboxWithTitle:@"Allow external programs (/run)" target:self action:@selector(permissionChanged:)];
    _permDll = [NSButton checkboxWithTitle:@"Allow native plugins ($dll)" target:self action:@selector(permissionChanged:)];
    const auto perms = scripts ? scripts->permissions() : comic_script::ScriptPermissions{};
    _permSockets.state = perms.sockets ? NSControlStateValueOn : NSControlStateValueOff;
    _permRun.state = perms.run ? NSControlStateValueOn : NSControlStateValueOff;
    _permDll.state = perms.nativePlugins ? NSControlStateValueOn : NSControlStateValueOff;
    NSStackView* permsRow = [NSStackView stackViewWithViews:@[_permSockets, _permRun, _permDll]];
    permsRow.spacing = 14;
    NSStackView* content = PaddedStack(@[top, where, SectionLabel(@"PERMISSIONS"), permsRow, SectionLabel(@"WHAT SCRIPTS PRINTED AND REPORTED"), logScroll, closeRow]);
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
- (void)permissionChanged:(NSButton*)sender {
    if (!self.manager) return;
    if (sender == _permSockets) self.manager->setPermission("sockets", sender.state == NSControlStateValueOn);
    else if (sender == _permRun) self.manager->setPermission("run", sender.state == NSControlStateValueOn);
    else if (sender == _permDll) self.manager->setPermission("dll", sender.state == NSControlStateValueOn);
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
    [self tableViewSelectionDidChange:[NSNotification notificationWithName:NSTableViewSelectionDidChangeNotification object:_table]];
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
// A private conversation, in its own tab.
struct MacQuery {
    std::string nick;
    CCTranscript* log = [[CCTranscript alloc] init];
    bool unread = false;
};

struct MacRoom {
    std::string name;
    std::unique_ptr<ComicEngine> engine;
    CCTranscript* log = [[CCTranscript alloc] init];
    std::string topic, topicBy;
    bool unread = false;
};

static void CCApplyNames(ComicEngine& art) {
    NSUserDefaults* d = Defaults();
    art.setNames(int([d integerForKey:@"namePlace"]),
                 [d objectForKey:@"nameColour"] ? [d boolForKey:@"nameColour"] : YES, [d boolForKey:@"nameTime"]);
}

static void CCRedrawAll(NSView* view) {
    view.needsDisplay = YES;
    for (NSView* child in view.subviews) CCRedrawAll(child);
}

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
    CCRootView* _root;
    CCRoomList* _roomList;
    CCMemberGrid* _memberGrid;
    CCBodyCam* _bodyCam;
    CCSayBar* _sayBar;
    CCFlatButton *_comicTool, *_textTool, *_awayTool, *_favoriteTool, *_callTool;
    CCPanelView *_callSeparator;
    std::vector<std::string> _history;  // what you sent, for the up and down keys
    size_t _historyAt;
    bool _away;
    std::map<std::string, std::string> _menuIgnores;  // nick to the mask ignored
    NSView* _roomPane;
    bool _showingStatus;
    NSScrollView *_pageScroll, *_textScroll, *_statusScroll;
    CCFlippedView* _pageHolder;
    NSImageView* _page;
    NSTextView *_statusView, *_roomView;
    CCTranscript* _statusLog;
    CCTopicPane* _topicPane;
    NSInteger _memberStyle;  // 0 icons, 1 names, 2 hidden
    CCRoomProperties* _roomProperties;
    std::vector<std::unique_ptr<MacQuery>> _queries;
    NSInteger _query;  // the query in front, or -1
    CCNotifications* _notifications;
    CCFlatButton* _queryTool;
    NSMutableSet<NSString*>* _online;  // watched people who are on
    // Room > Create Room: what to set once you are in it.
    std::string _createRoom, _createTopic, _createModes;
    NSTextField* _input;
    NSImageView* _preview;
    CCWheelView* _wheel;
    NSTextField *_statusLabel, *_tlsLabel, *_countLabel, *_lagLabel;
    NSTimer* _timer;
    NSTimer* _statusResetTimer;
    BOOL _hoveringHint;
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
    // Protected Onyx rooms (end-to-end encryption).
    std::unique_ptr<ProtectedBridge> _protected;
    CCProtectedFormPanel* _protectedRoomPanel;
    CCProtectedFormPanel* _protectedDevicesPanel;
    CCProtectedConversationWindow* _protectedConversation;
    CCArtPickerPanel* _artPicker;
    std::map<std::string, CCScriptDialogEntry*> _scriptDialogs;
    std::string _protectedPending;
    // Typing indicator + IRCv3 reply/edit state.
    NSTextField* _noticeLabel;
    std::map<std::string, std::chrono::steady_clock::time_point> _typists;
    bool _typingActive;
    std::chrono::steady_clock::time_point _typingSent;
    unsigned _typingTicks;
    std::string _replyId, _replyNick, _editId;
}

- (instancetype)init {
    NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1180, 760)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable |
                  NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    if (!(self = [super initWithWindow:window])) return nil;
    _rooms.push_back(std::make_unique<MacRoom>());
    _rooms[0]->engine = std::make_unique<ComicEngine>(gArgv0);
    _active = 0;
    _query = -1;
    _engine = _rooms[0]->engine.get();
    _emotion = -1;
    _pageDirty = true;
    _online = [NSMutableSet set];
    _dark = DarkAppearance();
    _bubbles = int([Defaults() integerForKey:@"bubbles"]);
    _panelSize = [Defaults() objectForKey:@"panelSize"] ? int([Defaults() integerForKey:@"panelSize"]) : 1;
    _panelColumns = int([Defaults() integerForKey:@"panelColumns"]);
    _engine->setDark(_dark, CCTheme().background);
    _engine->setBubbleStyle(_bubbles);
    CCApplyNames(*_engine);
    _engine->setPanelSize(_panelSize);
    _engine->setPanelColumns(_panelColumns);
    if (NSString* fontFamily = [Defaults() stringForKey:@"comicFontFamily"]) {
        const double pts = [Defaults() doubleForKey:@"comicFontPoints"];
        if (fontFamily.length && pts >= 6 && pts <= 72) _engine->setComicFont(STD(fontFamily), pts);
    }
    if (NSString* character = [Defaults() stringForKey:@"character"]) _engine->selectLocalAvatar(STD(character));
    if (NSString* backdrop = [Defaults() stringForKey:@"backdrop"]) _engine->setBackdrop(STD(backdrop));
    window.title = @"Comic Chat";
    window.delegate = self;
    window.minSize = NSMakeSize(700, 480);
    window.tabbingMode = NSWindowTabbingModeDisallowed;
    [self buildContent];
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
    _scriptHost.roomTopic = [weakSelf](const std::string&) {
        CCChatWindow* w = weakSelf;
        return (w && w->_topicPane && w->_topicPane.topic) ? STD(w->_topicPane.topic) : std::string();
    };
    _scriptHost.promptFn = [weakSelf](const comic_script::PromptSpec& spec, comic_script::PromptResult& res) {
        CCChatWindow* w = weakSelf;
        return CCSDPrompt(spec, res, w ? w.window : nil);
    };
    _scriptHost.openDialogFn = [weakSelf](const comic_script::DialogSpec& spec, comic_script::DialogCallback cb) {
        CCChatWindow* w = weakSelf;
        if (!w) return false;
        if (auto it = w->_scriptDialogs.find(spec.name); it != w->_scriptDialogs.end()) {
            [it->second closeFromHost];
            w->_scriptDialogs.erase(it);
        }
        w->_scriptDialogs[spec.name] = [[CCScriptDialogEntry alloc] initWithSpec:spec callback:std::move(cb)];
        return true;
    };
    _scriptHost.updateDialogFn = [weakSelf](const std::string& name, const comic_script::DialogControl& c) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        if (auto it = w->_scriptDialogs.find(name); it != w->_scriptDialogs.end()) [it->second applyControl:c];
    };
    _scriptHost.closeDialogFn = [weakSelf](const std::string& name) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        if (auto it = w->_scriptDialogs.find(name); it != w->_scriptDialogs.end()) {
            [it->second closeFromHost];
            w->_scriptDialogs.erase(it);
        }
    };
    _scriptHost.rootCertsFn = [] { return TrustRoots(); };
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
    [self endProtected];
    [_timer invalidate];
    [_statusResetTimer invalidate];
    _statusResetTimer = nil;
    [_roomList close];
    [_roomProperties close];
    [_notifications close];
    if (_scripts) _scripts->stop();
    if (_session) _session->quit();
    [self closeConnection];
    [gWindows removeObject:self];
}

// --- content: the Windows client's window (see classic_ui.h)
- (NSScrollView*)textScroll:(NSTextView* __strong*)view {
    NSScrollView* scroll = [NSTextView scrollableTextView];
    CCChatText* text = [[CCChatText alloc] initWithFrame:((NSView*)scroll.documentView).frame];
    text.autoresizingMask = NSViewWidthSizable;
    text.minSize = NSZeroSize;
    text.maxSize = NSMakeSize(CGFLOAT_MAX, CGFLOAT_MAX);
    text.verticallyResizable = YES;
    text.textContainer.widthTracksTextView = YES;
    __weak CCChatWindow* weak = self;
    text.menuForName = ^NSMenu*(NSString* name) { return [weak menuForName:name]; };
    text.menuForMessage = ^NSMenu*(NSString* msgId) { return [weak menuForMessage:msgId]; };
    text.menuForBackground = ^NSMenu* { return [weak contextScriptMenu]; };
    text.openName = ^(NSString* name) { [weak openQuery:STD(name) show:true]; };
    scroll.documentView = text;
    *view = text;
    (*view).editable = NO;
    (*view).font = [NSFont systemFontOfSize:13];
    (*view).textColor = CCTextColor();
    (*view).backgroundColor = CCWindowColor();
    (*view).textContainerInset = NSMakeSize(4, 4);
    (*view).usesFindBar = YES;
    scroll.borderType = NSNoBorder;
    return scroll;
}
- (CCFlatButton*)button:(const char*)art size:(int)size tip:(NSString*)tip action:(SEL)action {
    CCFlatButton* button = [[CCFlatButton alloc] initWithFrame:NSZeroRect];
    button.image = ImageOf(_engine->icon(art, size, 2));
    button.toolTip = tip;
    button.statusHint = tip;
    button.accessibilityLabel = tip;
    button.target = self;
    button.action = action;
    button.enabled = action != nil;
    __weak CCChatWindow* weakSelf = self;
    button.onHover = ^(NSString* hint) { [weakSelf showHoverHint:hint]; };
    return button;
}
// Main bar, then member bar, in the Windows client's order and art. Buttons
// without an action are features this app does not have yet.
- (NSArray<NSView*>*)toolItems {
    NSMutableArray<NSView*>* items = [NSMutableArray array];
    auto add = [&](const char* art, NSString* tip, SEL action) {
        CCFlatButton* button = [self button:art size:24 tip:tip action:action];
        [items addObject:button];
        return button;
    };
    auto separator = [&] {
        CCPanelView* line = [[CCPanelView alloc] initWithFrame:NSZeroRect];
        line.fill = CCShadowColor();
        [items addObject:line];
    };
    add("icons/notif", @"Connect — Choose an IRC server and connect", @selector(connectAction:));
    add("glyphs/unplug", @"Disconnect — Close the current server connection", @selector(disconnectAction:));
    add("glyphs/enter", @"Enter Room — Join an existing chat room", @selector(joinAction:));
    add("glyphs/exit", @"Leave Room — Leave the current chat room", @selector(leaveAction:));
    add("glyphs/newroom", @"Create Room — Create and join a new chat room", @selector(createRoomAction:));
    separator();
    _comicTool = add("glyphs/comic", @"Comic Strip — View conversation as comic strip panels", @selector(comicAction:));
    _textTool = add("glyphs/textmode", @"Plain Text — View conversation as a classic IRC text log", @selector(textAction:));
    separator();
    add("glyphs/rooms", @"Room List — Browse chat rooms on the server", @selector(roomListAction:));
    separator();
    _favoriteTool = add("glyphs/favorites", @"Favorites — Open or manage favorite chat rooms", @selector(favoritesMenu:));
    separator();
    _awayTool = add("glyphs/coffee", @"Away from Keyboard — Mark yourself away or back", @selector(awayAction:));
    add("glyphs/profile", @"Whois — Look up server info for a member", @selector(identityAction:));
    add("glyphs/ignored", @"Ignore — Mute or unmute messages from a member", @selector(ignoreAction:));
    _queryTool = add("glyphs/private", @"Query — Start a private chat window with a member", @selector(queryAction:));
    separator();
    CCPanelView* callSep = [[CCPanelView alloc] initWithFrame:NSZeroRect];
    callSep.fill = CCShadowColor();
    _callSeparator = callSep;
    [items addObject:callSep];
    _callTool = add("glyphs/call", @"Room Call — Start or join a voice/video call in this room", @selector(roomCallAction:));
    _callSeparator.hidden = YES;
    _callTool.hidden = YES;
    _comicTool.checked = YES;
    return items;
}
- (NSView*)sayBarView {
    _input = [CCSayField textFieldWithString:@""];
    _input.bordered = NO;
    _input.bezeled = NO;
    _input.drawsBackground = NO;
    _input.focusRingType = NSFocusRingTypeNone;
    _input.font = [NSFont systemFontOfSize:13.5];
    _input.textColor = CCTextColor();
    _input.lineBreakMode = NSLineBreakByClipping;
    _input.cell.scrollable = YES;
    _input.accessibilityLabel = @"Say";
    _input.delegate = self;
    _input.target = self;
    _input.action = @selector(sayAction:);
    // Return sends; leaving the box does not.
    ((NSTextFieldCell*)_input.cell).sendsActionOnEndEditing = NO;

    NSMutableArray<NSView*>* formats = [NSMutableArray array];
    auto format = [&](const char* art, NSString* tip, SEL action) {
        CCFlatButton* button = [self button:art size:17 tip:tip action:action];
        button.paper = CCChrome(&comic_native::TextTheme::panel);
        [formats addObject:button];
    };
    format("glyphs/bold", @"Bold — Toggle bold text formatting", @selector(boldAction:));
    format("glyphs/italic", @"Italic — Toggle italic text formatting", @selector(italicAction:));
    format("glyphs/underline", @"Underline — Toggle underlined text formatting", @selector(underlineAction:));
    format("glyphs/palette", @"Text Color — Choose a color for outgoing text", @selector(colorMenu:));

    NSMutableArray<NSView*>* balloons = [NSMutableArray array];
    auto balloon = [&](const char* art, NSString* tip, int mode) {
        CCFlatButton* button = [self button:art size:17 tip:tip action:mode < 0 ? nil : @selector(sendButton:)];
        button.paper = CCChrome(&comic_native::TextTheme::panel);
        button.tag = mode;
        if (mode == int(SpeechMode::say)) {
            button.primary = YES;
            button.title = @"Send";
            button.accessibilityLabel = @"Send";
        }
        [balloons addObject:button];
    };
    balloon("glyphs/say", @"Say (Return) — Speak your message in the room", int(SpeechMode::say));
    balloon("glyphs/think", @"Think — Show your message as a thought balloon", int(SpeechMode::think));
    balloon("icons/whisper", @"Whisper — Open a private query with the selected member", int(SpeechMode::whisper));
    balloon("glyphs/action", @"Action — Describe an action (/me)", int(SpeechMode::action));

    _sayBar = [[CCSayBar alloc] initWithFrame:NSZeroRect];
    _sayBar.field = _input;
    _sayBar.who = [NSTextField labelWithString:@""];
    _sayBar.who.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    [_sayBar addSubview:_sayBar.who];
    _sayBar.formats = formats;
    _sayBar.balloons = balloons;
    [_sayBar addSubview:_input];
    for (NSView* v in [formats arrayByAddingObjectsFromArray:balloons]) [_sayBar addSubview:v];
    return _sayBar;
}
- (void)buildContent {
    _root = [[CCRootView alloc] initWithFrame:NSMakeRect(0, 0, 1180, 760)];

    // Conversation: the status log or the room (comic page or plain text).
    _statusScroll = [self textScroll:&_statusView];
    _statusLog = [[CCTranscript alloc] init];
    [_statusView.layoutManager replaceTextStorage:_statusLog.storage];
    _roomPane = [[NSView alloc] init];
    _pageScroll = [[NSScrollView alloc] init];
    _pageScroll.hasVerticalScroller = YES;
    _pageScroll.autohidesScrollers = YES;
    _pageScroll.drawsBackground = YES;
    _pageScroll.backgroundColor = CCWindowColor();
    _pageHolder = [[CCFlippedView alloc] initWithFrame:NSMakeRect(0, 0, 600, 400)];
    _page = [[NSImageView alloc] initWithFrame:_pageHolder.bounds];
    _page.imageScaling = NSImageScaleAxesIndependently;
    [_pageHolder addSubview:_page];
    _pageScroll.documentView = _pageHolder;
    _textScroll = [self textScroll:&_roomView];
    _textScroll.hidden = YES;
    NSView* conversation = [[NSView alloc] init];
    auto fill = [](NSView* view, NSView* into) {
        view.frame = into.bounds;
        view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        [into addSubview:view];
    };
    fill(_roomPane, conversation);
    _topicPane = [[CCTopicPane alloc] initWithFrame:NSZeroRect];
    fill(_topicPane, _roomPane);
    [_topicPane addSubview:_pageScroll];
    [_topicPane addSubview:_textScroll];
    _topicPane.contents = @[_pageScroll, _textScroll];
    [_roomView.layoutManager replaceTextStorage:_rooms[_active]->log.storage];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(logWillChange:)
        name:NSTextStorageWillProcessEditingNotification object:nil];
    _memberStyle = [Defaults() integerForKey:@"memberStyle"];
    fill(_statusScroll, conversation);
    _statusScroll.hidden = YES;

    // Members: portraits in comic view, a list in text view.
    _memberGrid = [[CCMemberGrid alloc] initWithFrame:NSZeroRect];
    _memberGrid.menu = [[NSMenu alloc] initWithTitle:@"Member"];
    _memberGrid.menu.delegate = self;
    {
        __weak CCChatWindow* weak = self;
        _memberGrid.opened = ^(NSInteger index) { [weak openMember:index]; };
        _memberGrid.onSelect = ^(NSInteger) { [weak clearTransientStatus]; };
        _memberGrid.menuFor = ^NSMenu*(NSInteger index) { return [weak menuForMember:index]; };
    }
    NSScrollView* memberScroll = [[NSScrollView alloc] init];
    memberScroll.documentView = _memberGrid;
    memberScroll.drawsBackground = NO;
    memberScroll.hasVerticalScroller = YES;
    memberScroll.autohidesScrollers = YES;

    // Your character and the emotion wheel.
    _preview = [[NSImageView alloc] init];
    _preview.imageScaling = NSImageScaleProportionallyUpOrDown;
    _preview.toolTip = @"Your character";
    _wheel = [[CCWheelView alloc] init];
    _wheel.owner = self;
    _wheel.toolTip = @"Emotion wheel: pick the face for your next line";
    _bodyCam = [[CCBodyCam alloc] initWithFrame:NSZeroRect];
    _bodyCam.character = _preview;
    _bodyCam.wheel = _wheel;
    [_bodyCam addSubview:_preview];
    [_bodyCam addSubview:_wheel];

    CCPanelView* toolbar = [[CCPanelView alloc] initWithFrame:NSZeroRect];
    CCPanelView* tabs = [[CCPanelView alloc] initWithFrame:NSZeroRect];
    tabs.bottomLine = YES;
    CCPanelView* statusBar = [[CCPanelView alloc] initWithFrame:NSZeroRect];
    statusBar.topLine = YES;
    _statusLabel = [NSTextField labelWithString:@""];
    _tlsLabel = [NSTextField labelWithString:@""];
    _countLabel = [NSTextField labelWithString:@""];
    _lagLabel = [NSTextField labelWithString:@""];
    for (NSTextField* f in @[_statusLabel, _tlsLabel, _countLabel, _lagLabel]) {
        f.font = [NSFont systemFontOfSize:13];
        f.textColor = CCTextColor();
        f.lineBreakMode = NSLineBreakByTruncatingTail;
        [statusBar addSubview:f];
    }
    _root.toolbar = toolbar;
    _root.tabs = tabs;
    _root.statusBar = statusBar;
    _root.conversation = [[CCFrameView alloc] initWithContent:conversation];
    _noticeLabel = [NSTextField labelWithString:@""];
    _noticeLabel.font = [NSFont systemFontOfSize:11.5];
    _noticeLabel.textColor = NSColor.secondaryLabelColor;
    _noticeLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    _noticeLabel.hidden = YES;
    _root.notice = _noticeLabel;
    _root.say = [[CCFrameView alloc] initWithContent:[self sayBarView]];
    _root.members = [[CCFrameView alloc] initWithContent:memberScroll];
    _root.body = [[CCFrameView alloc] initWithContent:_bodyCam];
    _root.members.side = YES;
    _root.status = _statusLabel;
    _root.security = _tlsLabel;
    _root.count = _countLabel;
    _root.lag = _lagLabel;
    _root.toolItems = [self toolItems];
    for (NSView* v in @[toolbar, tabs, statusBar, _root.conversation, _noticeLabel, _root.say, _root.members, _root.body]) [_root addSubview:v];
    for (NSView* v in _root.toolItems) [toolbar addSubview:v];

    __weak CCChatWindow* weakSelf = self;
    _bodyCam.resized = ^{ [weakSelf refreshPreview]; };
    CCMemberGrid* grid = _memberGrid;
    _root.arranged = ^{ [grid arrange]; };
    self.window.contentView = _root;
    [self.window setContentSize:NSMakeSize(1180, 760)];
    [self showStatus];
    _root.recolour = ^{ [weakSelf applyTextTheme]; };
    [self setTextMode:[Defaults() boolForKey:@"textMode"]];
}

// --- tabs: the server's status, then a tab for each room
- (bool)inRoom { return _session && !_session->channel().empty(); }
- (size_t)namedRooms { return _rooms.size() == 1 && _rooms[0]->name.empty() ? 0 : _rooms.size(); }
- (void)arrangeRoom {
    _root.showsSide = !_showingStatus && _query < 0 && !(_textMode && _memberStyle == 2);
    _root.hidesMembers = _memberStyle == 2;
    _root.textMode = _textMode;
    _sayBar.showsBalloons = !_textMode && !_showingStatus && _query < 0;
    _sayBar.who.stringValue = _session ? NS(_session->nick()) : @"";
    const std::string to = _query >= 0 ? _queries[size_t(_query)]->nick
        : !_showingStatus && [self inRoom] ? _session->channel() : std::string();
    _input.placeholderString = to.empty() ? @"Type a command, such as /join #room" : NS("Message " + to);
    _memberGrid.listMode = _textMode || _memberStyle == 1;
    _sayBar.needsLayout = YES;
    _root.needsLayout = YES;
    [self.window invalidateCursorRectsForView:_root];
    [self refreshTabs];
    [self updateWindowTitle];
}
// The theme's colours on the whole window.
- (void)applyTextTheme {
    // A chosen theme sets light or dark for the whole application, so Settings,
    // the room list and the sheets match the chat window.
    if ([CCThemeId() isEqualToString:@"auto"]) ApplyTheme([Defaults() stringForKey:@"theme"]);
    else NSApp.appearance = [NSAppearance appearanceNamed:CCTheme().dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    const comic_native::TextTheme& t = CCTheme();
    gCCChrome = &t;
    _root.plain = _textMode ? &t : nullptr;
    // The title bar is part of the same surface.
    self.window.titlebarAppearsTransparent = YES;
    self.window.backgroundColor = CCHex(t.panel);
    _pageScroll.backgroundColor = CCHex(t.background);
    _dark = t.dark;
    const bool dark = _dark;
    [self forEachEngine:^(ComicEngine& art) { art.setDark(dark, CCTheme().background); }];
    _pageDirty = true;
    for (NSTextView* view in @[_statusView, _roomView]) {
        view.backgroundColor = CCHex(t.background);
        view.enclosingScrollView.backgroundColor = CCHex(t.background);
        view.textContainerInset = NSMakeSize(t.classic ? 4 : 10, t.classic ? 4 : 10);
        view.linkTextAttributes = @{NSForegroundColorAttributeName: CCHex(t.link),
                                    NSCursorAttributeName: NSCursor.pointingHandCursor};
    }
    [_statusLog redraw];
    for (auto& room : _rooms) [room->log redraw];
    for (auto& query : _queries) [query->log redraw];
    _input.textColor = CCHex(t.text);
    _sayBar.who.textColor = CCHex(t.muted);
    [(NSTextView*)_input.currentEditor setInsertionPointColor:CCHex(t.text)];
    _topicPane.topic = _topicPane.topic;
    [self arrangeRoom];
    CCRedrawAll(_root);
    _wheel.needsDisplay = YES;
    [self refreshMembers];
}
- (void)updateWindowTitle {
    std::string network = _session ? _session->networkName() : std::string{};
    if (network.empty()) network = _server.network.empty() ? _server.host : _server.network;
    const std::string room = _query >= 0 ? _queries[size_t(_query)]->nick
        : _session && !_showingStatus ? _session->channel() : std::string{};
    self.window.title = network.empty() ? @"Comic Chat"
        : [NSString stringWithFormat:@"%@ - %@", NS(network), room.empty() ? @"Status" : NS(room)];
}
- (void)showStatus {
    _showingStatus = true;
    _query = -1;
    _statusScroll.hidden = NO;
    _roomPane.hidden = YES;
    [self arrangeRoom];
}
- (void)showRoom {
    if (![self inRoom]) return;
    _showingStatus = false;
    _query = -1;
    _statusScroll.hidden = YES;
    _roomPane.hidden = NO;
    _textScroll.hidden = !_textMode;
    _pageScroll.hidden = _textMode;
    [self showLogOf:_rooms[_active].get()];
    _pageDirty = true;
    if (_active < _rooms.size()) _rooms[_active]->unread = false;
    [self arrangeRoom];
}
- (void)refreshTabs {
    NSView* bar = _root.tabs;
    for (NSView* old in [bar.subviews copy]) [old removeFromSuperview];
    CGFloat x = 4;
    auto add = [&](NSString* title, const char* art, bool front, NSInteger tag) {
        CCTab* tab = [[CCTab alloc] initWithFrame:NSZeroRect];
        tab.title = title;
        tab.image = ImageOf(_engine->icon(art, 16, 2));
        tab.front = front;
        tab.tag = tag;
        tab.target = self;
        tab.action = @selector(tabClicked:);
        tab.accessibilityLabel = title;
        const CGFloat text = [title sizeWithAttributes:@{NSFontAttributeName: [NSFont systemFontOfSize:12]}].width;
        const CGFloat width = std::ceil(text) + 40;
        if (tag >= 0) {
            NSMenu* menu = [[NSMenu alloc] initWithTitle:title];
            NSMenuItem* close = [menu addItemWithTitle:tag >= 1000 ? @"Close" : @"Leave Room" action:@selector(closeTabAction:) keyEquivalent:@""];
            close.target = self;
            close.tag = tag;
            tab.menu = menu;
        }
        tab.frame = NSMakeRect(x, 2, width, 27);
        x += width;
        [bar addSubview:tab];
    };
    std::string network = _session ? _session->networkName() : std::string{};
    if (network.empty()) network = _server.network.empty() ? _server.host : _server.network;
    add(network.empty() ? @"Status" : NS(network), "glyphs/textmode", _showingStatus, -1);
    for (size_t i = 0; i < [self namedRooms]; ++i) {
        const MacRoom& room = *_rooms[i];
        add(NS(room.name), room.unread ? "glyphs/member-alert" : "glyphs/member-say",
            !_showingStatus && _query < 0 && i == _active, NSInteger(i));
    }
    for (size_t i = 0; i < _queries.size(); ++i)
        add(NS(_queries[i]->nick), _queries[i]->unread ? "glyphs/member-alert" : "glyphs/whisper",
            _query == NSInteger(i), 1000 + NSInteger(i));
}
- (void)tabClicked:(NSView*)sender {
    const NSInteger tag = sender.tag;
    [self clearTransientStatus];
    // After the click is done: the tabs are rebuilt.
    dispatch_async(dispatch_get_main_queue(), ^{ [self openTab:tag]; });
}
- (void)openTab:(NSInteger)tag {
    if (tag < 0) { [self showStatus]; return; }
    if (tag >= 1000) { [self showQuery:tag - 1000]; return; }
    if (size_t(tag) >= _rooms.size()) return;
    if (size_t(tag) != _active) [self activateRoom:size_t(tag) keep:true];
    [self showRoom];
}
- (void)stepTab:(NSInteger)by {
    // Status, the rooms, then the queries.
    const NSInteger rooms = NSInteger([self namedRooms]), count = 1 + rooms + NSInteger(_queries.size());
    const NSInteger at = _showingStatus ? 0 : _query >= 0 ? 1 + rooms + _query : NSInteger(_active) + 1;
    const NSInteger next = (at + by + count) % count;
    [self openTab:next == 0 ? -1 : next <= rooms ? next - 1 : 1000 + next - 1 - rooms];
}
- (IBAction)nextTabAction:(id)sender { [self stepTab:1]; }
- (IBAction)previousTabAction:(id)sender { [self stepTab:-1]; }
- (void)refreshSidebar {
    if (_showingStatus || ![self inRoom]) [self showStatus];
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
- (void)append:(NSString*)text toRoom:(MacRoom*)room { [room->log line:CCLineInfo text:text]; }

// --- queries: a tab for each private conversation
- (NSInteger)queryAt:(const std::string&)nick {
    for (size_t i = 0; i < _queries.size(); ++i)
        if (strcasecmp(_queries[i]->nick.c_str(), nick.c_str()) == 0) return NSInteger(i);
    return -1;
}
// The query with this person, opened if need be. -1: too many are open.
- (NSInteger)openQuery:(const std::string&)nick show:(bool)show {
    if (nick.empty() || nick[0] == '#' || nick[0] == '&' || (_session && strcasecmp(nick.c_str(), _session->nick().c_str()) == 0))
        return -1;
    NSInteger at = [self queryAt:nick];
    if (at < 0) {
        if (_queries.size() >= 100) return -1;
        _queries.push_back(std::make_unique<MacQuery>());
        _queries.back()->nick = nick;
        at = NSInteger(_queries.size()) - 1;
        if (!show) [self refreshTabs];
    }
    if (show) [self showQuery:at];
    return at;
}
- (void)showQuery:(NSInteger)at {
    if (at < 0 || size_t(at) >= _queries.size()) return;
    MacQuery& query = *_queries[size_t(at)];
    _query = at;
    query.unread = false;
    _showingStatus = false;
    _statusScroll.hidden = YES;
    _roomPane.hidden = NO;
    _pageScroll.hidden = YES;
    _textScroll.hidden = NO;
    [_roomView.layoutManager replaceTextStorage:query.log.storage];
    [_roomView scrollRangeToVisible:NSMakeRange(_roomView.string.length, 0)];
    _topicPane.topic = nil;
    [self arrangeRoom];
    [self.window makeFirstResponder:_input];
}
- (void)closeQuery:(NSInteger)at {
    if (at < 0 || size_t(at) >= _queries.size()) return;
    const bool front = _query == at;
    _queries.erase(_queries.begin() + at);
    if (_query > at) --_query;
    if (!front) { [self refreshTabs]; return; }
    _query = -1;
    if ([self inRoom]) [self showRoom];
    else [self showStatus];
}
- (void)closeTabAction:(NSMenuItem*)sender {
    const NSInteger tag = sender.tag;
    if (tag >= 1000) [self closeQuery:tag - 1000];
    else if (_session && size_t(tag) < _rooms.size()) _session->part(_rooms[size_t(tag)]->name);
}
- (IBAction)closeQueryAction:(id)sender { [self closeQuery:_query]; }
// A private line, either way, in that person's query.
- (void)private:(const std::string&)nick text:(std::string)text action:(bool)action mine:(bool)mine {
    if (text.rfind("(#", 0) == 0)
        if (const auto end = text.find(") "); end != std::string::npos) text.erase(0, end + 2);
    const NSInteger at = [self openQuery:nick show:false];
    NSString* me = _session ? NS(_session->nick()) : @"";
    CCTranscript* log = at < 0 ? _statusLog : _queries[size_t(at)]->log;
    [log message:mine ? me : NS(nick) text:NS(text) action:action me:me rank:nil time:nil];
    if (at >= 0 && !mine && _query != at) {
        _queries[size_t(at)]->unread = true;
        [self refreshTabs];
    }
}
- (void)openMember:(NSInteger)index {
    if (index >= 0 && size_t(index) < _memberNames.size()) [self openQuery:_memberNames[size_t(index)] show:true];
}
- (IBAction)queryAction:(id)sender {
    if (!_session || !_session->registered()) { [self flashStatus:@"Connect to a server first"]; return; }
    const std::string nick = [self memberFor:sender];
    if (!nick.empty()) {
        [self clearTransientStatus];
        [self openQuery:nick show:true];
        return;
    }
    __weak CCChatWindow* weakSelf = self;
    [self ask:@"Query" prompt:@"Nickname to talk to:" value:@"" then:^(NSString* answer) {
        CCChatWindow* w = weakSelf;
        const std::string target = STD([answer stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
        if (w && !target.empty()) [w openQuery:target show:true];
    }];
}

// --- event lines, each in its window, as mIRC does
- (void)echo:(const IrcSession::Events::Echo&)e {
    using Where = IrcSession::Events::Echo::Where;
    using Kind = IrcSession::Events::Echo::Kind;
    static const CCLine lines[] = {CCLineInfo, CCLineJoin, CCLinePart, CCLineQuit, CCLineNick, CCLineMode, CCLineKick,
                                   CCLineTopic, CCLineNotice, CCLineInvite, CCLineWhois, CCLineCtcp, CCLineError, CCLineMotd};
    const CCLine line = lines[int(e.kind)];
    NSString* text = NS(e.text);
    if (e.kind == Kind::notice)
        text = e.where == Where::room ? [NSString stringWithFormat:@"-%@:%@- %@", NS(e.who), NS(e.target), text]
                                      : [NSString stringWithFormat:@"-%@- %@", NS(e.who), text];
    switch (e.where) {
    case Where::status:
        [_statusLog line:line text:text];
        break;
    case Where::active:
        [[self frontLog] line:line text:text];
        break;
    case Where::room: {
        const int at = [self roomAt:e.target];
        if (at < 0) return;
        [_rooms[size_t(at)]->log line:line text:text];
        [self touched:_rooms[size_t(at)].get()];
        break;
    }
    case Where::query: {
        const NSInteger at = [self queryAt:e.target];
        if (at >= 0) [_queries[size_t(at)]->log line:line text:text];
        break;
    }
    }
}
// Follow new text, unless the reader has scrolled up to look at older lines.
- (void)logWillChange:(NSNotification*)note {
    for (NSTextView* view in @[_statusView ?: [NSTextView new], _roomView ?: [NSTextView new]]) {
        if (view.textStorage != note.object) continue;
        if (NSMaxY(view.visibleRect) < NSMaxY(view.bounds) - 24) continue;
        dispatch_async(dispatch_get_main_queue(), ^{ [view scrollRangeToVisible:NSMakeRange(view.string.length, 0)]; });
    }
}
- (void)showLogOf:(MacRoom*)room {
    if (_roomView.textStorage != room->log.storage) [_roomView.layoutManager replaceTextStorage:room->log.storage];
    [_roomView scrollRangeToVisible:NSMakeRange(_roomView.string.length, 0)];
    _topicPane.setBy = room->topicBy.empty() ? nil : NS(room->topicBy);
    _topicPane.topic = room->topic.empty() ? nil : NS(_engine->plainText(room->topic));
}
// One thing said in a room, from what came over the wire.
- (void)log:(MacRoom*)room from:(const std::string&)nick wire:(std::string)text action:(bool)action {
    [self log:room from:nick wire:std::move(text) action:action msgId:{} replyTo:{}];
}
- (void)log:(MacRoom*)room from:(const std::string&)nick wire:(std::string)text action:(bool)action
      msgId:(const std::string&)msgId replyTo:(const std::string&)replyTo {
    // Text windows show what was said; poses and balloons are the comic's.
    if (text.rfind("(#", 0) == 0) {
        if (const auto end = text.find(") "); end != std::string::npos) {
            if (const auto shown = classic_wire::display(std::string_view(text).substr(1, end - 1)))
                if (shown->mode == classic_wire::Mode::action) action = true;
            text.erase(0, end + 2);
        }
    }
    NSString* quote = nil;
    if (!replyTo.empty()) {
        if (CCRecord* parent = [room->log recordForId:NS(replyTo)]) {
            NSString* snippet = parent.text.length > 60 ? [[parent.text substringToIndex:57] stringByAppendingString:@"…"] : parent.text;
            quote = [NSString stringWithFormat:@"%@: %@", parent.nick, snippet];
        }
    }
    const char rank = _session && !room->name.empty() ? _session->symbol(room->name, nick) : 0;
    [room->log message:NS(nick) text:NS(text) action:action
                    me:_session ? NS(_session->nick()) : nil rank:rank ? [NSString stringWithFormat:@"%c", rank] : nil
                  time:nil msgId:msgId.empty() ? nil : NS(msgId) replyQuote:quote];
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
    art.setDark(_dark, CCTheme().background);
    art.setBubbleStyle(_bubbles);
    CCApplyNames(art);
    art.setPanelSize(_panelSize);
    art.setPanelColumns(_panelColumns);
    if (NSString* fontFamily = [Defaults() stringForKey:@"comicFontFamily"]) {
        const double pts = [Defaults() doubleForKey:@"comicFontPoints"];
        if (fontFamily.length && pts >= 6 && pts <= 72) art.setComicFont(STD(fontFamily), pts);
    }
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
    _active = at;
    MacRoom& room = *_rooms[at];
    _engine = room.engine.get();
    [self showLogOf:&room];
    room.unread = false;
    _typists.clear();
    _typingActive = false;
    [self clearComposerMode];
    [self refreshNotice];
    if (_session && !room.name.empty()) _session->focus(room.name);
    if (_protected) _protected->select(room.name);
    // A call belongs to the room it was made in, as in the Qt client.
    if (_call && strcasecmp(_call->room().c_str(), room.name.c_str()) != 0)
        [self endCall:NS("Left the call in " + _call->room())];
    _pageDirty = true;
    _showingStatus = false;
    _query = -1;
    _textScroll.hidden = !_textMode;
    _pageScroll.hidden = _textMode;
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
    [room.log clear];
    room.topic.clear();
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
        _rooms[0]->topic.clear();
        _topicPane.topic = nil;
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
- (std::string)selectedMember {
    const NSInteger row = _memberGrid.selectedIndex;
    return row >= 0 && size_t(row) < _memberNames.size() ? _memberNames[size_t(row)] : std::string();
}
- (void)refreshMembers {
    _memberNames = _session && !_session->channel().empty() ? _engine->members() : std::vector<std::string>{};
    // Highest status first, then by name.
    const std::string room = _session ? _session->channel() : std::string();
    auto rank = [&](const std::string& nick) {
        const char symbol = _session ? _session->symbol(room, nick) : 0;
        const char* order = "*!.~&@%+";
        const char* at = symbol ? std::strchr(order, symbol) : nullptr;
        return at ? int(at - order) : 99;
    };
    std::stable_sort(_memberNames.begin(), _memberNames.end(), [&](const std::string& a, const std::string& b) {
        const int x = rank(a), y = rank(b);
        return x != y ? x < y : strcasecmp(a.c_str(), b.c_str()) < 0;
    });
    NSMutableArray<NSString*>* names = [NSMutableArray array];
    NSMutableArray<NSImage*>* pictures = [NSMutableArray array];
    NSMutableIndexSet* away = [NSMutableIndexSet indexSet];
    NSMutableArray<NSImage*>* marks = [NSMutableArray array];
    NSMutableIndexSet* plain = [NSMutableIndexSet indexSet];
    for (const auto& nick : _memberNames) {
        const char symbol = _session->symbol(room, nick);
        if (_session->isAway(nick)) [away addIndex:names.count];
        const bool ignored = _menuIgnores.count(nick) || _flood.ignored(nick, {});
        const std::string glyph = comic_native::memberStatusGlyph(symbol, _session->isAway(nick), ignored);
        if (glyph == "glyphs/member-say") [plain addIndex:names.count];
        [marks addObject:ImageOf(_engine->icon(glyph.c_str(), 16, 2)) ?: [[NSImage alloc] initWithSize:NSMakeSize(16, 16)]];
        [names addObject:NS(symbol ? symbol + nick : nick)];
        [pictures addObject:ImageOf(_engine->memberIcon(nick, 40, 2)) ?: [[NSImage alloc] initWithSize:NSMakeSize(40, 40)]];
    }
    [_memberGrid showNames:names pictures:pictures marks:marks plain:plain away:away];
    _countLabel.stringValue = _memberNames.empty() ? @"" :
        [NSString stringWithFormat:@"%zu member%@", _memberNames.size(), _memberNames.size() == 1 ? @"" : @"s"];
    [self refreshPreview];
}
- (void)refreshPreview {
    const int width = std::max(60, int(_preview.bounds.size.width));
    const int height = std::max(80, int(_preview.bounds.size.height));
    // The art's mask operations need an opaque backdrop: the pane's colour.
    __block std::uint32_t background = 0xffffffffu;
    [self.window.effectiveAppearance performAsCurrentDrawingAppearance:^{
        NSColor* color = [CCWindowColor() colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
        if (color)
            background = 0xff000000u | (std::uint32_t(color.redComponent * 255 + 0.5) << 16) |
                         (std::uint32_t(color.greenComponent * 255 + 0.5) << 8) | std::uint32_t(color.blueComponent * 255 + 0.5);
    }];
    _preview.image = ImageOf(_engine->character({}, _emotion, width, height, self.window.backingScaleFactor ?: 2, background));
}

// --- wheel: the Windows client's, with its faces in the same places
// Degrees clockwise from east for kWheelFaces (shout, laugh, happy, coy,
// bored, sad, scared, angry).
static const int kWheelDegrees[8] = {270, 315, 0, 45, 90, 180, 135, 225};
- (void)wheelGeometry:(NSRect)b center:(NSPoint*)c radius:(double*)r face:(double*)face {
    const double side = b.size.height;
    *face = side >= 180 ? 32 : 26;
    *c = NSMakePoint(NSMidX(b), NSMaxY(b) - side / 2);
    *r = std::max(12.0, side / 2 - 5 - *face);
}
- (void)drawWheelIn:(NSRect)bounds {
    NSPoint c; double r, size;
    [self wheelGeometry:bounds center:&c radius:&r face:&size];
    [CCFaceColor() setFill];
    NSRectFill(bounds);
    [CCShadowColor() setFill];
    NSRectFill(NSMakeRect(0, 0, bounds.size.width, 1));
    NSBezierPath* ring = [NSBezierPath bezierPathWithOvalInRect:NSMakeRect(c.x - r, c.y - r, 2 * r, 2 * r)];
    ring.lineWidth = 2;
    [CCWindowColor() setFill];
    [ring fill];
    [CCMix(CCFaceColor(), CCTextColor(), 55) setStroke];
    [ring stroke];
    [CCTextColor() setFill];
    NSRectFill(NSMakeRect(c.x - 5, c.y - 0.5, 10, 1));
    NSRectFill(NSMakeRect(c.x - 0.5, c.y - 5, 1, 10));
    const double out = r + 5 + size / 2;
    NSPoint chosen = c;
    for (int i = 0; i < 8; ++i) {
        const double angle = kWheelDegrees[i] * M_PI / 180;
        const NSPoint p = NSMakePoint(c.x + out * std::cos(angle), c.y + out * std::sin(angle));
        [ImageOf(_engine->icon(kWheelFaces[i].glyph, int(size), 2)) drawInRect:NSMakeRect(p.x - size / 2, p.y - size / 2, size, size)
            fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
        if (kWheelFaces[i].emotion == _emotion)
            chosen = NSMakePoint(c.x + (r - 5) * std::cos(angle), c.y + (r - 5) * std::sin(angle));
    }
    [CCHighlight() setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(chosen.x - 5, chosen.y - 5, 10, 10)] fill];
}
- (void)wheelClickedAt:(NSPoint)p inBounds:(NSRect)bounds {
    NSPoint c; double r, size;
    [self wheelGeometry:bounds center:&c radius:&r face:&size];
    const double dx = p.x - c.x, dy = p.y - c.y, distance = std::hypot(dx, dy);
    if (distance > r + 5 + size + 4) return;
    int chosen = -1;
    if (distance >= 0.2 * (r - 5)) {
        double degrees = std::atan2(dy, dx) * 180 / M_PI;
        if (degrees < 0) degrees += 360;
        const int nearest = int(std::lround(degrees / 45)) % 8 * 45;
        for (int i = 0; i < 8; ++i) if (kWheelDegrees[i] == nearest) chosen = kWheelFaces[i].emotion;
    }
    _emotion = chosen;
    _wheel.needsDisplay = YES;
    [self refreshPreview];
}

// --- page
- (void)idle:(NSTimer*)timer {
    _engine->pump();
    if (_session) _session->tick();
    if (_session && _session->wasReady()) _reconnectAttempt = 0;
    if (_scripts) _scripts->tick();
    if (!_typists.empty() && ++_typingTicks % 25 == 0) [self refreshNotice];
    const bool dark = CCTheme().dark;
    if (dark != _dark) {
        _dark = dark;
        [self forEachEngine:^(ComicEngine& art) { art.setDark(dark, CCTheme().background); }];
        [self refreshMembers];
        _wheel.needsDisplay = YES;
    }
    const NSSize visible = _pageScroll.contentSize;
    if (!NSEqualSizes(visible, _pageSize)) { _pageSize = visible; _pageDirty = true; }
    if (!_pageDirty || _textMode || _query >= 0 || _roomPane.hidden || visible.width < 10) return;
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
- (void)showHoverHint:(NSString*)hint {
    if (hint.length) {
        _hoveringHint = YES;
        _statusLabel.stringValue = [hint componentsSeparatedByString:@"\n"].firstObject ?: @"";
        return;
    }
    _hoveringHint = NO;
    if (!_statusResetTimer) [self updateStatusText];
}
- (void)flashStatus:(NSString*)text {
    NSString* line = [text componentsSeparatedByString:@"\n"].firstObject ?: @"";
    _hoveringHint = NO;
    _statusLabel.stringValue = line;
    [_statusResetTimer invalidate];
    __weak CCChatWindow* weakSelf = self;
    _statusResetTimer = [NSTimer scheduledTimerWithTimeInterval:4.5 repeats:NO block:^(NSTimer*) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        w->_statusResetTimer = nil;
        [w updateStatusText];
    }];
}
- (void)clearTransientStatus {
    if (!_statusResetTimer) return;
    [_statusResetTimer invalidate];
    _statusResetTimer = nil;
    [self updateStatusText];
}
- (void)appendStatus:(NSString*)text {
    [_statusLog line:CCLinePlain text:text];
    [self flashStatus:text];
}
- (void)updateCallVisibility {
    const BOOL show = (_session && _session->onyx() && RoomCall::available());
    if (_callTool) _callTool.hidden = !show;
    if (_callSeparator) _callSeparator.hidden = !show;
    if (gCallMenuItem) gCallMenuItem.hidden = !show;
    if (gCallMenuSep) gCallMenuSep.hidden = !show;
    _root.needsLayout = YES;
}
- (void)updateStatusText {
    std::string network = _session ? _session->networkName() : std::string{};
    if (network.empty()) network = _server.network.empty() ? _server.host : _server.network;
    const std::string room = _session ? _session->channel() : std::string{};
    if (!_session || !_connection) _statusLabel.stringValue = @"Now working offline.";
    else if (!_session->registered()) _statusLabel.stringValue = @"Attempting to connect. . .";
    else if (room.empty()) _statusLabel.stringValue = [NSString stringWithFormat:@"Online, but not in room.  Server: %@.", NS(network)];
    else _statusLabel.stringValue = [NSString stringWithFormat:@"Now chatting in room %@ on %@.", NS(room), NS(network)];
    if (_session && _connection && _session->registered() && !_server.tls) _tlsLabel.stringValue = @"Not encrypted";
    _root.needsLayout = YES;
}
- (void)updateTitle {
    [_statusResetTimer invalidate];
    _statusResetTimer = nil;
    [self updateStatusText];
    [self updateCallVisibility];
    [self refreshSidebar];
}

// --- room list and topic
- (IBAction)roomListAction:(id)sender {
    if (!_session || !_session->registered()) { [self appendStatus:@"Connect to a server first"]; return; }
    if (!_roomList) {
        _roomList = [[CCRoomList alloc] init];
        __weak CCChatWindow* weakSelf = self;
        _roomList.join = ^(NSString* room) {
            CCChatWindow* w = weakSelf;
            if (!w) return;
            [w joinRoom:STD(room)];
            [w.window makeKeyAndOrderFront:nil];
        };
        _roomList.refresh = ^{
            CCChatWindow* w = weakSelf;
            if (w && w->_session && w->_session->registered()) w->_session->listRooms();
        };
    }
    [_roomList showWindow:self];
    [_roomList begin];
    _session->listRooms();
}
- (IBAction)topicAction:(id)sender {
    if (!_session || _session->channel().empty()) { [self appendStatus:@"Join a room first"]; return; }
    [self ask:@"Room Topic" prompt:NS("New topic for " + _session->channel() + ":") value:@"" then:^(NSString* topic) {
        if (self->_session && topic.length && !self->_session->setTopic(STD(topic)))
            [self appendRoom:@"Only a room host can change the topic"];
    }];
}

// --- create room and room properties
- (CCRoomProperties*)properties {
    if (!_roomProperties) {
        _roomProperties = [[CCRoomProperties alloc] init];
        __weak CCChatWindow* weakSelf = self;
        __weak CCRoomProperties* form = _roomProperties;
        _roomProperties.apply = ^(NSString* name, NSString* topic, NSString* modes) {
            CCChatWindow* w = weakSelf;
            if (!w || !w->_session || !w->_session->registered()) return;
            if (form.creating) {
                std::string room = STD(name);
                if (room[0] != '#' && room[0] != '&') room = "#" + room;
                w->_createRoom = room;
                w->_createTopic = STD(topic);
                w->_createModes = STD(modes);
                [w joinRoom:room];
                [w.window makeKeyAndOrderFront:nil];
                return;
            }
            // The room the sheet was opened for, wherever you are now.
            const int at = [w roomAt:STD(form.room)];
            if (at < 0) return;
            [w activateRoom:size_t(at) keep:true];
            if (topic) w->_session->setTopic(STD(topic));
            if (modes.length) [w operatorDid:w->_session->setModes(STD(modes))];
        };
    }
    return _roomProperties;
}
- (IBAction)createRoomAction:(id)sender {
    if (!_session || !_session->registered()) { [self appendStatus:@"Connect to a server first"]; return; }
    [[self properties] showCreate];
}
- (IBAction)roomPropertiesAction:(id)sender {
    if (![self inRoom]) { [self appendStatus:@"Join a room first"]; return; }
    MacRoom& room = *_rooms[_active];
    [[self properties] showRoom:NS(_session->channel()) topic:NS(room.topic) operator:_session->isOperator()];
    _session->requestModes();
}
// You are in a room you asked to create: set it up, if it is yours.
- (void)finishCreating:(MacRoom*)room {
    if (_createRoom.empty() || strcasecmp(room->name.c_str(), _createRoom.c_str()) != 0) return;
    const std::string topic = std::move(_createTopic), modes = std::move(_createModes);
    _createRoom.clear();
    _createTopic.clear();
    _createModes.clear();
    if (room != _rooms[_active].get()) return;
    if (!_session->isOperator()) {
        [self appendRoom:@"That room already existed, so its settings were left alone"];
        return;
    }
    if (!topic.empty()) _session->setTopic(topic);
    if (!modes.empty()) _session->setModes(modes);
}

// --- notifications: who to be told about
- (IBAction)notificationsAction:(id)sender {
    [self makeNotifications];
    [_notifications showWindow:nil];
}
- (void)makeNotifications {
    if (!_notifications) {
        _notifications = [[CCNotifications alloc] initWithNicks:[Defaults() stringArrayForKey:@"watch"]];
        __weak CCChatWindow* weakSelf = self;
        __weak CCNotifications* list = _notifications;
        _notifications.changed = ^(NSString* nick, BOOL added) {
            [Defaults() setObject:[list.nicks copy] forKey:@"watch"];
            CCChatWindow* w = weakSelf;
            if (!w || !w->_session || !w->_session->registered()) return;
            if (!w->_session->monitorSupported()) { [w appendStatus:@"This server cannot tell you who is online"]; return; }
            w->_session->watch({STD(nick)}, added);
        };
        for (NSString* nick in _online) [_notifications nick:nick online:YES];
    }
}

// --- printing (the print panel also saves a PDF)
- (NSPrintOperation*)printOperation:(NSPrintInfo*)info {
    info.horizontalPagination = NSPrintingPaginationModeFit;
    info.verticalPagination = NSPrintingPaginationModeAutomatic;
    info.verticallyCentered = NO;
    info.leftMargin = info.rightMargin = info.topMargin = info.bottomMargin = 36;
    NSView* what = nil;
    if (_showingStatus || _textMode || _query >= 0) {
        const CGFloat width = info.paperSize.width - 72;
        NSTextView* text = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, width, 100)];
        text.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
        [text.textStorage setAttributedString:[[self frontLog] printable]];
        [text sizeToFit];
        what = text;
    } else {
        // Paper is white, whatever the window looks like.
        _engine->setDark(false);
        NSImage* strip = ImageOf(_engine->renderPage());
        _engine->setDark(_dark, CCTheme().background);
        _pageDirty = true;
        NSImageView* picture = [[NSImageView alloc] initWithFrame:NSMakeRect(0, 0, strip.size.width, strip.size.height)];
        picture.imageScaling = NSImageScaleAxesIndependently;
        picture.image = strip;
        what = picture;
    }
    return [NSPrintOperation printOperationWithView:what printInfo:info];
}
- (IBAction)printAction:(id)sender {
    [[self printOperation:[NSPrintInfo.sharedPrintInfo copy]] runOperationModalForWindow:self.window
        delegate:nil didRunSelector:nil contextInfo:nullptr];
}
- (IBAction)savePdfAction:(id)sender {
    NSSavePanel* panel = [NSSavePanel savePanel];
    panel.allowedContentTypes = @[UTTypePDF];
    panel.nameFieldStringValue = [NSString stringWithFormat:@"%@.pdf",
        _query >= 0 ? NS(_queries[size_t(_query)]->nick)
        : _showingStatus || _rooms[_active]->name.empty() ? @"comic-chat" : NS(_rooms[_active]->name)];
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
        if (response != NSModalResponseOK || !panel.URL) return;
        NSPrintInfo* info = [NSPrintInfo.sharedPrintInfo copy];
        info.jobDisposition = NSPrintSaveJob;
        info.dictionary[NSPrintJobSavingURL] = panel.URL;
        NSPrintOperation* op = [self printOperation:info];
        op.showsPrintPanel = NO;
        op.showsProgressPanel = NO;
        if (![op runOperation]) [self appendStatus:@"Could not save PDF"];
    }];
}

// --- the conversation's own commands
- (CCTranscript*)frontLog {
    return _showingStatus ? _statusLog : _query >= 0 ? _queries[size_t(_query)]->log : _rooms[_active]->log;
}
- (IBAction)clearHistoryAction:(id)sender {
    [[self frontLog] clear];
    if (!_showingStatus && _query < 0) {
        _engine->beginChannel(_session ? _session->nick() : std::string());
        for (const auto& nick : _memberNames) _engine->join(nick);
        _pageDirty = true;
    }
}
- (IBAction)saveConversationAction:(id)sender {
    NSString* text = [[self frontLog] plainText];
    NSSavePanel* panel = [NSSavePanel savePanel];
    panel.allowedContentTypes = @[UTTypePlainText];
    panel.nameFieldStringValue = [NSString stringWithFormat:@"%@.txt",
        _query >= 0 ? NS(_queries[size_t(_query)]->nick)
        : _showingStatus || _rooms[_active]->name.empty() ? @"status" : NS(_rooms[_active]->name)];
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
        NSError* error = nil;
        if (response == NSModalResponseOK && ![text writeToURL:panel.URL atomically:YES encoding:NSUTF8StringEncoding error:&error])
            [self appendStatus:error.localizedDescription ?: @"Could not save the conversation"];
    }];
}
- (IBAction)memberStyleAction:(NSMenuItem*)sender {
    _memberStyle = sender.tag;
    [Defaults() setInteger:_memberStyle forKey:@"memberStyle"];
    [self arrangeRoom];
}

// --- sending
- (void)sayAction:(id)sender { [self send:SpeechMode::say]; }
- (void)sendButton:(NSButton*)sender { [self send:SpeechMode(sender.tag)]; }
- (void)send:(SpeechMode)how {
    const std::string text = STD(_input.stringValue);
    // Whisper means a query window with that person: open it, and say there.
    if (how == SpeechMode::whisper && _query < 0) {
        const std::string nick = [self selectedMember];
        if (nick.empty() || (_session && nick == _session->nick())) {
            [self appendStatus:@"Choose who to whisper to in the member list"];
            return;  // the text stays in the box
        }
        if ([self openQuery:nick show:true] < 0 || text.empty()) return;
    }
    if (text.empty()) return;
    if (_history.empty() || _history.back() != text) _history.push_back(text);
    if (_history.size() > 100) _history.erase(_history.begin());
    _historyAt = _history.size();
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
    if (text[0] == '/' && _session && _session->registered()) {
        const auto space = text.find(' ');
        NSString* verb = NS(text.substr(1, space == std::string::npos ? std::string::npos : space - 1)).lowercaseString;
        if (_query >= 0 || [@[@"msg", @"query", @"away", @"back", @"whois", @"invite", @"join", @"nick", @"quote", @"raw", @"list",
               @"help", @"notice", @"mode", @"motd", @"close", @"ctcp"] containsObject:verb]) {
            [self command:text.substr(1)];
            _input.stringValue = @"";
            return;
        }
    }
    if (_query >= 0 && text[0] != '/') {
        if (!_session || !_session->registered()) { [[self frontLog] line:CCLineError text:@"Not connected"]; return; }
        const std::string nick = _queries[size_t(_query)]->nick;
        _session->sendPrivate(nick, text);
        [self private:nick text:text action:false mine:true];
        _input.stringValue = @"";
        return;
    }
    if (!_session || _session->channel().empty()) { [self appendStatus:@"Join a room first"]; return; }
    if (text[0] == '/') {
        [self command:text.substr(1)];
    } else if (!_editId.empty()) {
        if (!_session->editMessage(_editId, text))
            [self appendRoom:@"Could not edit that message here"];
        [self clearComposerMode];
    } else if (!_replyId.empty()) {
        std::string announcement;
        const std::string annotation = _textMode ? std::string()
            : _engine->annotate(_emotion, 0, announcement, true);
        if (!_session->reply(_replyId, text, annotation, announcement))
            [self appendRoom:@"Could not send reply here"];
        [self clearComposerMode];
    } else if (_session->groupRequired()) {
        std::string sealed = text;
        _protectedPending = text;
        if (![self protectedBridge].submit(sealed)) {
            CCWipeString(_protectedPending);
            [self appendRoom:@"Open Room › Protected Room… to verify this room and its epoch before sending"];
            return;
        }
        return;  // host.sent clears _input once sealed
    } else if (how == SpeechMode::action) {
        _session->say(text, how);
    } else {
        std::string announcement;
        const std::string annotation = _textMode ? std::string()
            : _engine->annotate(_emotion, how == SpeechMode::think ? 1 : 0, announcement, true);
        _session->say(text, _textMode ? SpeechMode::say : how, annotation, announcement);
    }
    if (_typingActive) { _typingActive = false; if (_session) _session->sendTyping(false); }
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
    const auto gap = rest.find(' ');
    const std::string first = rest.substr(0, gap);
    const std::string tail = gap == std::string::npos ? std::string() : rest.substr(gap + 1);
    if (verb == "me" && _query >= 0) {
        const std::string nick = _queries[size_t(_query)]->nick;
        _session->raw("PRIVMSG " + nick + " :\001ACTION " + rest + "\001");
        [self private:nick text:rest action:true mine:true];
    }
    else if (verb == "me") _session->say(rest, SpeechMode::action);
    else if (verb == "query" && !first.empty()) {
        if ([self openQuery:first show:true] >= 0 && !tail.empty()) {
            _session->sendPrivate(first, tail);
            [self private:first text:tail action:false mine:true];
        }
    }
    else if (verb == "msg" && !first.empty() && !tail.empty()) {
        _session->sendPrivate(first, tail);
        // In their query if one is open, else where you are.
        if (first[0] != '#' && [self queryAt:first] >= 0) [self private:first text:tail action:false mine:true];
        else [[self frontLog] line:CCLineOwn text:NS("-> *" + first + "* " + tail)];
    }
    else if (verb == "notice" && !first.empty() && !tail.empty()) {
        _session->raw("NOTICE " + first + " :" + tail);
        [[self frontLog] line:CCLineOwn text:NS("-> -" + first + "- " + tail)];
    }
    else if (verb == "close") [self closeQuery:_query];
    else if (verb == "ctcp" && !first.empty() && !tail.empty())
        _session->ctcp(first, STD([NS(tail.substr(0, tail.find(' '))) uppercaseString]));
    else if ((verb == "think" || verb == "action") && !rest.empty()) {
        if (verb == "action") { _session->say(rest, SpeechMode::action); return; }
        std::string announcement;
        const std::string annotation = _engine->annotate(_emotion, 1, announcement, !_textMode);
        _session->say(rest, SpeechMode::think, annotation, announcement);
    }
    else if (verb == "away") {
        NSString* saved = [Defaults() stringForKey:@"awayMessage"];
        _session->setAway(rest.empty() ? STD(saved.length ? saved : @"I am away from my computer") : rest);
    }
    else if (verb == "back") _session->setAway({});
    else if (verb == "whois" && !first.empty()) _session->whois(first);
    else if (verb == "invite" && !first.empty()) _session->invite(first, tail.substr(0, tail.find(' ')));
    else if (verb == "topic" && !rest.empty()) { if (!_session->setTopic(rest)) [self appendRoom:@"Only a room host can change the topic"]; }
    else if (verb == "kick" && !first.empty()) { if (!_session->kick(first, tail)) [self appendRoom:@"Only a room operator can do that"]; }
    else if (verb == "list") [self roomListAction:nil];
    else if (verb == "help") { [self appendStatus:NS(comic_help::kCommands)]; [self showStatus]; }
    else if (verb == "join") [self joinRoom:rest];
    else if (verb == "part" || verb == "leave") _session->part(rest.substr(0, rest.find(' ')));
    else if (verb == "nick") _session->raw("NICK " + rest);
    else if (verb == "quote" || verb == "raw") _session->raw(rest);
    else _session->raw(STD([NS(verb) uppercaseString]) + (rest.empty() ? "" : " " + rest));
}

// --- connection
- (void)closeConnection {
    _lagLabel.stringValue = @"";
    _root.needsLayout = YES;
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
    [self endProtected];
    _typists.clear();
    _typingActive = false;
    [self clearComposerMode];
    [self refreshNotice];
    if (_session) _session->disconnected(STD(reason));
    if (_scripts) _scripts->disconnected();
    [_online removeAllObjects];
    [_notifications forgetPresence];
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
        const bool pinned = w->_session && w->_session->pinnedCertificate();
        NSString* label = !verified ? @"TLS not verified" : pinned ? @"TLS verified (trusted certificate)" : @"TLS verified";
        if (pq) label = [label stringByAppendingString:@" · post-quantum"];
        std::string tip = protection;
        if (w->_session && !w->_session->serverFingerprint().empty()) {
            tip += std::string(verified ? "\nServer certificate SHA-256:\n"
                                        : "\nThe server certificate was NOT checked. Compare this SHA-256 fingerprint with the operator's:\n") +
                   w->_session->serverFingerprint();
        }
        if (w->_session && !w->_session->clientFingerprint().empty()) {
            label = [label stringByAppendingString:@" · client certificate"];
            tip += "\nClient certificate SHA-256 (CertFP):\n" + w->_session->clientFingerprint();
        }
        w->_tlsLabel.stringValue = label;
        w->_root.needsLayout = YES;
        w->_tlsLabel.toolTip = NS(tip);
        if (!verified && w->_session && !w->_session->serverFingerprint().empty()) {
            [w appendStatus:NS("Warning: " + w->_server.host + " presented a certificate that was not verified (SHA-256 " +
                               w->_session->serverFingerprint() +
                               "). To trust this server, enter the fingerprint in Connect › Pinned SHA-256.")];
        }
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
        [w finishCreating:room];
    };
    e.userJoined = [weakSelf](const std::string& nick) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        MacRoom* room = [w eventRoom];
        room->engine->join(nick);
        [w touched:room];
        if (room == w->_rooms[w->_active].get()) [w refreshMembers];
    };
    e.userLeft = [weakSelf](const std::string& nick, const std::string&) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        MacRoom* room = [w eventRoom];
        room->engine->leave(nick);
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
        }
        // A query follows the person to the new name.
        if (const NSInteger at = [w queryAt:from]; at >= 0 && [w queryAt:to] < 0) {
            w->_queries[size_t(at)]->nick = to;
            [w refreshTabs];
        }
        w->_pageDirty = true;
        [w refreshMembers];
        [w updateTitle];
    };
    e.message = [weakSelf](const std::string& nick, const std::string& text, bool action, bool) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        MacRoom* room = [w eventRoom];
        const std::string msgId = w->_session ? w->_session->messageId() : std::string();
        const std::string replyTo = w->_session ? w->_session->replyTo() : std::string();
        if (action) {
            room->engine->addAction(nick, text, msgId);
            [w log:room from:nick wire:text action:true msgId:msgId replyTo:replyTo];
        } else {
            room->engine->addMessage(nick, text, msgId);
            if (text.rfind("# Appears as ", 0) != 0) [w log:room from:nick wire:text action:false msgId:msgId replyTo:replyTo];
        }
        [w touched:room];
    };
    e.edited = [weakSelf](const std::string& nick, const std::string& msgId, const std::string& text) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        MacRoom* room = [w eventRoom];
        room->engine->editMessage(msgId, nick, text);
        std::string plain = text;
        if (plain.rfind("(#", 0) == 0)
            if (const auto end = plain.find(") "); end != std::string::npos) plain.erase(0, end + 2);
        [room->log editId:NS(msgId) text:NS(plain)];
        [w touched:room];
    };
    e.reaction = [weakSelf](const std::string& nick, const std::string& msgId, const std::string& emoji, bool add) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        MacRoom* room = [w eventRoom];
        [room->log reactId:NS(msgId) nick:NS(nick) emoji:NS(emoji) add:add];
    };
    e.removed = [weakSelf](const std::string& msgId) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        MacRoom* room = [w eventRoom];
        room->engine->removeMessage(msgId);
        [room->log removeId:NS(msgId)];
        if (w->_protected) w->_protected->discard(msgId);
        [w touched:room];
    };
    e.typing = [weakSelf](const std::string& nick, bool active) {
        CCChatWindow* w = weakSelf;
        if (!w || !w->_session) return;
        MacRoom* room = [w eventRoom];
        if (room != w->_rooms[w->_active].get()) return;
        if (strcasecmp(nick.c_str(), w->_session->nick().c_str()) == 0) return;
        if (active) w->_typists[nick] = std::chrono::steady_clock::now();
        else w->_typists.erase(nick);
        [w refreshNotice];
    };
    e.kicked = [weakSelf](const std::string&, const std::string& nick, const std::string&) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        MacRoom* room = [w eventRoom];
        room->engine->leave(nick);
        if (room == w->_rooms[w->_active].get()) [w refreshMembers];
    };
    e.modeChanged = [weakSelf](const std::string&, const std::string&) {
        CCChatWindow* w = weakSelf;
        if (w) [w refreshMembers];
    };
    e.echo = [weakSelf](const IrcSession::Events::Echo& line) { [weakSelf echo:line]; };
    e.memberChanged = [weakSelf] { [weakSelf refreshMembers]; };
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
        NSISO8601DateFormatter* precise = [[NSISO8601DateFormatter alloc] init];
        precise.formatOptions = NSISO8601DateFormatWithInternetDateTime | NSISO8601DateFormatWithFractionalSeconds;
        NSISO8601DateFormatter* plain = [[NSISO8601DateFormatter alloc] init];
        CCTranscript* older = [[CCTranscript alloc] init];
        for (const auto& entry : entries) {
            if (entry.text.rfind("# Appears as ", 0) == 0 || comic_data::is_backdrop(entry.text)) continue;
            NSDate* when = [precise dateFromString:NS(entry.time)] ?: [plain dateFromString:NS(entry.time)];
            std::string text = entry.text;
            const bool action = text.rfind("\001ACTION ", 0) == 0;
            if (action) {
                text = text.substr(8);
                if (!text.empty() && text.back() == '\001') text.pop_back();
            } else if (text.rfind("(#", 0) == 0) {
                if (const auto end = text.find(") "); end != std::string::npos) text.erase(0, end + 2);
            }
            [older message:NS(entry.sender) text:NS(text) action:action me:nil rank:nil time:when];
        }
        if (older.storage.length) {
            [older line:CCLineInfo text:@"End of earlier messages"];
            [room->log prepend:older];
        }
        if (w->_protected) w->_protected->history(entries);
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
        if (!w || !w->_session) return;
        if (w->_protected) w->_protected->receive(m, w->_session->nick());
        if (!w->_call) return;
        const std::string owner = m.prefix.substr(0, m.prefix.find('!'));
        const bool accountChanged =
            ((m.command == "900" || m.command == "901") && m.prefix == w->_session->serverName()) ||
            (m.command == "ACCOUNT" && strcasecmp(owner.c_str(), w->_session->nick().c_str()) == 0);
        if (accountChanged || ![w callAllowed]) { [w endCall:@"Left the call"]; return; }
        w->_call->receive(m);
    };
    // Text mode is a plain IRC client: it announces no character.
    e.announce = [weakSelf]() -> std::string {
        CCChatWindow* w = weakSelf; return w && !w->_textMode ? [w eventRoom]->engine->announcement() : std::string(); };
    e.character = [weakSelf]() -> std::string {
        CCChatWindow* w = weakSelf; return w && !w->_textMode ? [w eventRoom]->engine->characterName() : std::string(); };
    e.profile = []() -> std::string { return STD([Defaults() stringForKey:@"profile"]); };
    e.profileArrived = [weakSelf](const std::string& nick, const std::string& profile) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        [w appendRoom:NS(nick + "'s profile:  " + profile)];
    };
    e.privateMessage = [weakSelf](const std::string& from, const std::string& text, bool action) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        [w private:from text:text action:action mine:false];
        if (!NSApp.active) [NSApp requestUserAttention:NSInformationalRequest];
    };
    e.roomModes = [weakSelf](const std::string& room, const std::string& modes, const std::vector<std::string>& arguments) {
        CCChatWindow* w = weakSelf;
        if (!w || !w->_roomProperties || [w->_roomProperties.room caseInsensitiveCompare:NS(room)] != NSOrderedSame) return;
        NSMutableArray<NSString*>* values = [NSMutableArray array];
        for (const auto& value : arguments) [values addObject:NS(value)];
        [w->_roomProperties modes:NS(modes) arguments:values];
    };
    e.topic = [weakSelf](const std::string& setter, const std::string& text) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        MacRoom* room = [w eventRoom];
        room->topic = text;
        if (setter.empty()) room->topicBy.clear();  // who set it follows (333)
        if (room == w->_rooms[w->_active].get() && w->_query < 0) {
            w->_topicPane.setBy = room->topicBy.empty() ? nil : NS(room->topicBy);
            w->_topicPane.topic = text.empty() ? nil : NS(room->engine->plainText(text));
        }
    };
    e.topicSet = [weakSelf](const std::string& name, const std::string& setter, long long when) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        const int at = [w roomAt:name];
        if (at < 0) return;
        NSString* by = NS("Set by " + setter);
        if (when > 0) {
            NSDateFormatter* date = [[NSDateFormatter alloc] init];
            date.dateFormat = @"EEE d MMM yyyy 'at' HH:mm";
            by = [by stringByAppendingFormat:@" on %@", [date stringFromDate:[NSDate dateWithTimeIntervalSince1970:when]]];
        }
        w->_rooms[size_t(at)]->topicBy = STD(by);
        if (size_t(at) == w->_active && w->_query < 0) {
            w->_topicPane.setBy = by;
            w->_topicPane.topic = w->_topicPane.topic;
        }
    };
    e.lag = [weakSelf](int milliseconds) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        w->_lagLabel.stringValue = [NSString stringWithFormat:@"Lag %d ms", milliseconds];
        w->_root.needsLayout = YES;
    };
    e.listBegin = [weakSelf] { CCChatWindow* w = weakSelf; if (w) [w->_roomList begin]; };
    e.listEntry = [weakSelf](const std::string& room, int people, const std::string& topic) {
        CCChatWindow* w = weakSelf;
        if (w) [w->_roomList add:NS(room) people:people topic:NS(topic)];
    };
    e.listEnd = [weakSelf] { CCChatWindow* w = weakSelf; if (w) [w->_roomList end]; };
    e.away = [weakSelf](bool away) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        w->_away = away;
        w->_awayTool.checked = away;
    };
    e.watched = [weakSelf](const std::string& nick, bool online) {
        CCChatWindow* w = weakSelf;
        if (!w) return;
        if (online) [w->_online addObject:NS(nick)];
        else [w->_online removeObject:NS(nick)];
        [w->_notifications nick:NS(nick) online:online];
        [w appendStatus:NS(nick + (online ? " is online" : " went offline"))];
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
    options.protectedRooms = true;
    options.account = target.account;
    options.mechanism = target.mechanism;
    options.realName = STD([Defaults() stringForKey:@"realName"] ?: @"");
    options.ident = STD([Defaults() stringForKey:@"ident"] ?: @"");
    if (target.tls && !target.pin.empty()) options.pinned = parseFingerprint(target.pin);
    if (target.tls && !target.certificate.empty()) {
        std::ifstream file(target.certificate, std::ios::binary);
        if (file) {
            std::ostringstream buf;
            buf << file.rdbuf();
            options.identityPem = buf.str();
        } else {
            [self appendStatus:NS("Could not read client certificate file: " + target.certificate)];
        }
    }
    for (NSString* watched in [Defaults() stringArrayForKey:@"watch"]) options.watch.push_back(STD(watched));
    _createRoom.clear();
    [_online removeAllObjects];
    [_notifications forgetPresence];
    if (!again) {
        while (!_queries.empty()) [self closeQuery:NSInteger(_queries.size()) - 1];
    }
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
    if (menu != _memberGrid.menu) return;
    [menu removeAllItems];
    const std::string nick = [self selectedMember];
    if (!nick.empty()) [self fillMemberMenu:menu for:nick];
}
- (void)fillMemberMenu:(NSMenu*)menu for:(const std::string&)nick {
    menu.autoenablesItems = NO;
    auto add = [&](NSMenu* into, NSString* title, SEL action) {
        NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:@""];
        item.target = self;
        item.representedObject = NS(nick);
        [into addItem:item];
        return item;
    };
    auto submenu = [&](NSString* title) {
        NSMenuItem* holder = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
        holder.submenu = [[NSMenu alloc] initWithTitle:title];
        holder.submenu.autoenablesItems = NO;
        [menu addItem:holder];
        return holder.submenu;
    };
    const bool isMe = _session && strcasecmp(nick.c_str(), _session->nick().c_str()) == 0;
    NSMenuItem* header = [menu addItemWithTitle:NS(nick) action:nil keyEquivalent:@""];
    header.enabled = NO;
    [menu addItem:NSMenuItem.separatorItem];
    add(menu, @"Query", @selector(queryAction:)).enabled = !isMe;
    add(menu, @"Whois", @selector(identityAction:));
    add(menu, @"Get Profile", @selector(getProfileAction:));
    NSMenu* ctcp = submenu(@"CTCP");
    add(ctcp, @"Ping", @selector(ctcpAction:)).tag = 0;
    add(ctcp, @"Version", @selector(ctcpAction:)).tag = 1;
    add(ctcp, @"Time", @selector(ctcpAction:)).tag = 2;
    [menu addItem:NSMenuItem.separatorItem];
    add(menu, _menuIgnores.count(nick) ? @"Stop Ignoring" : @"Ignore", @selector(ignoreAction:)).enabled = !isMe;
    add(menu, @"Add to Notifications", @selector(notifyAction:)).enabled = !isMe;
    add(menu, @"Invite…", @selector(inviteAction:)).enabled = !isMe;
    NSMenu* control = submenu(@"Control");
    const bool op = _session && _session->isOperator();
    for (NSArray* row in @[@[@"Op", @"opAction:"], @[@"Deop", @"deopAction:"], @[@"Voice", @"voiceAction:"],
                           @[@"Devoice", @"devoiceAction:"], @[@"Kick…", @"kickAction:"], @[@"Ban", @"banAction:"]])
        add(control, row[0], NSSelectorFromString(row[1])).enabled = op;
    NSMenu* scripted = [[NSMenu alloc] initWithTitle:@""];
    if ([self fillMenu:scripted kind:"nicklist" selection:std::vector<std::string>(1, nick)]) {
        [menu addItem:NSMenuItem.separatorItem];
        for (NSMenuItem* item in [scripted.itemArray copy]) {
            [scripted removeItem:item];
            [menu addItem:item];
        }
    }
}
- (NSMenu*)menuForMember:(NSInteger)index {
    if (index < 0 || size_t(index) >= _memberNames.size()) return nil;
    NSMenu* menu = [[NSMenu alloc] initWithTitle:NS(_memberNames[size_t(index)])];
    [self fillMemberMenu:menu for:_memberNames[size_t(index)]];
    return menu;
}
// A name in the text: its menu, if it is someone you know of here.
- (NSMenu*)menuForName:(NSString*)name {
    std::string nick;
    if (_query >= 0 && strcasecmp(_queries[size_t(_query)]->nick.c_str(), name.UTF8String) == 0) nick = _queries[size_t(_query)]->nick;
    else if (!_showingStatus && _query < 0)
        for (const auto& member : _memberNames)
            if (strcasecmp(member.c_str(), name.UTF8String) == 0) nick = member;
    if (nick.empty()) return nil;
    NSMenu* menu = [[NSMenu alloc] initWithTitle:NS(nick)];
    [self fillMemberMenu:menu for:nick];
    return menu;
}
- (IBAction)ctcpAction:(id)sender {
    const std::string nick = [self memberFor:sender];
    if (![self online:nick]) return;
    const char* command = [sender tag] == 1 ? "VERSION" : [sender tag] == 2 ? "TIME" : "PING";
    _session->ctcp(nick, command);
    [[self frontLog] line:CCLineOwn text:NS("-> [" + nick + "] " + command)];
}
- (IBAction)notifyAction:(id)sender {
    const std::string nick = [self memberFor:sender];
    if (![self online:nick]) return;
    [self makeNotifications];
    [_notifications add:NS(nick)];
    [[self frontLog] line:CCLineInfo text:NS(nick + " is on your notification list")];
}
- (IBAction)devoiceAction:(id)sender { [self mode:"-v" for:sender]; }
// The member a command means: the one its menu item names, else the selected one.
- (std::string)memberFor:(id)sender {
    if ([sender isKindOfClass:NSMenuItem.class] && [[sender representedObject] isKindOfClass:NSString.class])
        return STD([sender representedObject]);
    return [self selectedMember];
}
- (bool)online:(const std::string&)nick {
    if (!_session || !_session->registered()) { [self flashStatus:@"Connect to a server first"]; return false; }
    if (nick.empty()) { [self flashStatus:@"Choose a member first"]; return false; }
    return true;
}
- (IBAction)identityAction:(id)sender {
    if (!_session || !_session->registered()) { [self flashStatus:@"Connect to a server first"]; return; }
    const std::string nick = [self memberFor:sender];
    if (!nick.empty()) {
        [self clearTransientStatus];
        _session->whois(nick);
        return;
    }
    __weak CCChatWindow* weakSelf = self;
    [self ask:@"Whois" prompt:@"Nickname to look up:" value:@"" then:^(NSString* answer) {
        CCChatWindow* w = weakSelf;
        const std::string target = STD([answer stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
        if (w && w->_session && w->_session->registered() && !target.empty()) w->_session->whois(target);
    }];
}
- (void)toggleIgnoreNick:(const std::string&)nick {
    if (!_session || !_session->registered() || nick.empty() || nick == _session->nick()) return;
    if (const auto found = _menuIgnores.find(nick); found != _menuIgnores.end()) {
        _flood.unignore(found->second);
        _menuIgnores.erase(found);
        [self appendRoom:NS("You are no longer ignoring " + nick)];
        [self refreshMembers];
    } else {
        const std::string mask = _flood.ignore(nick, 0, "by you");
        _menuIgnores[nick] = mask.empty() ? nick : mask;
        [self appendRoom:NS("Ignoring " + nick)];
        [self refreshMembers];
    }
}
- (IBAction)ignoreAction:(id)sender {
    if (!_session || !_session->registered()) { [self flashStatus:@"Connect to a server first"]; return; }
    const std::string nick = [self memberFor:sender];
    if (!nick.empty()) {
        [self clearTransientStatus];
        [self toggleIgnoreNick:nick];
        return;
    }
    __weak CCChatWindow* weakSelf = self;
    [self ask:@"Ignore" prompt:@"Nickname to ignore, or to stop ignoring:" value:@"" then:^(NSString* answer) {
        CCChatWindow* w = weakSelf;
        const std::string target = STD([answer stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
        if (w && !target.empty()) [w toggleIgnoreNick:target];
    }];
}
- (IBAction)inviteAction:(id)sender {
    const std::string nick = [self memberFor:sender];
    if (![self online:nick]) return;
    [self ask:@"Invite" prompt:NS("Invite " + nick + " to the room:") value:NS(_session->channel()) then:^(NSString* room) {
        if (self->_session && room.length) self->_session->invite(nick, STD(room));
    }];
}
- (void)operatorDid:(bool)done {
    if (!done) [self appendRoom:@"Only room hosts can do that"];
}
- (IBAction)kickAction:(id)sender {
    const std::string nick = [self memberFor:sender];
    if (![self online:nick]) return;
    [self ask:@"Kick" prompt:NS("Reason for kicking " + nick + " (optional):") value:@"" then:^(NSString* reason) {
        if (self->_session) [self operatorDid:self->_session->kick(nick, STD(reason))];
    }];
}
- (IBAction)banAction:(id)sender {
    const std::string nick = [self memberFor:sender];
    if ([self online:nick]) [self operatorDid:_session->ban(nick)];
}
- (void)mode:(const char*)mode for:(id)sender {
    const std::string nick = [self memberFor:sender];
    if ([self online:nick]) [self operatorDid:_session->memberMode(nick, mode)];
}
- (IBAction)opAction:(id)sender { [self mode:"+o" for:sender]; }
- (IBAction)deopAction:(id)sender { [self mode:"-o" for:sender]; }
- (IBAction)voiceAction:(id)sender { [self mode:"+v" for:sender]; }
- (void)ask:(NSString*)title prompt:(NSString*)prompt value:(NSString*)value then:(void (^)(NSString*))apply {
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = title;
    alert.informativeText = prompt;
    NSTextField* field = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 300, 24)];
    field.stringValue = value;
    alert.accessoryView = field;
    [alert addButtonWithTitle:@"OK"];
    [alert addButtonWithTitle:@"Cancel"];
    alert.window.initialFirstResponder = field;
    [alert beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
        if (response == NSAlertFirstButtonReturn) apply(field.stringValue);
    }];
}
- (IBAction)awayAction:(id)sender {
    if (!_session || !_session->registered()) { [self appendStatus:@"Connect to a server first"]; return; }
    if (_away) {
        _session->setAway({});
        _away = false;
        _awayTool.checked = NO;
        return;
    }
    [self ask:@"Away from Keyboard" prompt:@"Away message:" value:@"Away from keyboard" then:^(NSString* message) {
        if (!self->_session || !message.length) return;
        self->_session->setAway(STD(message));
        self->_away = true;
        self->_awayTool.checked = YES;
    }];
}
- (IBAction)favoritesMenu:(id)sender {
    NSMenu* menu = [[NSMenu alloc] initWithTitle:@"Favorites"];
    [menu addItemWithTitle:@"Add to Favorites" action:@selector(favoriteAction:) keyEquivalent:@""].target = self;
    [menu addItemWithTitle:@"Open Favorites…" action:@selector(openFavoritesAction:) keyEquivalent:@""].target = self;
    [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, NSHeight(_favoriteTool.bounds) + 4) inView:_favoriteTool];
}

// --- format: the classic control codes, around the selection or at the caret
- (void)insertCode:(NSString*)code wrap:(bool)wrap {
    [self.window makeFirstResponder:_input];
    NSText* editor = _input.currentEditor;
    if (!editor) return;
    const NSRange chosen = editor.selectedRange;
    if (wrap && chosen.length) {
        NSString* inside = [editor.string substringWithRange:chosen];
        [editor replaceCharactersInRange:chosen withString:[NSString stringWithFormat:@"%@%@%@", code, inside, code]];
    } else {
        [editor replaceCharactersInRange:chosen withString:code];
        editor.selectedRange = NSMakeRange(chosen.location + code.length, 0);
    }
    _input.stringValue = [editor.string copy];
}
- (IBAction)boldAction:(id)sender { [self insertCode:@"\x02" wrap:true]; }
- (IBAction)italicAction:(id)sender { [self insertCode:@"\x1d" wrap:true]; }
- (IBAction)underlineAction:(id)sender { [self insertCode:@"\x1f" wrap:true]; }
- (IBAction)colorMenu:(id)sender {
    NSArray<NSString*>* names = @[@"White", @"Black", @"Navy", @"Green", @"Red", @"Brown", @"Purple", @"Orange",
        @"Yellow", @"Light Green", @"Teal", @"Cyan", @"Blue", @"Pink", @"Grey", @"Light Grey"];
    NSMenu* menu = [[NSMenu alloc] initWithTitle:@"Color"];
    for (NSUInteger i = 0; i < names.count; ++i) {
        NSMenuItem* item = [menu addItemWithTitle:names[i] action:@selector(colorChosen:) keyEquivalent:@""];
        item.target = self;
        item.tag = NSInteger(i);
    }
    NSView* from = _sayBar.formats.lastObject;
    [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, -4) inView:from];
}
- (IBAction)colorChosen:(id)sender { [self insertCode:[NSString stringWithFormat:@"\x03%02ld", (long)[sender tag]] wrap:false]; }

// --- protected Onyx rooms
- (ProtectedBridge&)protectedBridge {
    if (_protected) return *_protected;
    __weak CCChatWindow* weak = self;
    ProtectedBridge::Host host;
    host.verified = [weak](ProtectedBridge::Scope& scope) {
        CCChatWindow* w = weak;
        if (!w || !w->_session || !w->_session->groupVerified()) return false;
        scope = {w->_server.host, std::uint16_t(w->_server.port), w->_session->serverName(),
                 w->_session->account(), w->_session->nick()};
        return true;
    };
    host.capable = [weak] { CCChatWindow* w = weak; return w && w->_session && w->_session->groupCapable(); };
    host.required = [weak] { CCChatWindow* w = weak; return w && w->_session && w->_session->groupRequired(); };
    host.channel = [weak] { CCChatWindow* w = weak; return w && w->_session ? w->_session->channel() : std::string(); };
    host.requestCaps = [weak] { CCChatWindow* w = weak; return w && w->_session && w->_session->requestGroupFeatures(); };
    host.command = [weak](const std::string& line) {
        CCChatWindow* w = weak; return w && w->_session && w->_session->sendOnyxCommand(line);
    };
    host.sealed = [weak](const std::string& line) {
        CCChatWindow* w = weak; return w && w->_session && w->_session->sendSealed(line);
    };
    host.holdPolicy = [weak] { CCChatWindow* w = weak; if (w && w->_session) w->_session->holdPolicy(); };
    host.readPolicy = [weak] { CCChatWindow* w = weak; if (w && w->_session) w->_session->readPolicy(); };
    host.refreshHistory = [weak] { CCChatWindow* w = weak; return w && w->_session && w->_session->requestHistory(); };
    host.show = [weak](const std::string& sender, const std::string& text, const std::string& time,
                       const std::string&, bool historical) {
        CCChatWindow* w = weak;
        if (!w) return;
        if (!w->_protectedConversation) w->_protectedConversation = [[CCProtectedConversationWindow alloc] init];
        [w->_protectedConversation appendSender:NS(sender) text:NS(text) time:NS(time) historical:historical];
        [w->_protectedConversation showForRoom:w->_session ? NS(w->_session->channel()) : @""];
    };
    host.clearShown = [weak](bool historicalOnly) {
        CCChatWindow* w = weak;
        if (w && w->_protectedConversation) [w->_protectedConversation clearMessages:historicalOnly];
    };
    host.confirm = [weak](const std::string& title, const std::string& text, std::function<void()> yes) {
        CCChatWindow* w = weak;
        if (!w) return;
        NSAlert* alert = [[NSAlert alloc] init];
        alert.messageText = NS(title);
        alert.informativeText = NS(text);
        [alert addButtonWithTitle:@"No"];
        [alert addButtonWithTitle:@"Yes"];
        NSWindow* parent = w->_protectedDevicesPanel.window.visible ? w->_protectedDevicesPanel.window : w.window;
        [alert beginSheetModalForWindow:parent completionHandler:^(NSModalResponse response) {
            if (response == NSAlertSecondButtonReturn && yes) yes();
        }];
    };
    host.sent = [weak] {
        CCChatWindow* w = weak;
        if (!w) return;
        if (!w->_protectedPending.empty() && STD(w->_input.stringValue) == w->_protectedPending)
            w->_input.stringValue = @"";
        CCWipeString(w->_protectedPending);
        w->_statusLabel.stringValue = @"Sent, encrypted for the room's members";
    };
    NSString* support = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject;
    NSString* backupPath = [support stringByAppendingPathComponent:@"Comic Chat/room-key-backups"];
    [NSFileManager.defaultManager createDirectoryAtPath:backupPath withIntermediateDirectories:YES
                                             attributes:@{NSFilePosixPermissions: @0700} error:nil];
    _protected = std::make_unique<ProtectedBridge>(std::move(host), STD(backupPath));
    return *_protected;
}
- (void)endProtected {
    [_protectedRoomPanel close];
    [_protectedDevicesPanel close];
    _protectedRoomPanel = nil;
    _protectedDevicesPanel = nil;
    [_protectedConversation close];
    _protectedConversation = nil;
    if (_protected) _protected->reset();
    CCWipeString(_protectedPending);
}
- (void)showProtectedForm:(ProtectedBridge::Form)form {
    if (!_session || !_session->groupVerified()) {
        [self appendStatus:@"Protected rooms require signing in to an Onyx account over TLS with a verified certificate"];
        return;
    }
    ProtectedBridge& bridge = [self protectedBridge];
    if (!bridge.present(form)) {
        [self appendStatus:@"Could not open the Onyx protected form for this connection"];
        return;
    }
    const bool isRoom = form == ProtectedBridge::Form::room;
    CCProtectedFormPanel* __strong* slot = isRoom ? &_protectedRoomPanel : &_protectedDevicesPanel;
    if (!*slot) {
        NSString* title = isRoom ? NS("Protected Onyx room · " + _session->channel()) : @"Verify Onyx devices";
        *slot = [[CCProtectedFormPanel alloc] initWithBridge:&bridge form:form title:title];
    } else if (isRoom) {
        (*slot).window.title = NS("Protected Onyx room · " + _session->channel());
    }
    [*slot presentOver:self.window];
}
- (IBAction)protectedRoomAction:(id)sender { [self showProtectedForm:ProtectedBridge::Form::room]; }
- (IBAction)verifyDevicesAction:(id)sender { [self showProtectedForm:ProtectedBridge::Form::devices]; }

// --- typing indicator + reply/edit banner
- (void)refreshNotice {
    const auto now = std::chrono::steady_clock::now();
    for (auto it = _typists.begin(); it != _typists.end();) {
        if (now - it->second > std::chrono::seconds(6)) it = _typists.erase(it);
        else ++it;
    }
    NSString* text = @"";
    if (!_editId.empty()) {
        text = @"Editing message (press Esc to cancel)";
    } else if (!_replyId.empty()) {
        text = NS("Replying to " + _replyNick + " (press Esc to cancel)");
    } else if (!_typists.empty()) {
        std::vector<std::string> names;
        for (const auto& [who, _] : _typists) names.push_back(who);
        text = names.size() == 1 ? NS(names[0] + " is typing…")
             : names.size() == 2 ? NS(names[0] + " and " + names[1] + " are typing…")
             : @"Several people are typing…";
    }
    const BOOL show = text.length > 0;
    const BOOL changed = _noticeLabel.hidden == show || ![_noticeLabel.stringValue isEqualToString:text];
    _noticeLabel.stringValue = text;
    _noticeLabel.hidden = !show;
    if (changed) _root.needsLayout = YES;
}
- (void)clearComposerMode {
    _replyId.clear();
    _replyNick.clear();
    _editId.clear();
    [self refreshNotice];
}
- (void)controlTextDidChange:(NSNotification*)note {
    if (note.object != _input || !_session || _showingStatus || _query >= 0) return;
    const bool shareTyping = [Defaults() objectForKey:@"shareTyping"] ? [Defaults() boolForKey:@"shareTyping"] : YES;
    if (!shareTyping || !_session->canSpeak()) { _typingActive = false; return; }
    const std::string draft = STD(_input.stringValue);
    const bool typing = draft.find_first_not_of(" \t") != std::string::npos && draft[0] != '/';
    const auto now = std::chrono::steady_clock::now();
    if (typing && (!_typingActive || now - _typingSent > std::chrono::seconds(3))) {
        if (_session->sendTyping(true)) { _typingActive = true; _typingSent = now; }
    } else if (!typing && _typingActive) {
        _typingActive = false;
        _session->sendTyping(false);
    }
}

// --- message actions (IRCv3 message-tags)
- (NSMenu*)menuForMessage:(NSString*)msgId {
    if (_showingStatus || _query >= 0 || !msgId.length || !_session) return nil;
    CCRecord* r = [_rooms[_active]->log recordForId:msgId];
    if (!r) return nil;
    NSMenu* menu = [[NSMenu alloc] initWithTitle:@"Message"];
    menu.autoenablesItems = NO;
    auto add = [&](NSMenu* target, NSString* title, SEL action, id obj) {
        NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:@""];
        item.target = self;
        item.representedObject = obj;
        [target addItem:item];
        return item;
    };
    add(menu, @"Reply", @selector(replyAction:), msgId).enabled = _session->canTag();
    NSMenuItem* reactHolder = [[NSMenuItem alloc] initWithTitle:@"React" action:nil keyEquivalent:@""];
    NSMenu* reactMenu = [[NSMenu alloc] initWithTitle:@"React"];
    reactMenu.autoenablesItems = NO;
    for (NSString* emoji in @[@"👍", @"❤️", @"😂", @"🎉", @"👀", @"🔥"]) {
        NSMenuItem* ri = add(reactMenu, emoji, @selector(reactAction:), @[msgId, emoji]);
        ri.enabled = _session->canTag();
    }
    reactHolder.submenu = reactMenu;
    reactHolder.enabled = _session->canTag();
    [menu addItem:reactHolder];
    if (r.mine) add(menu, @"Edit Message", @selector(editMessageAction:), msgId).enabled = _session->canEdit();
    add(menu, @"Remove for Everyone…", @selector(removeMessageAction:), msgId).enabled = _session->canRemove();
    [menu addItem:NSMenuItem.separatorItem];
    add(menu, @"Copy Message Text", @selector(copyMessageAction:), r.text ?: @"");
    NSMenu* scripted = [[NSMenu alloc] initWithTitle:@""];
    if ([self fillMenu:scripted kind:"channel" selection:{}]) {
        [menu addItem:NSMenuItem.separatorItem];
        for (NSMenuItem* item in [scripted.itemArray copy]) { [scripted removeItem:item]; [menu addItem:item]; }
    }
    return menu;
}
- (NSMenu*)contextScriptMenu {
    if (!_scripts) return nil;
    const char* kind = _showingStatus ? "status" : (_query >= 0 ? "query" : "channel");
    std::vector<std::string> sel;
    if (_query >= 0 && size_t(_query) < _queries.size()) sel.push_back(_queries[size_t(_query)]->nick);
    NSMenu* menu = [[NSMenu alloc] initWithTitle:@""];
    return [self fillMenu:menu kind:kind selection:sel] ? menu : nil;
}
- (IBAction)replyAction:(NSMenuItem*)sender {
    NSString* msgId = sender.representedObject;
    CCRecord* r = [_rooms[_active]->log recordForId:msgId];
    if (!r) return;
    _editId.clear();
    _replyId = STD(msgId);
    _replyNick = STD(r.nick);
    [self refreshNotice];
    [self.window makeFirstResponder:_input];
}
- (IBAction)reactAction:(NSMenuItem*)sender {
    NSArray* pair = sender.representedObject;
    if (!_session || pair.count != 2) return;
    NSString* msgId = pair[0];
    NSString* emoji = pair[1];
    CCRecord* r = [_rooms[_active]->log recordForId:msgId];
    bool already = false;
    if (r && r.reactions[emoji]) {
        NSString* me = NS(_session->nick());
        for (NSString* who in r.reactions[emoji])
            if ([who caseInsensitiveCompare:me] == NSOrderedSame) already = true;
    }
    _session->react(STD(msgId), STD(emoji), !already);
}
- (IBAction)editMessageAction:(NSMenuItem*)sender {
    NSString* msgId = sender.representedObject;
    CCRecord* r = [_rooms[_active]->log recordForId:msgId];
    if (!r) return;
    _replyId.clear();
    _replyNick.clear();
    _editId = STD(msgId);
    _input.stringValue = r.text ?: @"";
    [self refreshNotice];
    [self.window makeFirstResponder:_input];
}
- (IBAction)removeMessageAction:(NSMenuItem*)sender {
    NSString* msgId = sender.representedObject;
    if (!_session || !msgId.length) return;
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = @"Remove message for everyone?";
    alert.informativeText = @"This asks the server to redact the selected message for all members in the room.";
    [alert addButtonWithTitle:@"Cancel"];
    [alert addButtonWithTitle:@"Remove"];
    [alert beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
        if (response == NSAlertSecondButtonReturn && self->_session) self->_session->removeMessage(STD(msgId));
    }];
}
- (IBAction)copyMessageAction:(NSMenuItem*)sender {
    NSString* text = sender.representedObject;
    if (!text) return;
    NSPasteboard* pb = NSPasteboard.generalPasteboard;
    [pb clearContents];
    [pb setString:text forType:NSPasteboardTypeString];
}

// --- room history, read marker, and comic font
- (IBAction)loadOlderAction:(id)sender {
    if (_session && !_session->requestHistory())
        [self appendRoom:@"No earlier messages are available from this server"];
}
- (IBAction)markReadAction:(id)sender {
    if (_session && _session->markRead())
        _statusLabel.stringValue = @"Marked room read";
}
- (IBAction)comicFontAction:(id)sender {
    NSFontManager* mgr = NSFontManager.sharedFontManager;
    NSFont* current = [NSFont fontWithName:NS(_engine->comicFontFamily()) size:_engine->comicFontPoints()]
                   ?: [NSFont systemFontOfSize:12];
    [mgr setSelectedFont:current isMultiple:NO];
    mgr.target = self;
    [mgr orderFrontFontPanel:self];
}
- (void)changeFont:(NSFontManager*)sender {
    NSFont* current = [NSFont fontWithName:NS(_engine->comicFontFamily()) size:_engine->comicFontPoints()]
                   ?: [NSFont systemFontOfSize:12];
    NSFont* chosen = [sender convertFont:current];
    if (!chosen) return;
    const std::string family = STD(chosen.familyName ?: chosen.fontName);
    const double points = std::clamp(double(chosen.pointSize), 6.0, 72.0);
    [Defaults() setObject:NS(family) forKey:@"comicFontFamily"];
    [Defaults() setDouble:points forKey:@"comicFontPoints"];
    [self forEachEngine:^(ComicEngine& art) { art.setComicFont(family, points); }];
}

// --- the say box: up and down walk what you sent; Escape cancels reply/edit
- (BOOL)control:(NSControl*)control textView:(NSTextView*)textView doCommandBySelector:(SEL)command {
    if (control != _input) return NO;
    if (command == @selector(cancelOperation:) && (!_replyId.empty() || !_editId.empty())) {
        [self clearComposerMode];
        return YES;
    }
    if (_history.empty()) return NO;
    if (command == @selector(moveUp:)) { if (_historyAt > 0) --_historyAt; }
    else if (command == @selector(moveDown:)) { if (_historyAt < _history.size()) ++_historyAt; }
    else return NO;
    textView.string = _historyAt < _history.size() ? NS(_history[_historyAt]) : @"";
    textView.selectedRange = NSMakeRange(textView.string.length, 0);
    return YES;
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
- (IBAction)selectedProfileAction:(id)sender {
    const std::string nick = [self selectedMember];
    if (![self online:nick]) return;
    NSMenuItem* item = [[NSMenuItem alloc] init];
    item.representedObject = NS(nick);
    [self getProfileAction:item];
}
// A line in the room's transcript, or the status view outside a room.
- (void)appendRoom:(NSString*)line {
    [[self frontLog] line:CCLineInfo text:line];
    _statusLabel.stringValue = [line componentsSeparatedByString:@"\n"].firstObject;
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
    if (item.action == @selector(voiceAction:) || item.action == @selector(devoiceAction:)) return _session && _session->isOperator();
    if (item.action == @selector(getProfileAction:)) return _session && _session->registered();
    if (item.action == @selector(loadOlderAction:)) return _session && _session->historyAvailable();
    if (item.action == @selector(markReadAction:)) return _session && _session->canMarkRead();
    if (item.action == @selector(protectedRoomAction:) || item.action == @selector(verifyDevicesAction:))
        return _session && _session->groupVerified();
    if (item.action == @selector(roomCallAction:)) return _session && _session->canCall();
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
    [Defaults() setBool:on forKey:@"textMode"];
    _textScroll.hidden = !on;
    _pageScroll.hidden = on;
    _comicTool.checked = !on;
    _textTool.checked = on;
    if (!_showingStatus && _query < 0) [self showRoom];
    [self applyTextTheme];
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
- (void)openArtPickerFocusBackdrop:(BOOL)focusBackdrop {
    if (!_artPicker) {
        _artPicker = [[CCArtPickerPanel alloc] initWithEngine:_engine
            imageBuilder:^NSImage*(const comic_native::Image& img) { return ImageOf(img); }];
        __weak CCChatWindow* weakSelf = self;
        _artPicker.onApply = ^(NSString* character, NSString* backdrop) {
            CCChatWindow* w = weakSelf;
            if (!w) return;
            if (character.length) {
                const std::string chosenAv = STD(character);
                [w forEachEngine:^(ComicEngine& art) { art.selectLocalAvatar(chosenAv); }];
                if (w->_session) w->_session->announceCharacter();
                [Defaults() setObject:character forKey:@"character"];
            }
            if (backdrop.length) {
                const std::string chosenBg = STD(backdrop);
                [w forEachEngine:^(ComicEngine& art) { art.setBackdrop(chosenBg); }];
                [Defaults() setObject:backdrop forKey:@"backdrop"];
            }
            w->_pageDirty = true;
            [w refreshMembers];
        };
        _artPicker.onInstall = ^{ [weakSelf installArtAction:nil]; };
    }
    [self forEachEngine:^(ComicEngine& art) { art.refreshArt(); }];
    [_artPicker showForWindow:self.window
                    character:NS(_engine->localAvatar())
                     backdrop:NS(_engine->backdrop())
                focusBackdrop:focusBackdrop];
}
- (IBAction)characterAndBackdropAction:(id)sender { [self openArtPickerFocusBackdrop:NO]; }
- (IBAction)characterAction:(id)sender { [self openArtPickerFocusBackdrop:NO]; }
- (IBAction)backdropAction:(id)sender { [self openArtPickerFocusBackdrop:YES]; }
// View > Install Character or Background…: an .avb or .bgb copied into the
// art folder, for every room's page.
- (IBAction)installArtAction:(id)sender {
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.message = @"Choose a Comic Chat character (.avb) or background (.bgb)";
    panel.prompt = @"Install";
    NSMutableArray<UTType*>* types = [NSMutableArray array];
    for (NSString* extension in @[@"avb", @"bgb"])
        if (UTType* type = [UTType typeWithFilenameExtension:extension]) [types addObject:type];
    panel.allowedContentTypes = types;
    __weak CCChatWindow* weakSelf = self;
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
        CCChatWindow* w = weakSelf;
        if (!w || response != NSModalResponseOK || !panel.URL.path) return;
        std::string error;
        if (!w->_engine->installArt(STD(panel.URL.path), error)) {
            NSAlert* failed = [[NSAlert alloc] init];
            failed.messageText = [NSString stringWithFormat:@"%@ could not be installed", panel.URL.lastPathComponent];
            failed.informativeText = NS(error);
            [failed beginSheetModalForWindow:w.window completionHandler:nil];
            return;
        }
        [w forEachEngine:^(ComicEngine& art) { art.refreshArt(); }];
        if (w->_artPicker) [w->_artPicker reloadArt];
        [w appendStatus:[NSString stringWithFormat:@"Installed %@; choose it from View > Character & Background…",
                         panel.URL.URLByDeletingPathExtension.lastPathComponent.lowercaseString]];
    }];
}
- (void)namesChanged { [self forEachEngine:^(ComicEngine& art) { CCApplyNames(art); }]; _pageDirty = true; }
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
        [self item:@"Save Conversation…" action:@selector(saveConversationAction:) key:@"s"],
        [self item:@"Save Comic as PDF…" action:@selector(savePdfAction:) key:@"S"],
        [self item:@"Print…" action:@selector(printAction:) key:@"p"], NSMenuItem.separatorItem,
        [self item:@"Close" action:@selector(performClose:) key:@"w"]]]);
    NSMenuItem* find = [self item:@"Find…" action:@selector(performTextFinderAction:) key:@"f"];
    find.tag = NSTextFinderActionShowFindInterface;
    top([self menu:@"Edit" items:@[
        [self item:@"Undo" action:@selector(undo:) key:@"z"], [self item:@"Redo" action:@selector(redo:) key:@"Z"],
        NSMenuItem.separatorItem,
        [self item:@"Cut" action:@selector(cut:) key:@"x"], [self item:@"Copy" action:@selector(copy:) key:@"c"],
        [self item:@"Paste" action:@selector(paste:) key:@"v"], [self item:@"Select All" action:@selector(selectAll:) key:@"a"],
        NSMenuItem.separatorItem, find, [self item:@"Clear History" action:@selector(clearHistoryAction:) key:nil]]]);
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
    NSMutableArray* names = [NSMutableArray array];
    NSArray* places = @[@"Above the Head", @"At the Feet", @"Bottom Strip", @"Hidden"];
    for (NSInteger i = 0; i < 4; ++i) {
        NSMenuItem* item = [self item:places[i] action:@selector(namePlace:) key:nil];
        item.tag = i;
        [names addObject:item];
    }
    [names addObject:NSMenuItem.separatorItem];
    [names addObject:[self item:@"Name Colors" action:@selector(nameColour:) key:nil]];
    [names addObject:[self item:@"Show Time" action:@selector(nameTime:) key:nil]];
    NSMenuItem* nameItem = [self item:@"Character Names" action:nil key:nil];
    nameItem.submenu = [self menu:@"Character Names" items:names];
    NSMutableArray* textThemes = [NSMutableArray array];
    auto textThemeItem = [&](NSString* title, NSString* identifier) {
        NSMenuItem* item = [self item:title action:@selector(textTheme:) key:nil];
        item.representedObject = identifier;
        [textThemes addObject:item];
    };
    textThemeItem(@"Automatic", @"auto");
    for (const auto& t : comic_native::kTextThemes) textThemeItem(NS(t.name), NS(t.id));
    NSMenuItem* textThemeMenu = [self item:@"Text Theme" action:nil key:nil];
    textThemeMenu.submenu = [self menu:@"Text Theme" items:textThemes];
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
    NSMutableArray* memberStyles = [NSMutableArray array];
    NSArray* styleNames = @[@"Icons", @"Names", @"Hidden"];
    for (NSInteger i = 0; i < 3; ++i) {
        NSMenuItem* item = [self item:styleNames[i] action:@selector(memberStyleAction:) key:nil];
        item.tag = i;
        [memberStyles addObject:item];
    }
    NSMenuItem* memberItem = [self item:@"Member List" action:nil key:nil];
    memberItem.submenu = [self menu:@"Member List" items:memberStyles];
    top([self menu:@"View" items:@[comic, text, NSMenuItem.separatorItem, memberItem, themeItem, textThemeMenu, bubbleItem, nameItem, columnItem,
        [self item:@"Comic Font…" action:@selector(comicFontAction:) key:nil],
        [self item:@"Character & Background…" action:@selector(characterAndBackdropAction:) key:nil],
        [self item:@"Choose Character…" action:@selector(characterAction:) key:nil],
        [self item:@"Choose Backdrop…" action:@selector(backdropAction:) key:nil],
        [self item:@"Install Character or Background…" action:@selector(installArtAction:) key:nil]]]);
    top([self menu:@"Format" items:@[
        [self item:@"Color…" action:@selector(colorMenu:) key:nil],
        [self item:@"Bold" action:@selector(boldAction:) key:@"b"],
        [self item:@"Italic" action:@selector(italicAction:) key:@"i"],
        [self item:@"Underline" action:@selector(underlineAction:) key:@"u"]]]);
    NSMenuItem* callSep = NSMenuItem.separatorItem;
    NSMenuItem* callItem = [self item:@"Room Call…" action:@selector(roomCallAction:) key:nil];
    gCallMenuSep = callSep;
    gCallMenuItem = callItem;
    gCallMenuSep.hidden = YES;
    gCallMenuItem.hidden = YES;
    top([self menu:@"Room" items:@[
        [self item:@"Join Room…" action:@selector(joinAction:) key:@"j"],
        [self item:@"Create Room…" action:@selector(createRoomAction:) key:nil],
        [self item:@"Leave Room" action:@selector(leaveAction:) key:nil], NSMenuItem.separatorItem,
        [self item:@"Room List…" action:@selector(roomListAction:) key:nil],
        [self item:@"Room Topic…" action:@selector(topicAction:) key:nil],
        [self item:@"Room Properties…" action:@selector(roomPropertiesAction:) key:nil], NSMenuItem.separatorItem,
        [self item:@"Send Backdrop to Room" action:@selector(syncBackdropAction:) key:nil],
        [self item:@"Load Older Messages" action:@selector(loadOlderAction:) key:nil],
        [self item:@"Mark Room Read" action:@selector(markReadAction:) key:nil], NSMenuItem.separatorItem,
        [self item:@"Protected Room…" action:@selector(protectedRoomAction:) key:nil],
        [self item:@"Verify Onyx Devices…" action:@selector(verifyDevicesAction:) key:nil], callSep, callItem]]);
    top([self menu:@"Member" items:@[
        [self item:@"Query" action:@selector(queryAction:) key:nil],
        [self item:@"Close Query" action:@selector(closeQueryAction:) key:@"W"],
        [self item:@"Invite…" action:@selector(inviteAction:) key:nil],
        [self item:@"Away from Keyboard…" action:@selector(awayAction:) key:nil], NSMenuItem.separatorItem,
        [self item:@"Get Profile" action:@selector(selectedProfileAction:) key:nil],
        [self item:@"Get Identity" action:@selector(identityAction:) key:nil],
        [self item:@"Ignore" action:@selector(ignoreAction:) key:nil], NSMenuItem.separatorItem,
        [self item:@"Kick" action:@selector(kickAction:) key:nil],
        [self item:@"Ban" action:@selector(banAction:) key:nil],
        [self item:@"Make Host" action:@selector(opAction:) key:nil],
        [self item:@"Give Voice" action:@selector(voiceAction:) key:nil],
        [self item:@"Take Voice" action:@selector(devoiceAction:) key:nil]]]);
    NSMenuItem* commandsItem = [self item:@"Script Commands" action:nil key:nil];
    commandsItem.submenu = [[NSMenu alloc] initWithTitle:@"Script Commands"];
    commandsItem.submenu.delegate = self;  // the scripts' menubar menu, as it opens
    top([self menu:@"Tools" items:@[
        [self item:@"Your Profile…" action:@selector(profileAction:) key:nil], NSMenuItem.separatorItem,
        [self item:@"Notifications…" action:@selector(notificationsAction:) key:nil],
        [self item:@"Flood Protection…" action:@selector(floodAction:) key:nil],
        [self item:@"Scripts…" action:@selector(scriptsAction:) key:nil], commandsItem]]);
    top([self menu:@"Favorites" items:@[
        [self item:@"Add to Favorites" action:@selector(favoriteAction:) key:@"d"],
        [self item:@"Open Favorites…" action:@selector(openFavoritesAction:) key:nil]]]);
    NSMenu* window = [self menu:@"Window" items:@[
        [self item:@"Status" action:@selector(statusTabAction:) key:@"1"],
        [self item:@"Room" action:@selector(roomTabAction:) key:@"2"],
        [self item:@"Next Tab" action:@selector(nextTabAction:) key:@"}"],
        [self item:@"Previous Tab" action:@selector(previousTabAction:) key:@"{"], NSMenuItem.separatorItem,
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
    gCCThemeDefaults = Defaults();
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
    for (CCChatWindow* w in gWindows) [w applyTextTheme];
}
- (IBAction)textTheme:(id)sender {
    [Defaults() setObject:Chosen(sender).representedObject forKey:@"textTheme"];
    for (CCChatWindow* w in gWindows) [w applyTextTheme];
}
- (IBAction)bubbles:(id)sender {
    const NSInteger tag = Chosen(sender).tag;
    [Defaults() setInteger:tag forKey:@"bubbles"];
    for (CCChatWindow* w in gWindows) [w setBubbles:int(tag)];
}
- (IBAction)namePlace:(id)sender {
    [Defaults() setInteger:Chosen(sender).tag forKey:@"namePlace"];
    for (CCChatWindow* w in gWindows) [w namesChanged];
}
// A menu item flips the setting; a checkbox in Settings carries it.
- (void)nameSwitch:(NSString*)key fallback:(BOOL)fallback sender:(id)sender {
    const BOOL now = [Defaults() objectForKey:key] ? [Defaults() boolForKey:key] : fallback;
    const BOOL on = [sender isKindOfClass:NSButton.class] ? ((NSButton*)sender).state == NSControlStateValueOn : !now;
    [Defaults() setBool:on forKey:key];
    for (CCChatWindow* w in gWindows) [w namesChanged];
}
- (IBAction)nameColour:(id)sender { [self nameSwitch:@"nameColour" fallback:YES sender:sender]; }
- (IBAction)nameTime:(id)sender { [self nameSwitch:@"nameTime" fallback:NO sender:sender]; }
- (IBAction)shareTyping:(id)sender { [self nameSwitch:@"shareTyping" fallback:YES sender:sender]; }
- (NSButton*)nameCheckbox:(NSString*)title action:(SEL)action on:(BOOL)on {
    NSButton* box = [NSButton checkboxWithTitle:title target:self action:action];
    box.state = on ? NSControlStateValueOn : NSControlStateValueOff;
    return box;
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
    NSViewController* controller = [[NSViewController alloc] init];
    controller.view = view;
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
                                     action:@selector(bubbles:) selected:@([d integerForKey:@"bubbles"])]],
            @[@"", [self nameCheckbox:@"Let others see when I am typing" action:@selector(shareTyping:)
                                   on:[d objectForKey:@"shareTyping"] ? [d boolForKey:@"shareTyping"] : YES]]]
            note:@"Classic bubbles are the 1996 shapes; the others are drawn with the remastered art."];
        NSViewController* comics = [self settingsPane:@[
            @[@"Panels per row:", [self popup:@[@"Automatic (fit the window)", @"1", @"2", @"3", @"4", @"5", @"6"]
                                       values:@[@0, @1, @2, @3, @4, @5, @6] action:@selector(panelColumns:)
                                     selected:@([d integerForKey:@"panelColumns"])]],
            @[@"Panel size:", [self popup:@[@"Small (more per row)", @"Classic", @"Large (fewer per row)"] values:@[@0, @1, @2]
                                   action:@selector(panelSize:)
                                 selected:@([d objectForKey:@"panelSize"] ? [d integerForKey:@"panelSize"] : 1)]],
            @[@"Character names:", [self popup:@[@"Above the head", @"At the feet", @"Bottom strip", @"Hidden"]
                                        values:@[@0, @1, @2, @3] action:@selector(namePlace:)
                                      selected:@([d integerForKey:@"namePlace"])]],
            @[@"", [self nameCheckbox:@"Name colors" action:@selector(nameColour:)
                                   on:[d objectForKey:@"nameColour"] ? [d boolForKey:@"nameColour"] : YES]],
            @[@"", [self nameCheckbox:@"Show time with names" action:@selector(nameTime:) on:[d boolForKey:@"nameTime"]]]]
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
    if (item.action == @selector(namePlace:)) item.state = [Defaults() integerForKey:@"namePlace"] == item.tag;
    if (item.action == @selector(nameColour:))
        item.state = [Defaults() objectForKey:@"nameColour"] ? [Defaults() boolForKey:@"nameColour"] : YES;
    if (item.action == @selector(nameTime:)) item.state = [Defaults() boolForKey:@"nameTime"];
    if (item.action == @selector(panelColumns:)) item.state = [Defaults() integerForKey:@"panelColumns"] == item.tag;
    if (item.action == @selector(panelSize:))
        item.state = ([Defaults() objectForKey:@"panelSize"] ? [Defaults() integerForKey:@"panelSize"] : 1) == item.tag;
    if (item.action == @selector(textTheme:)) item.state = [CCThemeId() isEqualToString:item.representedObject];
    if (item.action == @selector(theme:))
        item.state = [([Defaults() stringForKey:@"theme"] ?: @"system") isEqualToString:item.representedObject];
    if (item.action == @selector(bubbles:)) item.state = [Defaults() integerForKey:@"bubbles"] == item.tag;
    return YES;
}
- (IBAction)about:(id)sender {
    [NSApp orderFrontStandardAboutPanelWithOptions:@{
        NSAboutPanelOptionApplicationName: @COMIC_CHAT_PRODUCT,
        NSAboutPanelOptionApplicationVersion: @COMIC_CHAT_VERSION,
        NSAboutPanelOptionVersion: @COMIC_CHAT_VERSION,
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
