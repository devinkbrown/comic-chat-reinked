// SPDX-License-Identifier: MIT
#pragma once
// A text window's buffer, drawn in the chosen text theme (text_themes.h): the
// time, the nick and the message in columns, wrapped under the message, or the
// classic "[12:34] <@nick> text". Lines are kept, so a new theme redraws them.
// Also the text view that gives names in it a menu.
#import <Cocoa/Cocoa.h>
#include "../text_themes.h"

typedef NS_ENUM(NSInteger, CCLine) {
    CCLinePlain, CCLineInfo, CCLineJoin, CCLinePart, CCLineQuit, CCLineNick, CCLineMode, CCLineKick,
    CCLineTopic, CCLineNotice, CCLineInvite, CCLineWhois, CCLineCtcp, CCLineError, CCLineMotd, CCLineOwn
};

// The theme in use: "auto" follows the system's light or dark.
static NSUserDefaults* gCCThemeDefaults;  // the app's, set at launch
static NSString* CCThemeId() {
    return [(gCCThemeDefaults ?: NSUserDefaults.standardUserDefaults) stringForKey:@"textTheme"] ?: @"auto";
}
static const comic_native::TextTheme& CCTheme() {
    NSString* best = [NSApp.effectiveAppearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]];
    return comic_native::textTheme(CCThemeId().UTF8String, [best isEqualToString:NSAppearanceNameDarkAqua]);
}
static NSColor* CCHex(unsigned c) {
    return [NSColor colorWithSRGBRed:(c >> 16) / 255.0 green:((c >> 8) & 255) / 255.0 blue:(c & 255) / 255.0 alpha:1];
}
// The person a run of text names, for its menu and double-click.
static NSString* const CCNickAttribute = @"CCNick";
// The IRCv3 msgid of a message line, for Reply / React / Edit / Remove menus.
static NSString* const CCMsgIdAttribute = @"CCMsgId";

@interface CCRecord : NSObject
@property(nonatomic) BOOL message, action, mine, mention, edited;
@property(nonatomic) CCLine kind;
@property(nonatomic, copy) NSString *nick, *rank, *text, *msgId, *replyQuote;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* reactions;
@property(nonatomic, strong) NSDate* time;
@end
@implementation CCRecord
@end

@interface CCTranscript : NSObject
@property(nonatomic, strong, readonly) NSTextStorage* storage;
@property(nonatomic) BOOL timestamps;
// text carries the IRC formatting codes; the Comic Chat annotation is gone.
- (void)message:(NSString*)nick text:(NSString*)text action:(BOOL)action
             me:(NSString*)me rank:(NSString*)rank time:(NSDate*)time;
- (void)message:(NSString*)nick text:(NSString*)text action:(BOOL)action
             me:(NSString*)me rank:(NSString*)rank time:(NSDate*)time
          msgId:(NSString*)msgId replyQuote:(NSString*)replyQuote;
- (CCRecord*)recordForId:(NSString*)msgId;
- (BOOL)editId:(NSString*)msgId text:(NSString*)text;
- (BOOL)reactId:(NSString*)msgId nick:(NSString*)nick emoji:(NSString*)emoji add:(BOOL)add;
- (BOOL)removeId:(NSString*)msgId;
// One event line. A notice's text starts with "-sender- ".
- (void)line:(CCLine)kind text:(NSString*)text;
- (void)clear;
- (void)prepend:(CCTranscript*)older;
- (void)redraw;                          // after the theme changes
- (NSString*)plainText;                  // "[12:34] <nick> text" lines, to save
- (NSAttributedString*)printable;        // on white, whatever the theme
@end

@implementation CCTranscript {
    NSMutableArray<CCRecord*>* _records;
    const comic_native::TextTheme* _theme;
}
- (instancetype)init {
    if (!(self = [super init])) return nil;
    _storage = [[NSTextStorage alloc] init];
    _records = [NSMutableArray array];
    _timestamps = YES;
    return self;
}
- (void)clear {
    [_records removeAllObjects];
    [_storage setAttributedString:[[NSAttributedString alloc] init]];
}
- (void)prepend:(CCTranscript*)older {
    if (!older->_records.count) return;
    [_records insertObjects:older->_records atIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, older->_records.count)]];
    [self redraw];
}
- (void)redraw { [self redrawWith:&CCTheme()]; }
- (void)redrawWith:(const comic_native::TextTheme*)theme {
    _theme = theme;
    [_storage beginEditing];
    [_storage setAttributedString:[[NSAttributedString alloc] init]];
    for (CCRecord* record in _records) [self draw:record];
    [_storage endEditing];
}
- (NSAttributedString*)printable {
    const comic_native::TextTheme* was = _theme;
    [self redrawWith:was && was->classic ? was : &comic_native::kTextThemes[0]];
    NSAttributedString* copy = [_storage copy];
    [self redrawWith:was ?: &CCTheme()];
    return copy;
}
- (NSString*)clock:(NSDate*)time {
    static NSDateFormatter* clock;
    if (!clock) { clock = [[NSDateFormatter alloc] init]; clock.dateFormat = @"HH:mm"; }
    return [clock stringFromDate:time];
}
- (NSString*)plainText {
    NSMutableString* all = [NSMutableString string];
    for (CCRecord* r in _records) {
        NSMutableString* text = [NSMutableString string];
        for (NSUInteger i = 0; i < r.text.length; ++i) {
            const unichar c = [r.text characterAtIndex:i];
            if (c == 3) {  // colour digits go with the code
                while (i + 1 < r.text.length && isdigit([r.text characterAtIndex:i + 1])) ++i;
                if (i + 2 < r.text.length && [r.text characterAtIndex:i + 1] == ',' && isdigit([r.text characterAtIndex:i + 2]))
                    for (++i; i + 1 < r.text.length && isdigit([r.text characterAtIndex:i + 1]);) ++i;
            } else if (c >= 0x20) [text appendFormat:@"%C", c];
        }
        [all appendFormat:@"[%@] ", [self clock:r.time]];
        if (r.message && r.action) [all appendFormat:@"* %@ %@\n", r.nick, text];
        else if (r.message) [all appendFormat:@"<%@%@> %@\n", r.rank ?: @"", r.nick, text];
        else [all appendFormat:@"%@%@\n", r.kind == CCLineNotice || r.kind == CCLinePlain ? @"" : @"* ", text];
    }
    return all;
}

// --- drawing
- (NSFont*)font:(CGFloat)size weight:(NSFontWeight)weight {
    return [NSFont monospacedSystemFontOfSize:12.5 weight:weight];
}
- (NSDictionary*)style:(unsigned)colour size:(CGFloat)size weight:(NSFontWeight)weight {
    return @{NSFontAttributeName: [self font:size weight:weight], NSForegroundColorAttributeName: CCHex(colour)};
}
- (void)put:(NSString*)text style:(NSDictionary*)style into:(NSMutableAttributedString*)row {
    if (text.length) [row appendAttributedString:[[NSAttributedString alloc] initWithString:text attributes:style]];
}
- (void)putName:(NSString*)shown full:(NSString*)nick style:(NSDictionary*)style into:(NSMutableAttributedString*)row {
    NSMutableDictionary* named = [style mutableCopy];
    named[CCNickAttribute] = nick;
    [self put:shown style:named into:row];
}
// The columns, in characters of the fixed font: the time, the nick ending at
// CCNickEnd, and the message from CCTextStart, where wrapped lines return to.
static const int CCNickWidth = 14, CCNickEnd = 21, CCTextStart = 23;

// Text with its IRC formatting codes and links.
- (void)putText:(NSString*)text base:(NSDictionary*)base into:(NSMutableAttributedString*)row {
    static NSArray<NSColor*>* palette;
    if (!palette) {
        const unsigned rgb[16] = {0xffffff, 0x000000, 0x00007f, 0x009300, 0xff0000, 0x7f0000, 0x9c009c, 0xfc7f00,
                                  0xffff00, 0x00fc00, 0x009393, 0x00ffff, 0x0000fc, 0xff00ff, 0x7f7f7f, 0xd2d2d2};
        NSMutableArray* list = [NSMutableArray array];
        for (unsigned c : rgb)
            [list addObject:[NSColor colorWithSRGBRed:(c >> 16) / 255.0 green:((c >> 8) & 255) / 255.0 blue:(c & 255) / 255.0 alpha:1]];
        palette = list;
    }
    const NSUInteger from = row.length;
    bool bold = false, italic = false, underline = false, strike = false, reverse = false;
    NSInteger fore = -1, back = -1;
    NSMutableString* run = [NSMutableString string];
    auto flush = [&] {
        if (!run.length) return;
        NSMutableDictionary* style = [base mutableCopy];
        NSFont* font = base[NSFontAttributeName];
        if (bold) font = [NSFontManager.sharedFontManager convertFont:font toHaveTrait:NSBoldFontMask];
        if (italic) font = [NSFontManager.sharedFontManager convertFont:font toHaveTrait:NSItalicFontMask];
        style[NSFontAttributeName] = font;
        if (underline) style[NSUnderlineStyleAttributeName] = @(NSUnderlineStyleSingle);
        if (strike) style[NSStrikethroughStyleAttributeName] = @(NSUnderlineStyleSingle);
        if (fore >= 0 && fore < 16) style[NSForegroundColorAttributeName] = palette[NSUInteger(fore)];
        if (back >= 0 && back < 16) style[NSBackgroundColorAttributeName] = palette[NSUInteger(back)];
        if (reverse) {
            style[NSForegroundColorAttributeName] = CCHex(CCTheme().background);
            style[NSBackgroundColorAttributeName] = CCHex(CCTheme().text);
        }
        [self put:run style:style into:row];
        [run setString:@""];
    };
    const NSUInteger n = text.length;
    auto digit = [&](NSUInteger at) { return at < n && [text characterAtIndex:at] >= '0' && [text characterAtIndex:at] <= '9'; };
    for (NSUInteger i = 0; i < n; ++i) {
        const unichar c = [text characterAtIndex:i];
        if (c == '\n' || c == '\t' || c == '\r') { [run appendString:@" "]; continue; }
        if (c >= 0x20) { [run appendFormat:@"%C", c]; continue; }
        flush();
        if (c == 0x02) bold = !bold;
        else if (c == 0x1d) italic = !italic;
        else if (c == 0x1f) underline = !underline;
        else if (c == 0x1e) strike = !strike;
        else if (c == 0x16) reverse = !reverse;
        else if (c == 0x0f) { bold = italic = underline = strike = reverse = false; fore = back = -1; }
        else if (c == 0x03) {
            auto number = [&](NSInteger* out) {
                if (!digit(i + 1)) return false;
                NSInteger value = [text characterAtIndex:++i] - '0';
                if (digit(i + 1)) value = value * 10 + ([text characterAtIndex:++i] - '0');
                *out = value;
                return true;
            };
            NSInteger value = -1;
            if (!number(&value)) { fore = back = -1; continue; }
            fore = value;
            if (i + 1 < n && [text characterAtIndex:i + 1] == ',' && digit(i + 2)) {
                ++i;
                number(&value);
                back = value;
            }
        }
    }
    flush();
    static NSDataDetector* links;
    if (!links) links = [NSDataDetector dataDetectorWithTypes:NSTextCheckingTypeLink error:nil];
    [links enumerateMatchesInString:row.string options:0 range:NSMakeRange(from, row.length - from)
                         usingBlock:^(NSTextCheckingResult* found, NSMatchingFlags, BOOL*) {
        NSString* scheme = found.URL.scheme.lowercaseString;
        if ([@[@"http", @"https", @"ftp"] containsObject:scheme ?: @""])
            [row addAttribute:NSLinkAttributeName value:found.URL range:found.range];
    }];
}

// Every line of every text window has the same three columns.
- (void)draw:(CCRecord*)r {
    const comic_native::TextTheme& t = *_theme;
    const bool classic = t.classic;
    const CGFloat size = 12.5;
    NSMutableAttributedString* row = [[NSMutableAttributedString alloc] init];
    NSDictionary* when = [self style:t.muted size:size weight:NSFontWeightRegular];
    if (self.timestamps) [self put:[NSString stringWithFormat:classic ? @"[%@] " : @"%@", [self clock:r.time]] style:when into:row];

    if (r.message) {
        const unsigned colour = r.action ? t.action : r.mention ? t.mention : t.text;
        NSDictionary* base = [self style:colour size:size weight:NSFontWeightRegular];
        const unsigned name = classic ? colour : r.mention ? t.mention : comic_native::nickColour(t, r.nick.UTF8String);
        NSDictionary* who = [self style:name size:size weight:classic ? NSFontWeightRegular : NSFontWeightSemibold];
        if (r.action) {
            [self put:classic ? @"* " : @"\t*\t" style:[self style:t.action size:size weight:NSFontWeightSemibold] into:row];
            [self putName:r.nick full:r.nick style:who into:row];
            [self put:@" " style:base into:row];
        } else if (classic) {
            [self put:[NSString stringWithFormat:@"<%@", r.rank ?: @""] style:who into:row];
            [self putName:r.nick full:r.nick style:who into:row];
            [self put:@"> " style:who into:row];
        } else {
            [self put:@"\t" style:who into:row];
            [self put:r.rank ?: @"" style:when into:row];
            const NSUInteger room = CCNickWidth - r.rank.length;
            NSString* shown = r.nick.length > room ? [[r.nick substringToIndex:room - 1] stringByAppendingString:@"…"] : r.nick;
            [self putName:shown full:r.nick style:who into:row];
            [self put:@"\t" style:who into:row];
        }
        if (r.replyQuote.length) {
            NSDictionary* quoteStyle = [self style:t.muted size:size - 1 weight:NSFontWeightRegular];
            [self put:[NSString stringWithFormat:@"↪ %@  ", r.replyQuote] style:quoteStyle into:row];
        }
        [self putText:r.text base:base into:row];
        if (r.edited) {
            [self put:@" (edited)" style:[self style:t.muted size:size - 1.5 weight:NSFontWeightRegular] into:row];
        }
        if (r.reactions.count) {
            NSArray<NSString*>* keys = [r.reactions.allKeys sortedArrayUsingSelector:@selector(compare:)];
            for (NSString* emoji in keys) {
                NSArray<NSString*>* whoReacted = r.reactions[emoji];
                if (!whoReacted.count) continue;
                NSMutableDictionary* badge = [[self style:t.accent size:size - 1 weight:NSFontWeightRegular] mutableCopy];
                badge[NSToolTipAttributeName] = [whoReacted componentsJoinedByString:@", "];
                [self put:[NSString stringWithFormat:@"  [%@ %lu]", emoji, (unsigned long)whoReacted.count] style:badge into:row];
            }
        }
        if (r.msgId.length) [row addAttribute:CCMsgIdAttribute value:r.msgId range:NSMakeRange(0, row.length)];
    } else {
        unsigned colour = t.event, mark = t.muted;
        NSString* sign = @"--";
        NSString* text = r.text;
        switch (r.kind) {
        case CCLineJoin: mark = t.join; sign = @"→"; colour = classic ? t.join : t.event; break;
        case CCLinePart: mark = t.leave; sign = @"←"; colour = classic ? t.join : t.event; break;
        case CCLineQuit: mark = t.leave; sign = @"←"; colour = classic ? t.leave : t.event; break;
        case CCLineKick: mark = t.alert; sign = @"✕"; break;
        case CCLineMode: case CCLineNick: case CCLineTopic: mark = t.accent; break;
        case CCLineNotice: {
            colour = mark = t.notice;
            sign = @"-!-";
            // "-who- text": the sender moves into the nick column.
            const NSRange end = [text rangeOfString:@"- "];
            if (!classic && [text hasPrefix:@"-"] && end.location != NSNotFound && end.location > 1) {
                NSString* from = [[text substringWithRange:NSMakeRange(1, end.location - 1)] componentsSeparatedByString:@":"].firstObject;
                if (from.length > CCNickWidth - 2) from = [[from substringToIndex:CCNickWidth - 3] stringByAppendingString:@"…"];
                sign = [NSString stringWithFormat:@"-%@-", from];
                text = [text substringFromIndex:NSMaxRange(end)];
            }
            break;
        }
        case CCLineCtcp: case CCLineError: colour = mark = t.alert; sign = @"!"; break;
        case CCLineOwn: colour = t.muted; sign = @"›"; break;
        case CCLinePlain: case CCLineMotd: colour = t.text; sign = @"--"; break;
        default: break;
        }
        NSDictionary* base = [self style:colour size:size weight:NSFontWeightRegular];
        if (classic) {
            const BOOL plain = r.kind == CCLinePlain || r.kind == CCLineNotice || r.kind == CCLineMotd || r.kind == CCLineCtcp ||
                               r.kind == CCLineOwn;
            if (!plain) [self put:@"* " style:base into:row];
        } else {
            [self put:[NSString stringWithFormat:@"\t%@\t", sign] style:[self style:mark size:size weight:NSFontWeightRegular] into:row];
        }
        [self putText:text base:base into:row];
    }
    if (!row.length) return;

    const CGFloat cell = [@"0" sizeWithAttributes:@{NSFontAttributeName: [self font:size weight:NSFontWeightRegular]}].width;
    NSMutableParagraphStyle* style = [[NSMutableParagraphStyle alloc] init];
    style.lineBreakMode = NSLineBreakByWordWrapping;
    if (classic) {
        style.lineSpacing = 1;
        style.headIndent = self.timestamps ? cell * 8 : 0;
    } else {
        style.tabStops = @[[[NSTextTab alloc] initWithTextAlignment:NSTextAlignmentRight location:cell * CCNickEnd options:@{}],
                           [[NSTextTab alloc] initWithTextAlignment:NSTextAlignmentLeft location:cell * CCTextStart options:@{}]];
        style.headIndent = cell * CCTextStart;
        style.lineSpacing = 2;
        style.paragraphSpacing = 3;
    }
    [row addAttribute:NSParagraphStyleAttributeName value:style range:NSMakeRange(0, row.length)];
    if (_storage.length)
        [row insertAttributedString:[[NSAttributedString alloc] initWithString:@"\n" attributes:[row attributesAtIndex:0 effectiveRange:nil]]
                            atIndex:0];
    [_storage appendAttributedString:row];
}
- (void)add:(CCRecord*)record {
    [_records addObject:record];
    // Old lines go, a quarter at a time, once there are many.
    if (_records.count > 4000) {
        [_records removeObjectsInRange:NSMakeRange(0, 1000)];
        [self redraw];
        return;
    }
    if (!_theme) _theme = &CCTheme();
    [_storage beginEditing];
    [self draw:record];
    [_storage endEditing];
}
- (void)message:(NSString*)nick text:(NSString*)text action:(BOOL)action
             me:(NSString*)me rank:(NSString*)rank time:(NSDate*)time {
    [self message:nick text:text action:action me:me rank:rank time:time msgId:nil replyQuote:nil];
}
- (void)message:(NSString*)nick text:(NSString*)text action:(BOOL)action
             me:(NSString*)me rank:(NSString*)rank time:(NSDate*)time
          msgId:(NSString*)msgId replyQuote:(NSString*)replyQuote {
    CCRecord* r = [[CCRecord alloc] init];
    r.message = YES;
    r.action = action;
    r.nick = nick ?: @"";
    r.rank = rank;
    r.text = text ?: @"";
    r.msgId = msgId.length ? msgId : nil;
    r.replyQuote = replyQuote.length ? replyQuote : nil;
    r.time = time ?: NSDate.date;
    r.mine = me && nick && [nick caseInsensitiveCompare:me] == NSOrderedSame;
    if (!r.mine && me.length) {
        NSString* pattern = [NSString stringWithFormat:@"(?<![\\w\\-\\[\\]`^{}|])%@(?![\\w\\-\\[\\]`^{}|])",
                             [NSRegularExpression escapedPatternForString:me]];
        r.mention = [text rangeOfString:pattern options:NSRegularExpressionSearch | NSCaseInsensitiveSearch].location != NSNotFound;
    }
    [self add:r];
}
- (CCRecord*)recordForId:(NSString*)msgId {
    if (!msgId.length) return nil;
    for (CCRecord* r in _records.reverseObjectEnumerator)
        if (r.msgId && [r.msgId isEqualToString:msgId]) return r;
    return nil;
}
- (BOOL)editId:(NSString*)msgId text:(NSString*)text {
    CCRecord* r = [self recordForId:msgId];
    if (!r) return NO;
    r.text = text ?: @"";
    r.edited = YES;
    [self redraw];
    return YES;
}
- (BOOL)reactId:(NSString*)msgId nick:(NSString*)nick emoji:(NSString*)emoji add:(BOOL)add {
    CCRecord* r = [self recordForId:msgId];
    if (!r || !nick.length || !emoji.length) return NO;
    if (!r.reactions) r.reactions = [NSMutableDictionary dictionary];
    NSMutableArray<NSString*>* who = r.reactions[emoji];
    if (add) {
        if (!who) { who = [NSMutableArray array]; r.reactions[emoji] = who; }
        for (NSString* existing in who)
            if ([existing caseInsensitiveCompare:nick] == NSOrderedSame) return NO;
        [who addObject:nick];
    } else if (who) {
        NSIndexSet* matches = [who indexesOfObjectsPassingTest:^BOOL(NSString* obj, NSUInteger, BOOL*) {
            return [obj caseInsensitiveCompare:nick] == NSOrderedSame;
        }];
        if (!matches.count) return NO;
        [who removeObjectsAtIndexes:matches];
        if (!who.count) [r.reactions removeObjectForKey:emoji];
    } else {
        return NO;
    }
    [self redraw];
    return YES;
}
- (BOOL)removeId:(NSString*)msgId {
    if (!msgId.length) return NO;
    NSUInteger idx = [_records indexOfObjectWithOptions:NSEnumerationReverse passingTest:^BOOL(CCRecord* r, NSUInteger, BOOL*) {
        return r.msgId && [r.msgId isEqualToString:msgId];
    }];
    if (idx == NSNotFound) return NO;
    [_records removeObjectAtIndex:idx];
    [self redraw];
    return YES;
}
- (void)line:(CCLine)kind text:(NSString*)text {
    if (!text.length) return;
    CCRecord* r = [[CCRecord alloc] init];
    r.kind = kind;
    r.text = text;
    r.time = NSDate.date;
    [self add:r];
}
@end

// ---------------------------------------------------------------- text view
// Right-click on a name gives the member menu; double-click opens a query.
@interface CCChatText : NSTextView
@property(nonatomic, copy) NSMenu* (^menuForName)(NSString* name);  // nil: not a person
@property(nonatomic, copy) NSMenu* (^menuForMessage)(NSString* msgId);  // nil: no message actions
@property(nonatomic, copy) NSMenu* (^menuForBackground)(void);  // context menu on empty transcript space
@property(nonatomic, copy) void (^openName)(NSString* name);
@end
@implementation CCChatText
- (NSString*)msgIdAt:(NSEvent*)event {
    const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    const NSUInteger at = [self characterIndexForInsertionAtPoint:p];
    if (at >= self.string.length) return nil;
    return [self.textStorage attribute:CCMsgIdAttribute atIndex:at effectiveRange:nil];
}
- (NSString*)nameAt:(NSEvent*)event {
    const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    const NSUInteger at = [self characterIndexForInsertionAtPoint:p];
    NSString* all = self.string;
    if (at >= all.length) return nil;
    // A name in the nick column carries the whole nick, even when cut short.
    if (NSString* nick = [self.textStorage attribute:CCNickAttribute atIndex:at effectiveRange:nil]) return nick;
    static NSCharacterSet* name;
    if (!name) {
        NSMutableCharacterSet* set = [NSCharacterSet.alphanumericCharacterSet mutableCopy];
        [set addCharactersInString:@"_-[]\\`^{}|"];
        name = set;
    }
    NSUInteger from = at, to = at;
    while (from > 0 && [name characterIsMember:[all characterAtIndex:from - 1]]) --from;
    while (to < all.length && [name characterIsMember:[all characterAtIndex:to]]) ++to;
    return to > from ? [all substringWithRange:NSMakeRange(from, to - from)] : nil;
}
- (NSMenu*)menuForEvent:(NSEvent*)event {
    NSString* word = [self nameAt:event];
    NSString* msgId = [self msgIdAt:event];
    // Right-clicking directly on a nick keeps the member menu; otherwise offer message actions.
    const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    const NSUInteger at = [self characterIndexForInsertionAtPoint:p];
    const BOOL onNickCol = at < self.string.length && [self.textStorage attribute:CCNickAttribute atIndex:at effectiveRange:nil] != nil;
    if (onNickCol && word && self.menuForName) {
        if (NSMenu* m = self.menuForName(word)) return m;
    }
    if (msgId && self.menuForMessage) {
        if (NSMenu* m = self.menuForMessage(msgId)) return m;
    }
    NSMenu* menu = word && self.menuForName ? self.menuForName(word) : nil;
    if (menu) return menu;
    if (self.menuForBackground) {
        if (NSMenu* bg = self.menuForBackground()) return bg;
    }
    return [super menuForEvent:event];
}
- (void)mouseDown:(NSEvent*)event {
    if (event.clickCount == 2) {
        NSString* word = [self nameAt:event];
        if (word && self.menuForName && self.menuForName(word) && self.openName) { self.openName(word); return; }
    }
    [super mouseDown:event];
}
@end
