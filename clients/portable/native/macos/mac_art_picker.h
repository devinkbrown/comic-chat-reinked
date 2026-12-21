// SPDX-License-Identifier: MIT
#pragma once
// Combined live-preview Character & Background selector for macOS.
#import <Cocoa/Cocoa.h>

#include <cstdlib>
#include <string>
#include <vector>

#include "../comic_engine.h"

@interface CCArtPickerPanel : NSWindowController <NSTableViewDataSource, NSTableViewDelegate, NSSearchFieldDelegate>
@property(nonatomic, copy) void (^onApply)(NSString* character, NSString* backdrop);
@property(nonatomic, copy) void (^onInstall)(void);
- (instancetype)initWithEngine:(comic_native::ComicEngine*)engine
                  imageBuilder:(NSImage* (^)(const comic_native::Image&))imageBuilder;
- (void)showForWindow:(NSWindow*)parent
            character:(NSString*)character
             backdrop:(NSString*)backdrop
        focusBackdrop:(BOOL)focusBackdrop;
- (void)reloadArt;
@end

@implementation CCArtPickerPanel {
    comic_native::ComicEngine* _engine;
    NSImage* (^_imageOf)(const comic_native::Image&);
    std::vector<std::string> _allAvatars, _filteredAvatars;
    std::vector<std::string> _allBackdrops, _filteredBackdrops;
    NSMutableDictionary<NSString*, NSImage*>* _thumbCache;
    std::string _selectedAvatar, _selectedBackdrop;
    NSInteger _emotion;

    NSImageView* _preview;
    NSTextField* _caption;
    NSPopUpButton* _emotionPopup;
    NSSearchField *_avatarSearch, *_backdropSearch;
    NSTableView *_avatarTable, *_backdropTable;
    BOOL _updating;
}

static NSString* CCPickerNS(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()] ?: @""; }
static std::string CCPickerSTD(NSString* s) { return s ? std::string(s.UTF8String) : std::string(); }

- (instancetype)initWithEngine:(comic_native::ComicEngine*)engine
                  imageBuilder:(NSImage* (^)(const comic_native::Image&))imageBuilder {
    NSPanel* panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 760, 560)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    panel.title = @"Character & Background";
    panel.minSize = NSMakeSize(620, 460);
    panel.releasedWhenClosed = NO;
    panel.hidesOnDeactivate = NO;
    if (!(self = [super initWithWindow:panel])) return nil;
    _engine = engine;
    _imageOf = imageBuilder;
    _thumbCache = [NSMutableDictionary dictionary];
    _emotion = -1;

    _preview = [[NSImageView alloc] initWithFrame:NSZeroRect];
    _preview.imageScaling = NSImageScaleProportionallyUpOrDown;
    _preview.imageAlignment = NSImageAlignCenter;
    _preview.wantsLayer = YES;
    _preview.layer.cornerRadius = 6;
    _preview.layer.masksToBounds = YES;

    _caption = [NSTextField labelWithString:@""];
    _caption.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    _caption.alignment = NSTextAlignmentCenter;

    _emotionPopup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    NSArray<NSString*>* emotions = @[@"Neutral", @"Happy", @"Laugh", @"Sad", @"Angry", @"Scared",
                                     @"Surprised", @"Shy", @"Scream", @"Bored", @"Wink", @"Shifty"];
    for (NSString* name in emotions) [_emotionPopup addItemWithTitle:name];
    _emotionPopup.target = self;
    _emotionPopup.action = @selector(emotionChanged:);

    NSButton* randomBtn = [NSButton buttonWithTitle:@"Randomize" target:self action:@selector(randomize:)];

    _avatarSearch = [[NSSearchField alloc] initWithFrame:NSZeroRect];
    _avatarSearch.placeholderString = @"Filter characters…";
    _avatarSearch.delegate = self;

    _backdropSearch = [[NSSearchField alloc] initWithFrame:NSZeroRect];
    _backdropSearch.placeholderString = @"Filter backgrounds…";
    _backdropSearch.delegate = self;

    auto makeTable = [&](NSString* colId, CGFloat rowHeight) -> NSTableView* {
        NSTableView* table = [[NSTableView alloc] initWithFrame:NSZeroRect];
        table.headerView = nil;
        table.rowHeight = rowHeight;
        table.usesAlternatingRowBackgroundColors = YES;
        table.allowsEmptySelection = NO;
        table.dataSource = self;
        table.delegate = self;
        table.target = self;
        table.doubleAction = @selector(apply:);
        NSTableColumn* col = [[NSTableColumn alloc] initWithIdentifier:colId];
        col.resizingMask = NSTableColumnAutoresizingMask;
        [table addTableColumn:col];
        return table;
    };
    _avatarTable = makeTable(@"avatar", 34);
    _backdropTable = makeTable(@"backdrop", 24);

    NSScrollView* avatarScroll = [[NSScrollView alloc] init];
    avatarScroll.documentView = _avatarTable;
    avatarScroll.hasVerticalScroller = YES;
    avatarScroll.borderType = NSBezelBorder;

    NSScrollView* backdropScroll = [[NSScrollView alloc] init];
    backdropScroll.documentView = _backdropTable;
    backdropScroll.hasVerticalScroller = YES;
    backdropScroll.borderType = NSBezelBorder;

    NSTextField* avatarLabel = [NSTextField labelWithString:@"Character"];
    avatarLabel.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    NSTextField* backdropLabel = [NSTextField labelWithString:@"Background"];
    backdropLabel.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    NSTextField* moodLabel = [NSTextField labelWithString:@"Pose:"];
    moodLabel.font = [NSFont systemFontOfSize:12];

    NSButton* installBtn = [NSButton buttonWithTitle:@"Install .avb / .bgb…" target:self action:@selector(installArt:)];
    NSButton* cancelBtn = [NSButton buttonWithTitle:@"Cancel" target:self action:@selector(cancel:)];
    cancelBtn.keyEquivalent = @"\033";
    NSButton* applyBtn = [NSButton buttonWithTitle:@"Apply" target:self action:@selector(apply:)];
    applyBtn.keyEquivalent = @"\r";

    NSView* content = panel.contentView;
    for (NSView* v in @[_preview, _caption, moodLabel, _emotionPopup, randomBtn,
                        avatarLabel, _avatarSearch, avatarScroll,
                        backdropLabel, _backdropSearch, backdropScroll,
                        installBtn, cancelBtn, applyBtn]) {
        v.translatesAutoresizingMaskIntoConstraints = NO;
        [content addSubview:v];
    }
    [NSLayoutConstraint activateConstraints:@[
        // Top preview
        [_preview.topAnchor constraintEqualToAnchor:content.topAnchor constant:14],
        [_preview.centerXAnchor constraintEqualToAnchor:content.centerXAnchor],
        [_preview.widthAnchor constraintEqualToConstant:440],
        [_preview.heightAnchor constraintEqualToConstant:230],

        [_caption.topAnchor constraintEqualToAnchor:_preview.bottomAnchor constant:6],
        [_caption.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:16],
        [_caption.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-16],

        [moodLabel.topAnchor constraintEqualToAnchor:_caption.bottomAnchor constant:6],
        [moodLabel.trailingAnchor constraintEqualToAnchor:_emotionPopup.leadingAnchor constant:-6],
        [moodLabel.centerYAnchor constraintEqualToAnchor:_emotionPopup.centerYAnchor],
        [_emotionPopup.centerXAnchor constraintEqualToAnchor:content.centerXAnchor constant:-36],
        [_emotionPopup.widthAnchor constraintEqualToConstant:130],
        [randomBtn.leadingAnchor constraintEqualToAnchor:_emotionPopup.trailingAnchor constant:10],
        [randomBtn.centerYAnchor constraintEqualToAnchor:_emotionPopup.centerYAnchor],

        // Side-by-side lists
        [avatarLabel.topAnchor constraintEqualToAnchor:_emotionPopup.bottomAnchor constant:10],
        [avatarLabel.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:16],
        [backdropLabel.topAnchor constraintEqualToAnchor:_emotionPopup.bottomAnchor constant:10],
        [backdropLabel.leadingAnchor constraintEqualToAnchor:content.centerXAnchor constant:8],

        [_avatarSearch.topAnchor constraintEqualToAnchor:avatarLabel.bottomAnchor constant:4],
        [_avatarSearch.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:16],
        [_avatarSearch.trailingAnchor constraintEqualToAnchor:content.centerXAnchor constant:-8],

        [_backdropSearch.topAnchor constraintEqualToAnchor:backdropLabel.bottomAnchor constant:4],
        [_backdropSearch.leadingAnchor constraintEqualToAnchor:content.centerXAnchor constant:8],
        [_backdropSearch.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-16],

        [avatarScroll.topAnchor constraintEqualToAnchor:_avatarSearch.bottomAnchor constant:6],
        [avatarScroll.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:16],
        [avatarScroll.trailingAnchor constraintEqualToAnchor:content.centerXAnchor constant:-8],
        [avatarScroll.bottomAnchor constraintEqualToAnchor:applyBtn.topAnchor constant:-12],

        [backdropScroll.topAnchor constraintEqualToAnchor:_backdropSearch.bottomAnchor constant:6],
        [backdropScroll.leadingAnchor constraintEqualToAnchor:content.centerXAnchor constant:8],
        [backdropScroll.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-16],
        [backdropScroll.bottomAnchor constraintEqualToAnchor:applyBtn.topAnchor constant:-12],

        // Footer
        [installBtn.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:16],
        [installBtn.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-14],
        [applyBtn.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-16],
        [applyBtn.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-14],
        [cancelBtn.trailingAnchor constraintEqualToAnchor:applyBtn.leadingAnchor constant:-8],
        [cancelBtn.centerYAnchor constraintEqualToAnchor:applyBtn.centerYAnchor],
    ]];
    return self;
}

- (void)showForWindow:(NSWindow*)parent
            character:(NSString*)character
             backdrop:(NSString*)backdrop
        focusBackdrop:(BOOL)focusBackdrop {
    _selectedAvatar = CCPickerSTD(character);
    _selectedBackdrop = CCPickerSTD(backdrop);
    _avatarSearch.stringValue = @"";
    _backdropSearch.stringValue = @"";
    [self reloadArt];
    [self.window center];
    [self showWindow:parent];
    [self.window makeKeyAndOrderFront:parent];
    [self.window makeFirstResponder:focusBackdrop ? _backdropSearch : _avatarSearch];
}

- (void)reloadArt {
    if (!_engine) return;
    _engine->refreshArt();
    _allAvatars = _engine->avatars();
    _allBackdrops = _engine->backdrops();
    [_thumbCache removeAllObjects];
    if (_selectedAvatar.empty() && !_allAvatars.empty()) _selectedAvatar = _allAvatars.front();
    if (_selectedBackdrop.empty() && !_allBackdrops.empty()) _selectedBackdrop = _allBackdrops.front();
    [self applyFilters];
    [self updatePreview];
}

- (void)applyFilters {
    auto matches = [](const std::string& item, const std::string& needle) {
        if (needle.empty()) return true;
        std::string a = item, b = needle;
        for (char& c : a) c = char(std::tolower(static_cast<unsigned char>(c)));
        for (char& c : b) c = char(std::tolower(static_cast<unsigned char>(c)));
        return a.find(b) != std::string::npos;
    };
    const std::string avQ = CCPickerSTD(_avatarSearch.stringValue);
    const std::string bgQ = CCPickerSTD(_backdropSearch.stringValue);
    _filteredAvatars.clear();
    for (const auto& a : _allAvatars) if (matches(a, avQ)) _filteredAvatars.push_back(a);
    _filteredBackdrops.clear();
    for (const auto& b : _allBackdrops) if (matches(b, bgQ)) _filteredBackdrops.push_back(b);

    _updating = YES;
    [_avatarTable reloadData];
    [_backdropTable reloadData];
    auto selectIn = [](NSTableView* table, const std::vector<std::string>& list, const std::string& want) {
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i] == want) {
                [table selectRowIndexes:[NSIndexSet indexSetWithIndex:i] byExtendingSelection:NO];
                [table scrollRowToVisible:NSInteger(i)];
                return;
            }
        }
    };
    selectIn(_avatarTable, _filteredAvatars, _selectedAvatar);
    selectIn(_backdropTable, _filteredBackdrops, _selectedBackdrop);
    _updating = NO;
}

- (void)updatePreview {
    if (!_engine || !_imageOf) return;
    const double scale = self.window.backingScaleFactor ?: 2.0;
    _preview.image = _imageOf(_engine->scenePreview(_selectedAvatar, _selectedBackdrop, int(_emotion), 440, 230, scale));
    _caption.stringValue = [NSString stringWithFormat:@"%@ in %@",
                            CCPickerNS(_selectedAvatar.empty() ? "(default)" : _selectedAvatar),
                            CCPickerNS(_selectedBackdrop.empty() ? "(default)" : _selectedBackdrop)];
}

- (void)controlTextDidChange:(NSNotification*)note { [self applyFilters]; }

- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView {
    return tableView == _avatarTable ? NSInteger(_filteredAvatars.size()) : NSInteger(_filteredBackdrops.size());
}

- (NSView*)tableView:(NSTableView*)tableView viewForTableColumn:(NSTableColumn*)col row:(NSInteger)row {
    const BOOL isAvatar = (tableView == _avatarTable);
    NSString* ident = isAvatar ? @"avatarCell" : @"backdropCell";
    NSTableCellView* cell = [tableView makeViewWithIdentifier:ident owner:self];
    if (!cell) {
        cell = [[NSTableCellView alloc] initWithFrame:NSMakeRect(0, 0, 200, isAvatar ? 34 : 24)];
        cell.identifier = ident;
        NSTextField* text = [NSTextField labelWithString:@""];
        text.translatesAutoresizingMaskIntoConstraints = NO;
        text.lineBreakMode = NSLineBreakByTruncatingTail;
        cell.textField = text;
        [cell addSubview:text];
        if (isAvatar) {
            NSImageView* img = [[NSImageView alloc] initWithFrame:NSZeroRect];
            img.translatesAutoresizingMaskIntoConstraints = NO;
            img.imageScaling = NSImageScaleProportionallyDown;
            cell.imageView = img;
            [cell addSubview:img];
            [NSLayoutConstraint activateConstraints:@[
                [img.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:4],
                [img.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
                [img.widthAnchor constraintEqualToConstant:28],
                [img.heightAnchor constraintEqualToConstant:28],
                [text.leadingAnchor constraintEqualToAnchor:img.trailingAnchor constant:6],
                [text.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-4],
                [text.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
            ]];
        } else {
            [NSLayoutConstraint activateConstraints:@[
                [text.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:8],
                [text.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-4],
                [text.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
            ]];
        }
    }
    if (isAvatar && row >= 0 && size_t(row) < _filteredAvatars.size()) {
        const std::string& name = _filteredAvatars[size_t(row)];
        NSString* key = CCPickerNS(name);
        cell.textField.stringValue = key;
        NSImage* thumb = _thumbCache[key];
        if (!thumb && _engine && _imageOf) {
            thumb = _imageOf(_engine->character(name, -1, 28, 28, self.window.backingScaleFactor ?: 2.0, 0xfff4eedd));
            if (thumb) _thumbCache[key] = thumb;
        }
        cell.imageView.image = thumb;
    } else if (!isAvatar && row >= 0 && size_t(row) < _filteredBackdrops.size()) {
        cell.textField.stringValue = CCPickerNS(_filteredBackdrops[size_t(row)]);
    }
    return cell;
}

- (void)tableViewSelectionDidChange:(NSNotification*)note {
    if (_updating) return;
    if (note.object == _avatarTable && _avatarTable.selectedRow >= 0 && size_t(_avatarTable.selectedRow) < _filteredAvatars.size()) {
        _selectedAvatar = _filteredAvatars[size_t(_avatarTable.selectedRow)];
        [self updatePreview];
    } else if (note.object == _backdropTable && _backdropTable.selectedRow >= 0 && size_t(_backdropTable.selectedRow) < _filteredBackdrops.size()) {
        _selectedBackdrop = _filteredBackdrops[size_t(_backdropTable.selectedRow)];
        [self updatePreview];
    }
}

- (void)emotionChanged:(id)sender {
    _emotion = _emotionPopup.indexOfSelectedItem - 1;
    [self updatePreview];
}

- (void)randomize:(id)sender {
    if (!_filteredAvatars.empty()) {
        _selectedAvatar = _filteredAvatars[size_t(arc4random_uniform(uint32_t(_filteredAvatars.size())))];
    }
    if (!_filteredBackdrops.empty()) {
        _selectedBackdrop = _filteredBackdrops[size_t(arc4random_uniform(uint32_t(_filteredBackdrops.size())))];
    }
    [self applyFilters];
    [self updatePreview];
}

- (void)installArt:(id)sender {
    if (self.onInstall) self.onInstall();
}

- (void)apply:(id)sender {
    if (self.onApply) self.onApply(CCPickerNS(_selectedAvatar), CCPickerNS(_selectedBackdrop));
    [self close];
}

- (void)cancel:(id)sender {
    [self close];
}

@end
