// Original Woodring rendering for the separately gated private viewport.
#include "stdafx.h"
#include "chat.h"
#include "bbox.h"
#include "pe.h"
#include "avatar.h"
class CSpline;
class CTraj;
#include "balloon.h"
#include "private_balloon.h"
#include "private_label.h"
#include <algorithm>
#include <array>
#include <new>

extern "C" void *GetMime();

namespace classic_private_balloon {
namespace {
constexpr int twipsPerPixel = 15;
struct Wipe {
    void *address;
    size_t size;
    ~Wipe() { SecureZeroMemory(address, size); }
};
struct SurfaceWipe : Wipe {
    ~SurfaceWipe() { GdiFlush(); }
};
struct Selection {
    CDC &dc;
    int saved;
    ~Selection() { dc.RestoreDC(saved); }
};

} // namespace

// The original formatter records byte offsets and draws through TextOutA.
// Only hand it bytes that select the same glyphs as the UTF-16 message.
int encodeLabel(HDC dc, std::string_view utf8, std::span<char> label) {
    if (!dc || utf8.empty() || utf8.size()>maxLabelInput || label.size()<=utf8.size()) return 0;
    if (std::all_of(utf8.begin(), utf8.end(), [](unsigned char c) { return c >= 32 && c <= 126; })) {
        memcpy(label.data(), utf8.data(), utf8.size());
        label[utf8.size()] = 0;
        return static_cast<int>(utf8.size());
    }
    constexpr UINT codePage = 1252;
    if (GetACP() != codePage || GetMime() || GetTextCharset(dc) != ANSI_CHARSET) return 0;
#ifdef COMIC_CHAT_NATIVE_LATIN_PAGES
    if (theApp.m_charSet != ANSI_CHARSET && theApp.m_charSet != DEFAULT_CHARSET) return 0;
#endif
    std::array<wchar_t, maxLabelInput> wide{}, roundTrip{};
    Wipe wipeWide{wide.data(), sizeof(wide)}, wipeRoundTrip{roundTrip.data(), sizeof(roundTrip)};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()),
                                          wide.data(), static_cast<int>(wide.size()));
    if (!count || !std::all_of(wide.begin(), wide.begin()+count, [](wchar_t c) {
        return (c >= 32 && c <= 126) || (c >= 0x00a1 && c != 0x00ad);
    })) return 0;
    BOOL substituted = FALSE;
    const int bytes = WideCharToMultiByte(codePage, WC_NO_BEST_FIT_CHARS, wide.data(), count, label.data(),
                                          static_cast<int>(utf8.size()), nullptr, &substituted);
    if (substituted || bytes != count ||
        MultiByteToWideChar(codePage, 0, label.data(), bytes, roundTrip.data(), count) != count ||
        !std::equal(wide.begin(), wide.begin()+count, roundTrip.begin())) return 0;
    std::array<WORD, maxLabelInput> narrowGlyphs{}, wideGlyphs{};
    Wipe wipeNarrowGlyphs{narrowGlyphs.data(), sizeof(narrowGlyphs)}, wipeWideGlyphs{wideGlyphs.data(), sizeof(wideGlyphs)};
    const auto sameGlyphs = [&](const char *narrow, const wchar_t *unicode) {
        return GetGlyphIndicesA(dc,narrow,count,narrowGlyphs.data(),GGI_MARK_NONEXISTING_GLYPHS)==DWORD(count) &&
               GetGlyphIndicesW(dc,unicode,count,wideGlyphs.data(),GGI_MARK_NONEXISTING_GLYPHS)==DWORD(count) &&
               std::equal(narrowGlyphs.begin(),narrowGlyphs.begin()+count,wideGlyphs.begin()) &&
               std::none_of(wideGlyphs.begin(),wideGlyphs.begin()+count,
                            [](WORD glyph) { return !glyph || glyph==0xffff; });
    };
    if (!sameGlyphs(label.data(),wide.data())) return 0;
#ifdef COMIC_CHAT_NATIVE_LATIN_PAGES
    // The original normal balloon capitalizes its label. Check that exact ANSI
    // operation against the wide form as well; some mapped lowercase scalars
    // have an uppercase form that cannot be represented in Windows-1252.
    std::array<char,maxLabelInput> upper{};
    Wipe wipeUpper{upper.data(),upper.size()};
    memcpy(upper.data(),label.data(),bytes);
    if (CharUpperBuffA(upper.data(),count)!=DWORD(count) || CharUpperBuffW(wide.data(),count)!=DWORD(count) ||
        MultiByteToWideChar(codePage,0,upper.data(),bytes,roundTrip.data(),count)!=count ||
        !std::equal(wide.begin(),wide.begin()+count,roundTrip.begin()) ||
        !sameGlyphs(upper.data(),wide.data())) return 0;
#endif
    label[bytes] = 0;
    return bytes;
}

bool draw(std::string_view text, int lineWidth, int speakerX, std::span<std::uint32_t> destination) {
    if (destination.size() != width * height || text.empty() || text.size() > 192 || lineWidth < 112 ||
        lineWidth > 280 || speakerX < 8 || speakerX > width - 8 || text.find_first_not_of(' ') == text.npos)
        return false;
    try {
        CDC dc;
        if (!dc.CreateCompatibleDC(nullptr))
            return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void *bits = nullptr;
        auto handle = CreateDIBSection(dc.GetSafeHdc(), &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!handle)
            return false;
        CBitmap bitmap;
        if (!bitmap.Attach(handle)) {
            DeleteObject(handle);
            return false;
        }
        SurfaceWipe wipePixels{{bits, destination.size_bytes()}};
        CFont font;
        LOGFONTA lf{};
        lf.lfHeight = -180;
        lf.lfCharSet = ANSI_CHARSET;
        strcpy_s(lf.lfFaceName, "Comic Sans MS");
        if (!font.CreateFontIndirect(&lf))
            return false;
        const int saved = dc.SaveDC();
        if (!saved)
            return false;
        Selection restore{dc, saved};
        if (!dc.SelectObject(&bitmap) || !dc.SetMapMode(MM_ANISOTROPIC))
            return false;
        if (!SetWindowExtEx(dc.GetSafeHdc(), width * twipsPerPixel, -height * twipsPerPixel, nullptr) ||
            !SetViewportExtEx(dc.GetSafeHdc(), width, height, nullptr))
            return false;
        if (!dc.SelectObject(&font))
            return false;
        char actualFont[LF_FACESIZE]{};
        const bool kern =
            GetTextFaceA(dc.GetSafeHdc(), LF_FACESIZE, actualFont) && !strcmp(actualFont, "Comic Sans MS");
        CFontInfo metrics(dc, &font, RGB(0, 0, 0), kern ? -40 : 0, kern ? 30 : 0);
        if (metrics.m_lineHeight <= 0)
            return false;
        std::array<char, 193> terminated{};
        Wipe wipeInput{terminated.data(), terminated.size()};
        const int bytes = encodeLabel(dc.GetSafeHdc(), text, terminated);
        if (!bytes) return false;
        CBWoodringNormal balloon(terminated.data(), nullptr, nullptr, 0, &metrics);
        Wipe wipeLabel{balloon.m_str, static_cast<size_t>(bytes)};
        balloon.m_bbox.Left = 0;
        balloon.m_bbox.Top = 0;
        balloon.m_bbox.Right = static_cast<short>(lineWidth * twipsPerPixel);
        if (!balloon.ComputeInternals(dc, false))
            return false;
        const auto &fit = *balloon.m_fInfo;
        const auto last = fit.m_nLines - 1;
        auto end = fit.m_rgszStarts[last] + fit.m_rgiLengths[last];
        while (*end == ' ')
            ++end;
        if (*end || !balloon.m_spline)
            return false;
        const int cloudWidth = balloon.m_trueBox.Right - balloon.m_trueBox.Left;
        const int cloudHeight = balloon.m_trueBox.Top - balloon.m_trueBox.Bottom;
        if (cloudWidth <= 0 || cloudWidth > (width - 12) * twipsPerPixel || cloudHeight <= 0 ||
            cloudHeight > (height - 45) * twipsPerPixel)
            return false;

        // This single object has a caller-supplied speaker anchor. No room actor is registered.
        balloon.m_bbox.Left =
            static_cast<short>((width * twipsPerPixel - cloudWidth) / 2 - balloon.m_trueBox.Left);
        balloon.m_bbox.Top = static_cast<short>(-6 * twipsPerPixel - balloon.m_trueBox.Top);
        RECT cloud{};
        balloon.GetCloudBBox(&cloud);
        balloon.m_routeRgn.Left = static_cast<short>(cloud.left);
        balloon.m_routeRgn.Right = static_cast<short>(cloud.right);
        CBodySingle speaker(0);
        speaker.m_arrowX = static_cast<short>(speakerX * twipsPerPixel);
        speaker.m_bbox.Top = -(height - 12) * twipsPerPixel;
        balloon.m_speaker = &speaker;
        memset(bits, 0xdb, destination.size_bytes());
        POINT origin{};
        RECT bounds{0, 0, width * twipsPerPixel, -height * twipsPerPixel};
        balloon.Draw(&dc, &origin, &bounds);
        if (!GdiFlush())
            return false;
        const auto *rgb = static_cast<const std::uint32_t *>(bits);
        std::transform(rgb, rgb + destination.size(), destination.begin(),
                       [](std::uint32_t pixel) { return pixel | 0xff000000u; });
        return true;
    } catch (CException *error) {
        error->Delete();
        return false;
    } catch (const std::bad_alloc &) {
        return false;
    }
}
} // namespace classic_private_balloon
