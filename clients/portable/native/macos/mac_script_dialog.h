// SPDX-License-Identifier: MIT
#pragma once
// Native AppKit host for declarative script dialogs (mIRC dialog tables & plugins).
#import <Cocoa/Cocoa.h>

#include <algorithm>
#include <map>
#include <string>
#include "../../scripting.h"

@interface CCScriptDialogEntry : NSObject <NSWindowDelegate, NSTextFieldDelegate, NSTableViewDataSource, NSTableViewDelegate>
@property(nonatomic, strong) NSPanel* panel;
@property(nonatomic) std::string name;
@property(nonatomic) comic_script::DialogCallback callback;
@end

@implementation CCScriptDialogEntry {
    std::map<int, NSView*> _controls;
    std::map<int, std::string> _kinds;
    std::map<int, std::vector<std::string>> _items;
    BOOL _closingFromHost;
}

static NSString* CCSDString(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()] ?: @""; }
static std::string CCSDStd(NSString* s) { return s ? std::string(s.UTF8String) : std::string(); }

- (instancetype)initWithSpec:(const comic_script::DialogSpec&)spec callback:(comic_script::DialogCallback)cb {
    if (!(self = [super init])) return nil;
    _name = spec.name;
    _callback = std::move(cb);
    const double sx = spec.pixels ? 1.0 : 1.75;
    const double sy = spec.pixels ? 1.0 : 1.75;
    const CGFloat W = std::max<CGFloat>(160, CGFloat(spec.w * sx));
    const CGFloat H = std::max<CGFloat>(90, CGFloat(spec.h * sy));
    _panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, W, H)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
        backing:NSBackingStoreBuffered defer:NO];
    _panel.title = CCSDString(spec.title.empty() ? spec.name : spec.title);
    _panel.releasedWhenClosed = NO;
    _panel.hidesOnDeactivate = NO;
    _panel.delegate = self;
    NSView* content = _panel.contentView;
    [content setFrameSize:NSMakeSize(W, H)];

    for (const auto& c : spec.controls) {
        const CGFloat x = CGFloat(c.x * sx), w = std::max<CGFloat>(24, CGFloat(c.w * sx));
        const CGFloat h = std::max<CGFloat>(18, CGFloat(c.h * sy));
        const CGFloat y = H - CGFloat(c.y * sy) - h;
        const NSRect frame = NSMakeRect(x, y, w, h);
        NSView* view = nil;
        if (c.kind == "text") {
            NSTextField* lbl = [NSTextField labelWithString:CCSDString(c.text)];
            lbl.frame = frame;
            view = lbl;
        } else if (c.kind == "edit") {
            NSTextField* ed = (c.style.find("pass") != std::string::npos)
                ? [[NSSecureTextField alloc] initWithFrame:frame]
                : [[NSTextField alloc] initWithFrame:frame];
            ed.stringValue = CCSDString(c.text);
            ed.tag = c.id;
            ed.delegate = self;
            view = ed;
        } else if (c.kind == "button") {
            NSButton* btn = [NSButton buttonWithTitle:CCSDString(c.text) target:self action:@selector(controlClicked:)];
            btn.frame = frame;
            btn.tag = c.id;
            if (c.style.find("default") != std::string::npos || c.style.find("ok") != std::string::npos)
                btn.keyEquivalent = @"\r";
            else if (c.style.find("cancel") != std::string::npos)
                btn.keyEquivalent = @"\033";
            view = btn;
        } else if (c.kind == "check" || c.kind == "radio") {
            NSButton* btn = c.kind == "check"
                ? [NSButton checkboxWithTitle:CCSDString(c.text) target:self action:@selector(controlClicked:)]
                : [NSButton radioButtonWithTitle:CCSDString(c.text) target:self action:@selector(controlClicked:)];
            btn.frame = frame;
            btn.tag = c.id;
            btn.state = c.checked ? NSControlStateValueOn : NSControlStateValueOff;
            view = btn;
        } else if (c.kind == "combo") {
            NSPopUpButton* pop = [[NSPopUpButton alloc] initWithFrame:frame pullsDown:NO];
            for (const auto& it : c.items) [pop addItemWithTitle:CCSDString(it)];
            if (c.selected >= 0 && c.selected < pop.numberOfItems) [pop selectItemAtIndex:c.selected];
            pop.tag = c.id;
            pop.target = self;
            pop.action = @selector(comboChanged:);
            view = pop;
        } else if (c.kind == "list") {
            NSScrollView* scroll = [[NSScrollView alloc] initWithFrame:frame];
            scroll.hasVerticalScroller = YES;
            scroll.borderType = NSBezelBorder;
            NSTableView* tv = [[NSTableView alloc] initWithFrame:scroll.bounds];
            tv.headerView = nil;
            tv.tag = c.id;
            NSTableColumn* col = [[NSTableColumn alloc] initWithIdentifier:@"item"];
            col.resizingMask = NSTableColumnAutoresizingMask;
            [tv addTableColumn:col];
            tv.dataSource = self;
            tv.delegate = self;
            tv.target = self;
            tv.doubleAction = @selector(listDoubleClicked:);
            scroll.documentView = tv;
            _items[c.id] = c.items;
            view = scroll;
        } else if (c.kind == "box") {
            NSBox* box = [[NSBox alloc] initWithFrame:frame];
            box.title = CCSDString(c.text);
            view = box;
        }
        if (!view) continue;
        view.hidden = !c.visible;
        if ([view isKindOfClass:NSControl.class]) ((NSControl*)view).enabled = c.enabled;
        [content addSubview:view];
        _controls[c.id] = view;
        _kinds[c.id] = c.kind;
    }
    [_panel center];
    [_panel makeKeyAndOrderFront:nil];
    return self;
}

- (void)applyControl:(const comic_script::DialogControl&)c {
    auto it = _controls.find(c.id);
    if (it == _controls.end()) return;
    NSView* v = it->second;
    const std::string& kind = _kinds[c.id];
    v.hidden = !c.visible;
    if ([v isKindOfClass:NSControl.class]) ((NSControl*)v).enabled = c.enabled;
    if (kind == "text" || kind == "edit") ((NSTextField*)v).stringValue = CCSDString(c.text);
    else if (kind == "button") ((NSButton*)v).title = CCSDString(c.text);
    else if (kind == "check" || kind == "radio") ((NSButton*)v).state = c.checked ? NSControlStateValueOn : NSControlStateValueOff;
    else if (kind == "combo") {
        NSPopUpButton* pop = (NSPopUpButton*)v;
        [pop removeAllItems];
        for (const auto& item : c.items) [pop addItemWithTitle:CCSDString(item)];
        if (c.selected >= 0 && c.selected < pop.numberOfItems) [pop selectItemAtIndex:c.selected];
    } else if (kind == "list") {
        _items[c.id] = c.items;
        NSTableView* tv = (NSTableView*)((NSScrollView*)v).documentView;
        [tv reloadData];
        if (c.selected >= 0 && c.selected < tv.numberOfRows)
            [tv selectRowIndexes:[NSIndexSet indexSetWithIndex:NSUInteger(c.selected)] byExtendingSelection:NO];
    }
}

- (void)closeFromHost {
    _closingFromHost = YES;
    [_panel close];
}

- (void)controlClicked:(NSButton*)sender {
    if (!_callback) return;
    const int cid = int(sender.tag);
    _callback("sclick", cid, CCSDStd(sender.title), sender.state == NSControlStateValueOn, -1);
}

- (void)comboChanged:(NSPopUpButton*)sender {
    if (!_callback) return;
    _callback("sclick", int(sender.tag), CCSDStd(sender.titleOfSelectedItem), false, int(sender.indexOfSelectedItem));
}

- (void)controlTextDidChange:(NSNotification*)note {
    if (!_callback) return;
    NSTextField* ed = note.object;
    _callback("edit", int(ed.tag), CCSDStd(ed.stringValue), false, -1);
}

- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView {
    auto it = _items.find(int(tableView.tag));
    return it == _items.end() ? 0 : NSInteger(it->second.size());
}

- (NSView*)tableView:(NSTableView*)tableView viewForTableColumn:(NSTableColumn*)col row:(NSInteger)row {
    NSTextField* cell = [tableView makeViewWithIdentifier:@"cell" owner:self];
    if (!cell) { cell = [NSTextField labelWithString:@""]; cell.identifier = @"cell"; }
    auto it = _items.find(int(tableView.tag));
    if (it != _items.end() && row >= 0 && size_t(row) < it->second.size())
        cell.stringValue = CCSDString(it->second[size_t(row)]);
    return cell;
}

- (void)tableViewSelectionDidChange:(NSNotification*)note {
    if (!_callback) return;
    NSTableView* tv = note.object;
    const int sel = int(tv.selectedRow);
    auto it = _items.find(int(tv.tag));
    const std::string txt = (it != _items.end() && sel >= 0 && size_t(sel) < it->second.size())
        ? it->second[size_t(sel)] : std::string();
    _callback("sclick", int(tv.tag), txt, false, sel);
}

- (void)listDoubleClicked:(NSTableView*)tv {
    if (!_callback) return;
    const int sel = int(tv.selectedRow);
    auto it = _items.find(int(tv.tag));
    const std::string txt = (it != _items.end() && sel >= 0 && size_t(sel) < it->second.size())
        ? it->second[size_t(sel)] : std::string();
    _callback("dclick", int(tv.tag), txt, false, sel);
}

- (void)windowWillClose:(NSNotification*)note {
    if (!_closingFromHost && _callback) _callback("close", 0, {}, false, -1);
}

@end

static inline bool CCSDPrompt(const comic_script::PromptSpec& spec, comic_script::PromptResult& res, NSWindow* parent) {
    (void)parent;
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = CCSDString(spec.title.empty() ? "Script Input" : spec.title);
    alert.informativeText = CCSDString(spec.prompt);
    NSTextField* field = nil;
    if (spec.edit || spec.password) {
        field = spec.password
            ? [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 0, 300, 24)]
            : [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 300, 24)];
        field.stringValue = CCSDString(spec.initial);
        alert.accessoryView = field;
        alert.window.initialFirstResponder = field;
    }
    if (spec.yesNoCancel) {
        [alert addButtonWithTitle:@"Yes"];
        [alert addButtonWithTitle:@"No"];
        [alert addButtonWithTitle:@"Cancel"];
    } else if (spec.yesNo) {
        [alert addButtonWithTitle:@"Yes"];
        [alert addButtonWithTitle:@"No"];
    } else if (spec.okCancel || spec.edit || spec.password) {
        [alert addButtonWithTitle:@"OK"];
        [alert addButtonWithTitle:@"Cancel"];
    } else {
        [alert addButtonWithTitle:@"OK"];
    }
    const NSModalResponse r = [alert runModal];
    if (spec.yesNoCancel && r == NSAlertThirdButtonReturn) { res.cancelled = true; return true; }
    if ((spec.okCancel || spec.edit || spec.password) && r == NSAlertSecondButtonReturn) { res.cancelled = true; return true; }
    res.accepted = (r == NSAlertFirstButtonReturn);
    if (field && res.accepted) res.text = CCSDStd(field.stringValue);
    return true;
}
