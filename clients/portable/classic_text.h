#pragma once
#include "../windows/classic_format.h"
#include <QFontDatabase>
#include <QRegularExpression>
#include <QTextBoundaryFinder>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <algorithm>
#include <iterator>
#include <memory>

namespace comic_text {
using Formats=QList<QTextLayout::FormatRange>;
inline constexpr QRgb colors[]={0xffffff,0,0x000080,0x008000,0xff0000,0x800000,0x800080,0x808000,
                                0xffff00,0x00ff00,0x008080,0x00ffff,0x0000ff,0xff00ff,0x808080,0xc0c0c0};

inline QString specialFont(bool fixed) {
    const QStringList nativeNames=fixed ? QStringList{"Courier","Courier New","LinePrinter","Terminal","Fixedsys"} :
                                          QStringList{"Symbol","Wingdings","HM Phonetic","Marlett"};
    const auto families=QFontDatabase::families();
    for (const auto& name:nativeNames) if (families.contains(name)) return name;
    if (fixed) {
        const auto system=QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
        if (QFontDatabase::isFixedPitch(system)) return system;
        for (const auto& name:families) if (QFontDatabase::isFixedPitch(name)) return name;
    }
    return {};
}
// Clip format and URL runs to a piece of the source. A continuation prefix
// occupies new characters and keeps the complete, original-case link target.
inline Formats slice(const Formats& all,int start,int count,int prefix=0) {
    Formats result;
    for (const auto& run:all) {
        const int begin=std::max(start,run.start), end=std::min(start+count,run.start+run.length);
        if (end>begin) result.append({prefix+begin-start,end-begin,run.format});
    }
    return result;
}

inline QTextCharFormat effect(std::uint16_t state) {
    using namespace classic_format;
    QTextCharFormat fmt;
    if (state&wBold) fmt.setFontWeight(QFont::Bold);
    if (state&wItalic) fmt.setFontItalic(true);
    if (state&wUnderline) fmt.setFontUnderline(true);
    if (state&wFixedPitch) {
        static const auto face=specialFont(true);
        if (!face.isEmpty()) fmt.setFontFamilies({face});
    }
    if (state&wSymbol) {
        static const auto face=specialFont(false);
        if (!face.isEmpty()) fmt.setFontFamilies({face});
    }
    if (state&wForeground) {
        const int fg=(state>>4)&15;
        if ((state&wBackground) && fg==(state&15)) fmt.setForeground(Qt::transparent);
        else if (fg!=0) fmt.setForeground(QColor::fromRgb(colors[fg]));
    }
    return fmt;
}

inline std::uint16_t word(const QTextCharFormat& fmt) {
    using namespace classic_format;
    std::uint16_t bits=0;
    if (fmt.fontWeight()>=QFont::Bold) bits|=wBold;
    if (fmt.fontItalic()) bits|=wItalic;
    if (fmt.fontUnderline()) bits|=wUnderline;
    if (fmt.fontFixedPitch()) bits|=wFixedPitch;
    if (fmt.property(QTextFormat::FontFamilies).toStringList().contains("Symbol",Qt::CaseInsensitive)) bits|=wSymbol;
    const auto color=[](const QBrush& brush) {
        const auto rgb=brush.color().rgb()&0xffffff;
        const auto found=std::find(std::begin(colors),std::end(colors),rgb);
        return found==std::end(colors)?1:int(found-std::begin(colors));
    };
    if (fmt.foreground().style()!=Qt::NoBrush) bits|=wForeground|(color(fmt.foreground())<<4);
    if (fmt.background().style()!=Qt::NoBrush) bits|=wBackground|color(fmt.background());
    return bits;
}

inline QString encode(const QTextDocument& doc,const QString& plain,int first,int length) {
    QString result;
    std::uint16_t previous=0;
    const int end=first+length;
    // sendMessage validates single-line IRC payloads. Keep paragraph
    // separators here so a pasted multiline draft follows the same check.
    int at=first;
    for (auto block=doc.findBlock(first);block.isValid() && block.position()<end;block=block.next()) {
        for (auto it=block.begin();!it.atEnd();++it) {
            const auto fragment=it.fragment();
            const int start=std::max(first,fragment.position());
            const int stop=std::min(end,fragment.position()+fragment.length());
            if (start>=stop) continue;
            if (start>at) result+=plain.mid(at,start-at);
            const auto bits=word(fragment.charFormat());
            if (bits!=previous) {
                char change[16]{};
                const int count=classic_format::writeChange(change,previous,bits,plain.at(start).toLatin1());
                result+=QString::fromLatin1(change,count);
                previous=bits;
            }
            result+=plain.mid(start,stop-start);
            at=stop;
        }
    }
    if (at<end) result+=plain.mid(at,end-at);
    return result;
}

inline Formats parse(QString& source) {
    QString plain;
    QVector<std::uint16_t> effects;
    plain.reserve(source.size());
    effects.reserve(source.size());
    std::uint16_t state=0;
    const auto* data=source.utf16();
    const auto* end=data+source.size();
    for (const auto* p=data;p<end;) {
        if (classic_format::control(*p)) {p=classic_format::skip(p,&state);continue;}
        plain.append(*p?QChar(*p):QChar(QChar::ReplacementCharacter));
        ++p;
        effects.append(state);
    }
    source=std::move(plain);
    // The protocols are the original urlfind.cpp list. Delimiters at the end
    // of a sentence are excluded while balanced URL parentheses survive.
    static const QRegularExpression url(QStringLiteral(R"((?<![\w+.-])(?:mic|http|file|ftp|news|mailto|https|gopher|telnet|nntp|wais|prospero):[^\s<>"']+)"),
        QRegularExpression::CaseInsensitiveOption);
    struct Link {int start,end; QString target;};
    QVector<Link> links;
    auto matches=url.globalMatch(source);
    while (matches.hasNext() && links.size()<16) {
        const auto m=matches.next();
        QString target=m.captured();
        auto parens=target.count(')')-target.count('(');
        auto brackets=target.count(']')-target.count('[');
        while (!target.isEmpty()) {
            if (target.endsWith(')') && parens>0) --parens;
            else if (target.endsWith(']') && brackets>0) --brackets;
            else if (!QStringLiteral(".,;!?").contains(target.back())) break;
            target.chop(1);
        }
        const int begin=int(m.capturedStart());
        if (target.size()>target.indexOf(':')+1) links.push_back({begin,begin+int(target.size()),target});
    }
    Formats formats;
    int i=0,link=0;
    while (i<effects.size()) {
        while (link<links.size() && i>=links[link].end) ++link;
        const bool anchor=link<links.size() && i>=links[link].start;
        const int limit=link==links.size()?int(effects.size()):(anchor?links[link].end:links[link].start);
        int next=i+1;
        while (next<limit && effects[next]==effects[i]) ++next;
        if (effects[i] || anchor) {
            auto fmt=effect(effects[i]);
            if (anchor) {
                fmt.setAnchor(true);
                fmt.setAnchorHref(links[link].target);
                fmt.setForeground(Qt::blue);
            }
            formats.append({i,next-i,fmt});
        }
        i=next;
    }
    return formats;
}

struct Line {
    int start,length;
    std::shared_ptr<QTextLayout> layout;
    qreal width() const {return layout->lineAt(0).horizontalAdvance();}
};

inline std::shared_ptr<QTextLayout> shape(const QString& text,const Formats& formats,const QFont& base) {
    QFont font=base;
    font.setCapitalization(QFont::AllUppercase);
    auto layout=std::make_shared<QTextLayout>(text,font);
    layout->setFormats(formats);
    QTextOption opt;
    opt.setWrapMode(QTextOption::NoWrap);
    opt.setAlignment(Qt::AlignLeft|Qt::AlignAbsolute);
    layout->setTextOption(opt);
    layout->beginLayout();
    auto line=layout->createLine();
    line.setLineWidth(1000000);
    layout->endLayout();
    return layout;
}

// BreakIntoLines greedily tests complete whitespace-delimited words. Qt
// supplies shaped widths and grapheme boundaries for the forced-word case.
inline Line nextLine(const QString& text,const Formats& formats,const QFont& font,int start,qreal width) {
    const auto* s=text.utf16();
    auto next=[](const ushort* p){return p+1;};
    int end=start;
    std::shared_ptr<QTextLayout> accepted;
    while (end<text.size()) {
        int word=int(classic_format::wordEnd(s+end,next)-s);
        // A return terminates the line, even when adjacent spaces precede it.
        for (int j=end;j<word && classic_format::space(s[j]);++j)
            if (s[j]=='\n' || s[j]=='\r') {word=j;break;}
        if (word==end) break;
        auto candidate=shape(text.mid(start,word-start),slice(formats,start,word-start),font);
        if (candidate->lineAt(0).horizontalAdvance()>width) {
            if (accepted) break;
            const auto wordText=text.mid(start,word-start);
            QTextBoundaryFinder bounds(QTextBoundaryFinder::Grapheme,wordText);
            // Measure grapheme-safe prefixes by binary search. A single
            // oversized grapheme must advance the transcript.
            QVector<int> stops;
            for (int p=bounds.toNextBoundary();p>=0;p=bounds.toNextBoundary()) stops.append(p);
            int lo=0,hi=int(stops.size());
            while (lo+1<hi) {
                const int mid=(lo+hi)/2;
                auto part=shape(text.mid(start,stops[mid]),slice(formats,start,stops[mid]),font);
                if (part->lineAt(0).horizontalAdvance()<=width) lo=mid; else hi=mid;
            }
            end=start+(stops.isEmpty()?1:stops[lo]);
            break;
        }
        end=word;
        accepted=std::move(candidate);
    }
    if (!accepted) accepted=shape(text.mid(start,end-start),slice(formats,start,end-start),font);
    return {start,end-start,std::move(accepted)};
}
// The widest single word, shaped as nextLine measures it: a narrower line
// would have to break the word apart.
inline qreal longestWord(const QString& text,const Formats& formats,const QFont& font) {
    const auto* s=text.utf16();
    auto next=[](const ushort* p){return p+1;};
    qreal widest=0;
    for (int at=0;at<text.size();) {
        const int start=int(classic_format::wordStart(s+at,next)-s);
        const int end=int(classic_format::wordEnd(s+at,next)-s);
        if (end<=start) break;
        widest=std::max(widest,shape(text.mid(start,end-start),slice(formats,start,end-start),font)->lineAt(0).horizontalAdvance());
        at=end;
    }
    return widest;
}
inline int following(const QString& text,int end) {
    const auto* data=text.utf16();
    return int(classic_format::wordStart(data+end,[](const ushort* p){return p+1;})-data);
}
}
