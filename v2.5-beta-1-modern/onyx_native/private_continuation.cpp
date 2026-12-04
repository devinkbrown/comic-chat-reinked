// Bounded original-engine continuation for the protected navigation build.
#include "stdafx.h"
#include "chat.h"
#include "bbox.h"
#include "pe.h"
#include "avatar.h"
class CSpline;
class CTraj;
#include "balloon.h"
#include "private_continuation.h"
#include "private_label.h"
#include <algorithm>
#include <array>
#include <new>

char *GetNextStart(char *);

namespace classic_private_balloon {
namespace {
constexpr std::string_view marker = "...";
struct Wipe { void *data; size_t size; ~Wipe() { SecureZeroMemory(data, size); } };
struct Page { size_t first, end; bool continues; };
struct Restore { CDC &dc; int id; ~Restore() { dc.RestoreDC(id); } };

bool locate(std::string_view wire, int wrap, std::array<Page, maxContinuationPages> &pages, unsigned &count) {
    CDC dc;
    if (!dc.CreateCompatibleDC(nullptr) || !dc.SetMapMode(MM_ANISOTROPIC) ||
        !SetWindowExtEx(dc.GetSafeHdc(), width * 15, -height * 15, nullptr) ||
        !SetViewportExtEx(dc.GetSafeHdc(), width, height, nullptr))
        return false;
    LOGFONTA lf{};
    lf.lfHeight = -180;
    lf.lfCharSet = ANSI_CHARSET;
    strcpy_s(lf.lfFaceName, "Comic Sans MS");
    CFont font;
    if (!font.CreateFontIndirect(&lf)) return false;
    const int saved = dc.SaveDC();
    if (!saved) return false;
    Restore restore{dc, saved};
    if (!dc.SelectObject(&font)) return false;
    char face[LF_FACESIZE]{};
    const bool kern = GetTextFaceA(dc.GetSafeHdc(), LF_FACESIZE, face) && !strcmp(face, "Comic Sans MS");
    CFontInfo metrics(dc, &font, RGB(0,0,0), kern ? -40 : 0, kern ? 30 : 0);
    if (metrics.m_lineHeight <= 0) return false;

    // Validated Windows-1252 has one original byte per Unicode scalar. Keep
    // source UTF-8 boundaries so the final page never uses a lossy conversion.
    std::array<char,maxContinuationBytes+1> label{};
    Wipe wipeLabelBytes{label.data(),label.size()};
    const int length = encodeLabel(dc.GetSafeHdc(),wire,label);
    if (length<=0) return false;
    const std::string_view input(label.data(),size_t(length));
    std::array<unsigned short,maxContinuationBytes+1> wireOffsets{};
    Wipe wipeOffsets{wireOffsets.data(),sizeof(wireOffsets)};
    size_t scalars=0;
    for (size_t i=0;i<wire.size();++i) {
        if ((static_cast<unsigned char>(wire[i]) & 0xc0)!=0x80)
            wireOffsets[scalars++]=static_cast<unsigned short>(i);
    }
    if (scalars!=input.size()) return false;
    wireOffsets[scalars]=static_cast<unsigned short>(wire.size());
    constexpr int maxLines = 3;
    size_t first = 0;
    for (count = 0; count < pages.size(); ) {
        const size_t prefix = count ? marker.size() : 0;
        std::array<char, maxContinuationBytes + marker.size() + 1> rest{};
        Wipe wipeRest{rest.data(),rest.size()};
        if (prefix) memcpy(rest.data(),marker.data(),prefix);
        memcpy(rest.data()+prefix,input.data()+first,input.size()-first);
        CBWoodringNormal balloon(rest.data(),nullptr,nullptr,0,&metrics);
        const size_t bytes = prefix + input.size() - first;
        Wipe wipeLabel{balloon.m_str,bytes};
        balloon.m_bbox = {};
        balloon.m_bbox.Right = short(wrap * 15);
        if (!balloon.ComputeInternals(dc,false) || !balloon.m_fInfo) return false;
        const auto &fit = *balloon.m_fInfo;
        if (fit.m_nLines < 1 || fit.m_nLines > MAXLINES) return false;
        const bool more = fit.m_nLines > maxLines;
        size_t end = input.size(), next = end;
        if (more) {
            const int cut = balloon.ContinuationCut(dc,maxLines);
            if (cut <= int(prefix) || size_t(cut) >= bytes) return false;
            end = first + size_t(cut) - prefix;
            next = first + size_t(GetNextStart(balloon.m_str+cut)-balloon.m_str) - prefix;
            if (next < end || next >= input.size()) return false;
        } else {
            const int last = fit.m_nLines-1;
            const auto drawn = fit.m_rgszStarts[last] + fit.m_rgiLengths[last];
            if (*GetNextStart(drawn)) return false;
        }
        const size_t wireStart=wireOffsets[first], wireEnd=wireOffsets[end];
        const size_t pageBytes = prefix + wireEnd - wireStart + (more ? marker.size() : 0);
        if (!pageBytes || pageBytes > 192) return false;
        pages[count++] = {wireStart,wireEnd,more};
        if (!more) return true;
        first = next;
    }
    return false;
}
}

bool drawContinuationPage(std::string_view text, unsigned page, int wrap, int anchor,
                          std::span<std::uint32_t> destination, unsigned &count) {
    if (text.empty() || text.size() > maxContinuationBytes || page >= maxContinuationPages ||
        wrap < 112 || wrap > 280 || anchor < 8 || anchor > width-8 || destination.size() != width*height ||
        text.find_first_not_of(' ') == text.npos)
        return false;
#ifndef COMIC_CHAT_NATIVE_LATIN_PAGES
    if (!std::all_of(text.begin(),text.end(),[](unsigned char c) { return c>=32 && c<=126; }))
        return false;
#endif
    try {
        std::array<Page,maxContinuationPages> pages{};
        unsigned total = 0;
        if (!locate(text,wrap,pages,total) || page >= total) return false;
        const auto &part = pages[page];
        std::array<char,193> label{};
        Wipe wipe{label.data(),label.size()};
        size_t used = 0;
        if (page) { memcpy(label.data(),marker.data(),marker.size()); used += marker.size(); }
        memcpy(label.data()+used,text.data()+part.first,part.end-part.first);
        used += part.end-part.first;
        if (part.continues) { memcpy(label.data()+used,marker.data(),marker.size()); used += marker.size(); }
        if (!draw({label.data(),used},wrap,anchor,destination)) return false;
        count = total;
        return true;
    } catch (CException *failure) {
        failure->Delete();
        return false;
    } catch (const std::bad_alloc &) {
        return false;
    }
}
}
