#include "stdafx.h"
#include "chat.h"
#include "ui.h"
#include "bbox.h"
#include "pe.h"
#include "avatar.h"
class CTraj;
class CSpline;
#include "balloon.h"
#include "../onyx_native/private_balloon.h"
#ifdef COMIC_CHAT_NATIVE_CONTINUATION_TEST
#include "../onyx_native/private_continuation.h"
char *FindFurthestLineBreak(CDC *, int, char *, CDWordArray *, int &, int &);
#endif
#include <algorithm>
#include <array>
#include <vector>

namespace {
using namespace classic_private_balloon;
using Pixels = std::vector<std::uint32_t>;

void map(CDC &dc) {
    dc.SetMapMode(MM_ANISOTROPIC);
    dc.SetWindowExt(width * 15, -height * 15);
    dc.SetViewportExt(width, height);
}

bool reference(CWnd &owner, const char *sample, int wrap, int anchor, Pixels &output, std::string *rest = nullptr) {
    CClientDC metricsDC(&owner);
    auto *savedDC = cui.m_pvClientDC;
    cui.m_pvClientDC = &metricsDC;
    struct Reset {
        void *prior;
        ~Reset() { cui.m_pvClientDC = prior; }
    } reset{savedDC};
    CDC dc;
    if (!dc.CreateCompatibleDC(nullptr))
        return false;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *pixels = nullptr;
    auto handle = CreateDIBSection(dc.GetSafeHdc(), &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!handle)
        return false;
    CBitmap bitmap;
    bitmap.Attach(handle);
    CFont font;
    LOGFONTA lf{};
    lf.lfHeight = -180;
    lf.lfCharSet = ANSI_CHARSET;
    strcpy_s(lf.lfFaceName, "Comic Sans MS");
    if (!font.CreateFontIndirect(&lf))
        return false;
    const int saved = dc.SaveDC(), mSaved = metricsDC.SaveDC();
    struct Restore {
        CDC &a;
        CDC &b;
        int x, y;
        ~Restore() {
            a.RestoreDC(x);
            b.RestoreDC(y);
        }
    } restore{dc, metricsDC, saved, mSaved};
    dc.SelectObject(&bitmap);
    map(dc);
    map(metricsDC);
    metricsDC.SelectObject(&font);
    char face[LF_FACESIZE]{};
    bool kern = GetTextFaceA(metricsDC.GetSafeHdc(), LF_FACESIZE, face) && !strcmp(face, "Comic Sans MS");
    CFontInfo fontInfo(&font, RGB(0, 0, 0), kern ? -40 : 0, kern ? 30 : 0);
    CBWoodringNormal balloon(sample, nullptr, nullptr, 0, &fontInfo);
    balloon.m_bbox = {};
    if (!balloon.SetBBox(0, -height * 15, wrap * 15 + 200, 0))
        return false;
    if (rest) {
#ifdef COMIC_CHAT_NATIVE_CONTINUATION_TEST
        // Independent plain-speech transcription of the original 2.5 beta-1 balloon.cpp's
        // SplitHeight boundary, before the modern ContinuationCut extraction.
        // The original Woodring constructor capitalizes its private label.
        std::string expectedLabel(balloon.m_str), expectedRest;
        const auto &fit = *balloon.m_fInfo;
        if (fit.m_nLines > 3) {
            int widthUsed = 0, heightUsed = 0;
            const auto *end = FindFurthestLineBreak(&metricsDC,
                fit.m_bbox.Right - fit.m_bbox.Left - fontInfo.m_continuationWidth,
                fit.m_rgszStarts[2], nullptr, widthUsed, heightUsed);
            size_t cut = size_t(end - balloon.m_str);
            if (cut <= 3 && expectedLabel.starts_with("...") && expectedLabel.size() > 3)
                cut = 4;
            if (cut >= expectedLabel.size()) return false;
            const auto next = expectedLabel.find_first_not_of(' ', cut);
            expectedRest = "..." + (next == std::string::npos ? std::string{} : expectedLabel.substr(next));
            expectedLabel.resize(cut);
            expectedLabel += "...";
        }
#endif
        CDWordArray *format = nullptr;
        char *link = nullptr;
        char *next = balloon.SplitHeight(400 + 3 * fontInfo.m_lineHeight,&format,&link);
        if (format || link) return false;
        *rest = next ? next : "";
        free(next);
#ifdef COMIC_CHAT_NATIVE_CONTINUATION_TEST
        if (expectedLabel != balloon.m_str || expectedRest != *rest) {
            fprintf(stderr,"Original split differs at wrap %d (label %zu/%zu, rest %zu/%zu).\n",
                    wrap,expectedLabel.size(),strlen(balloon.m_str),expectedRest.size(),rest->size());
            return false;
        }
#endif
    }
    RECT cloud{};
    balloon.GetCloudBBox(&cloud);
    const int cloudWidth = cloud.right - cloud.left;
    balloon.m_bbox.Left += (width * 15 - cloudWidth) / 2 - cloud.left;
    balloon.m_bbox.Top += -6 * 15 - cloud.top;
    balloon.GetCloudBBox(&cloud);
    balloon.m_routeRgn.Left = static_cast<short>(cloud.left);
    balloon.m_routeRgn.Right = static_cast<short>(cloud.right);
    CBodySingle speaker(0);
    speaker.m_arrowX = static_cast<short>(15 * anchor);
    speaker.m_bbox.Top = -(height - 12) * 15;
    balloon.m_speaker = &speaker;
    memset(pixels, 0xdb, output.size() * sizeof(unsigned));
    RECT page{0, 0, width * 15, -height * 15};
    POINT origin{};
    balloon.Draw(&dc, &origin, &page);
    if (!GdiFlush())
        return false;
    memcpy(output.data(), pixels, output.size() * sizeof(unsigned));
    return true;
}
} // namespace

bool checkPrivateBalloon(CWnd &owner, std::string_view live) {
    using namespace classic_private_balloon;
    CDC noDC, metricsDC;
    CFont noFont;
    if (!metricsDC.CreateCompatibleDC(nullptr)) return false;
    CFontInfo missingContext(noDC, &noFont, RGB(0,0,0), -40, 30);
    CFontInfo missingFont(metricsDC, &noFont, RGB(0,0,0), -40, 30);
    CFontInfo missingLegacyContext(&noFont, RGB(0,0,0), -40, 30);
    if (missingContext.m_lineHeight || missingFont.m_lineHeight || missingLegacyContext.m_lineHeight) return false;
    Pixels current(width * height), control(width * height);
    auto clear = [&] { SecureZeroMemory(current.data(), current.size() * sizeof(unsigned)); };
    struct Erase {
        decltype(clear) &op;
        ~Erase() { op(); }
    } erase{clear};
    if (cui.GetClientDCPv() || !draw(live, 185, 77, current))
        return false;
    if (!std::all_of(current.begin(), current.end(), [](auto pixel) { return (pixel >> 24) == 0xff; }))
        return false;
#ifdef COMIC_CHAT_NATIVE_CONTINUATION_TEST
    {
        unsigned count = 99;
        std::string sample = "Hello. ";
        for (int i=0;i<8;++i)
            sample += "A rolling stone gathers no moss. ";
        const auto gdiBefore = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        const auto clipboardBefore = GetClipboardSequenceNumber();
#ifdef COMIC_CHAT_NATIVE_LATIN_PAGES
        std::string utf8, ansi;
        for (int i=0;i<7;++i) {
            utf8 += "Caf\xc3\xa9: \xe2\x80\x9c" "Ol\xc3\xa1\xe2\x80\x9d \xe2\x80\x94 \xe2\x82\xac" "5, d\xc3\xa9j\xc3\xa0 vu. ";
            ansi += "Caf\xe9: \x93" "Ol\xe1\x94 \x97 \x80" "5, d\xe9j\xe0 vu. ";
        }
        if (GetACP()==1252) {
            for (int wrap : {144,185,220}) {
                std::string rest=ansi;
                unsigned tested=0;
                do {
                    std::string next;
                    if (tested >= maxContinuationPages ||
                        !reference(owner,rest.c_str(),wrap,160,control,&next) ||
                        !drawContinuationPage(utf8,tested,wrap,160,current,count)) return false;
                    for (size_t i=0;i<current.size();++i)
                        if (((control[i]^current[i])&0xffffffu)!=0) return false;
                    rest=std::move(next);
                    ++tested;
                } while (!rest.empty());
                if (count!=tested || tested<2 || utf8.size()<=192) return false;
                fprintf(stderr,"Compared %u Windows-1252 speech pages at width %d against original GDI.\n",tested,wrap);
            }
            std::string boundary;
            for (int i=0;i<170;++i) boundary+="\xc3\xa9 ";
            boundary+="\xc3\xa9";
            if (boundary.size()!=maxContinuationBytes ||
                !drawContinuationPage(boundary,0,185,160,current,count) || count<2 ||
                !drawContinuationPage(boundary,count-1,185,160,current,count)) return false;
            boundary+="!";
            control=current; count=99;
            if (drawContinuationPage(boundary,0,185,160,current,count) || count!=99 || current!=control) return false;
            const auto previous=theApp.m_charSet;
            theApp.m_charSet=GREEK_CHARSET;
            control=current; count=99;
            const bool accepted=drawContinuationPage(utf8,0,185,160,current,count);
            theApp.m_charSet=previous;
            if (accepted || current!=control || count!=99) return false;
        } else if (drawContinuationPage(utf8,0,185,160,current,count)) return false;
        // A bad scalar even on the last page rejects the whole sequence.
        control=current;
        for (const char* tail : {"\xe9\x9b\xaa","\xf0\x9f\x98\x80","e\xcc\x81","\xc2\xa0",
                                 "\xc2\xad","\xc0\xaf","\xe2\x82","\xe2\x88\x92"}) {
            count=99;
            if (drawContinuationPage(utf8+tail,0,185,160,current,count) || count!=99 || current!=control)
                return false;
        }
#endif
        struct Layout { int wrap, anchor; };
        for (const auto [wrap, anchor] : {Layout{144,77}, Layout{185,77}, Layout{220,77}, Layout{185,160}}) {
            const auto original = sample;
            std::string rest = sample;
            unsigned pages = 0;
            do {
                if (pages >= maxContinuationPages) return false;
                std::string next;
                if (!reference(owner,rest.c_str(),wrap,anchor,control,&next)) {
                    fprintf(stderr,"Continuation reference rejected page %u at width %d\n",pages,wrap); return false;
                }
                if (!drawContinuationPage(sample,pages,wrap,anchor,current,count)) {
                    fprintf(stderr,"Continuation candidate rejected page %u\n",pages); return false;
                }
                for (size_t i=0;i<current.size();++i)
                    if (((control[i]^current[i])&0xffffffu)!=0) {
                        fprintf(stderr,"Continuation page %u GDI mismatch at pixel %zu\n",pages,i); return false;
                    }
                rest=std::move(next);
                ++pages;
            } while (!rest.empty());
            if (pages!=count || pages<3 || sample!=original || sample.size()<=192) return false;
            control=current;
            for (auto rejected : {std::string(513,'w'),std::string("opaque\xe9\x9b\xaa"),std::string("a\nb"),
                                  std::string("a\0b",3),std::string(512,'W')}) {
                count=99;
                if (drawContinuationPage(rejected,0,112,77,current,count) || count!=99 || current!=control)
                    return false;
            }
            count=99;
            if (drawContinuationPage(sample,pages,wrap,anchor,current,count) || count!=99 || current!=control ||
                cui.GetClientDCPv()) return false;
            fprintf(stderr,"Compared %u original speech pages at width %d and anchor %d, 57,600 pixels each.\n",pages,wrap,anchor);
        }
        if (GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) > gdiBefore ||
            GetClipboardSequenceNumber() != clipboardBefore) return false;
    }
#endif
    const auto clipboard = GetClipboardSequenceNumber();
    srand(37);
    const auto expected = rand();
    srand(37);
    if (!draw("Public canary", 185, 77, current) || rand() != expected ||
        clipboard != GetClipboardSequenceNumber())
        return false;
    for (auto wrap : {144, 247}) {
        for (auto anchor : {29, 263}) {
            const char *publicText = "The public reference has a few words.";
            if (!reference(owner, publicText, wrap, anchor, control) ||
                !draw(publicText, wrap, anchor, current))
                return false;
            for (size_t i = 0; i < current.size(); ++i)
                if (((current[i] ^ control[i]) & 0xffffffu) != 0)
                    return false;
            if (std::count_if(current.begin(), current.end(),
                              [](auto pixel) { return (pixel & 0xffffffu) == 0; }) < 10)
                return false;
        }
    }
    if (!draw("HI", 185, 77, control) || !draw("IH", 185, 77, current) || current == control)
        return false;
    // The independent original path receives known Windows-1252 bytes.
    // The private entry point receives the UTF-8 bytes sent by an Onyx client.
    struct Sample { const char* utf8; const char* original; };
    for (const auto sample : {Sample{"caf\xc3\xa9, d\xc3\xa9j\xc3\xa0 vu","caf\xe9, d\xe9j\xe0 vu"},
                              Sample{"\xe2\x80\x9c" "Ol\xc3\xa1" "\xe2\x80\x9d \xe2\x80\x94 \xe2\x82\xac" "5",
                                     "\x93" "Ol\xe1" "\x94 \x97 \x80" "5"}}) {
        for (int wrap : {144,247}) {
            if (GetACP()!=1252) {
                if (draw(sample.utf8,wrap,77,current)) return false;
                continue;
            }
            if (!reference(owner,sample.original,wrap,77,control) || !draw(sample.utf8,wrap,77,current))
                return false;
            for (size_t i=0;i<current.size();++i)
                if ((current[i]>>24)!=255 || ((current[i]^control[i])&0xffffffu)) return false;
        }
    }
    if (GetACP()==1252 && (!draw("caf\xc3\xa9",185,77,current) || !draw("cafe",185,77,control) || current==control))
        return false;
    const auto gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    for (int i = 0; i < 12; ++i)
        if (!draw("A bounded surface", 125 + i, i + 8, current))
            return false;
    if (GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) > gdi)
        return false;
    control = current;
    const std::string longText(193, 'A');
    const char embedded[] = {'A', 0, 'B'};
    for (auto invalid :
         {std::string_view{}, std::string_view("  "), std::string_view(longText),
          std::string_view(embedded, 3), std::string_view("A\nB"), std::string_view("snowman \xe2\x98\x83"),
          std::string_view("\xc0\xaf"), std::string_view("\xc3"), std::string_view("\xed\xa0\x80"),
          std::string_view("A\xc2\x85" "B"), std::string_view("A\xc2\xad" "B"), std::string_view("A\xc2\xa0" "B"),
          std::string_view("e\xcc\x81"), std::string_view("\xe2\x88\x92"), std::string_view("\xf0\x9f\x98\x80")})
        if (draw(invalid, 150, 40, current) || current != control)
            return false;
    if (draw(std::string(192, 'W'), 112, 40, current) || current != control)
        return false;
    const std::string needsContinuation=std::string(190,'W')+"\xc3\xa9";
    if (draw(needsContinuation,112,40,current) || current!=control ||
        draw(needsContinuation+"!",112,40,current) || current!=control) return false;
    return !draw("A", 100, 40, current) && !draw("A", 150, -1, current) &&
           !draw("A", 150, 40, std::span(current).first(4)) && current == control &&
           clipboard == GetClipboardSequenceNumber() && !cui.GetClientDCPv();
}
#ifdef COMIC_CHAT_NATIVE_PAIR_TEST
#include "native-private-pair.h"
#endif
#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
#include "native-bound-pair.h"
#endif
