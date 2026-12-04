#include "panel_geometry.h"
#include "stdafx.h"
#include "chat.h"
#include "pe.h"
#include "avatar.h"
#include "backdrop.h"
#include "ui.h"
class CSpline;
class CTraj;
#include "balloon.h"
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

// Keep two complete copies resident and revisit every plane. Registered Hugh
// alone exceeds the decoded budget when both copies are enlarged.
static int checkCacheCycle(const char* path) {
    CAvatarFileStream stream(path);
    std::unique_ptr<CAvatarX> avatars[] = {
        std::unique_ptr<CAvatarX>(CAvatarX::LoadAvatar(&stream)),
        std::unique_ptr<CAvatarX>(CAvatarX::LoadAvatar(&stream))
    };
    std::vector<CDIB*> planes;
    for (const auto& avatar : avatars) {
        if (!avatar || !avatar->GetPoseCount()) return 5;
        for (int i = 0; i < avatar->GetPoseCount(); ++i) {
            CPose* pose = avatar->m_arrPoses.GetAt(i);
            if (!pose->Load(&stream, &avatar->m_palette)) return 6;
            for (auto* plane : {pose->GetDrawing(), pose->GetMask(), pose->GetAura()})
                if (plane) planes.push_back(plane);
        }
    }
    CDC dc;
    if (!dc.CreateCompatibleDC(nullptr)) return 7;
    std::vector<unsigned> checksums;
    for (int pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < planes.size(); ++i) {
            auto* plane = planes[i];
            const int w = plane->GetWidth() * 4, h = plane->GetHeight() * 4;
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = w;
            info.bmiHeader.biHeight = -h;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            void* bits = nullptr;
            HBITMAP dib = CreateDIBSection(dc.GetSafeHdc(), &info, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (!dib) return 8;
            HGDIOBJ previous = ::SelectObject(dc.GetSafeHdc(), dib);
            plane->Draw(&dc, 0, 0, w, h, SRCCOPY);
            GdiFlush();
            unsigned hash = 2166136261u;
            auto* pixel = static_cast<const DWORD*>(bits);
            for (int n = 0; n < w * h; ++n) hash = (hash ^ (pixel[n] & 0xffffff)) * 16777619u;
            ::SelectObject(dc.GetSafeHdc(), previous);
            DeleteObject(dib);
            if (pass == 0) checksums.push_back(hash);
            else if (checksums[i] != hash) return 9;
        }
    }
    return planes.empty() ? 10 : 0;
}

// Exercise the same decoder and GDI Draw overload that CBodyDouble calls.
static int checkBackdropCrop(char** argv) {
    CAvatarFileStream stream(argv[2]);
    std::unique_ptr<CChatBackdrop> backdrop(CChatBackdrop::LoadBackdrop(&stream));
    if (!backdrop || !backdrop->GetDrawing()) return 4;
    auto* image = backdrop->GetDrawing();
    const int scale = atoi(argv[3]), left = atoi(argv[4]), top = atoi(argv[5]);
    const int px = atoi(argv[6]), py = atoi(argv[7]);
    constexpr int cropWidth = 8, cropHeight = 7;
    if ((scale != 1 && scale != 2 && scale != 4) || left < 0 || top < 0 ||
        left > image->GetWidth() - cropWidth || top > image->GetHeight() - cropHeight ||
        px < 0 || px >= cropWidth * scale || py < 0 || py >= cropHeight * scale) return 2;
    CDC dc;
    if (!dc.CreateCompatibleDC(nullptr)) return 7;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = cropWidth * scale;
    info.bmiHeader.biHeight = -cropHeight * scale;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(dc.GetSafeHdc(), &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) return 8;
    HGDIOBJ previous = ::SelectObject(dc.GetSafeHdc(), dib);
    image->Draw(&dc, 0, 0, cropWidth * scale, cropHeight * scale, left,
                image->GetHeight() - top - cropHeight, cropWidth, cropHeight, SRCCOPY);
    const COLORREF pixel = dc.GetPixel(px, py);
    ::SelectObject(dc.GetSafeHdc(), previous);
    DeleteObject(dib);
    const unsigned actual = (GetRValue(pixel) << 16) | (GetGValue(pixel) << 8) | GetBValue(pixel);
    const unsigned expected = strtoul(argv[8], nullptr, 16);
    if (actual == expected) return 0;
    fprintf(stderr, "%s %dx backdrop crop (%d,%d) pixel (%d,%d) %06x, expected %06x\n",
            argv[2], scale, left, top, px, py, actual, expected);
    return 9;
}

// Exercise the original cloud estimator and line breaker with an unrelated
// font selected on the shared measurement DC, as after a title panel draws.
static bool checkBalloonAtDpi(CClientDC& dc, int dpi) {
    g_screenDpi = dpi;
    SetChatScreenTwips(dc);
    CFont balloonFont, otherFont;
    if (!balloonFont.CreateFont(-280, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET,
            0, 0, 0, DEFAULT_PITCH, "Comic Sans MS") ||
        !otherFont.CreateFont(-90, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
            0, 0, 0, DEFAULT_PITCH, "Arial")) return false;
    CFont* previous = dc.SelectObject(&balloonFont);
    const int expected = dc.GetTextExtent("HELLO!", 6).cx;
    dc.SelectObject(&otherFont);
    CFontInfo font(&balloonFont, RGB(0, 0, 0), 0, 0);
    CLabel greeting("HELLO!", &font), spaced("A  HELLO!\nI", &font);
    int length, lineHeight;
    const int area = greeting.AreaEstimate(&length, &lineHeight);
    const auto cloud = classic_panel::estimateCloud({0, 0, 4000, -4000}, length, area,
        2000, false, [] { return 0; }, [&] { return greeting.WidestWord(); }, [] { return 0.; });
    // The panel reserves 100 TWIPs for the spline on each side.
    greeting.SetBBox(0, -1000, cloud.right - cloud.left - 200, 0);
    CFormatInfo layout;
    const int lines = greeting.BreakIntoLines(layout);
    const bool passed = expected > 500 && greeting.WidestWord() == expected &&
        spaced.WidestWord() == expected && lines == 1 && layout.m_rgiLengths[0] == 6 &&
        GetCurrentObject(dc.GetSafeHdc(), OBJ_FONT) == otherFont.GetSafeHandle();
    std::printf("%d DPI: HELLO! width %d TWIPs, %d lines\n", dpi, expected, lines);
    dc.SelectObject(previous);
    return passed;
}

int main(int argc, char** argv) {
    if (argc == 2 && !strcmp(argv[1], "--balloon-dpi")) {
        if (!AfxWinInit(GetModuleHandle(NULL), NULL, GetCommandLineA(), SW_HIDE)) return 3;
        CClientDC dc(nullptr);
        cui.m_pvClientDC = &dc;
        bool passed = true;
        for (int dpi : {96, 120, 144, 192, 96})
            if (!checkBalloonAtDpi(dc, dpi)) passed = false;
        cui.m_pvClientDC = nullptr;
        return passed ? 0 : 11;
    }
    if (argc == 9 && !strcmp(argv[1], "--background-crop")) {
        if (!AfxWinInit(GetModuleHandle(NULL), NULL, GetCommandLineA(), SW_HIDE)) return 3;
        return checkBackdropCrop(argv);
    }
    if (argc == 3 && !strcmp(argv[1], "--cache-cycle")) {
        if (!AfxWinInit(GetModuleHandle(NULL), NULL, GetCommandLineA(), SW_HIDE)) return 3;
        return checkCacheCycle(argv[2]);
    }
    if (argc != 2 && argc != 7 && argc != 8) return 2;
    const int slot = argc == 8 ? atoi(argv[7]) : 0;
    if (slot < 0 || slot > 2) return 2;
    if (!AfxWinInit(GetModuleHandle(NULL), NULL, GetCommandLineA(), SW_HIDE)) return 3;
    CAvatarFileStream stream(argv[1]);
    const char* extension = strrchr(argv[1], '.');
    if (extension && !_stricmp(extension, ".bgb")) {
        std::unique_ptr<CChatBackdrop> backdrop(CChatBackdrop::LoadBackdrop(&stream));
        return backdrop && backdrop->GetDrawing() && backdrop->GetDrawing()->GetWidth() > 0 ? 0 : 4;
    }
    std::unique_ptr<CAvatarX> avatar(CAvatarX::LoadAvatar(&stream));
    if (!avatar || !avatar->GetPoseCount()) return 5;
    bool checked = argc == 2;
    for (int i = 0; i < avatar->GetPoseCount(); ++i) {
        CPose* pose = avatar->m_arrPoses.GetAt(i);
        if (!pose->Load(&stream, &avatar->m_palette) || !pose->GetDrawing()) return 6;
        if (argc == 2 || pose->m_dwOffsets[slot] != strtoul(argv[2], NULL, 10)) continue;
        CDIB* drawing = slot == 1 ? pose->GetMask() : slot == 2 ? pose->GetAura() : pose->GetDrawing();
        if (!drawing) return 6;
        const int factor = atoi(argv[3]);
        int width = drawing->GetWidth() * factor;
        int height = drawing->GetHeight() * factor;
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* bits = NULL;
        CDC dc;
        if (!dc.CreateCompatibleDC(NULL)) return 7;
        HBITMAP bitmap = CreateDIBSection(dc.GetSafeHdc(), &info, DIB_RGB_COLORS, &bits, NULL, 0);
        if (!bitmap) return 8;
        HGDIOBJ old = ::SelectObject(dc.GetSafeHdc(), bitmap);
        drawing->Draw(&dc, 0, 0, width, height, SRCCOPY);
        COLORREF color = dc.GetPixel(atoi(argv[4]), atoi(argv[5]));
        ::SelectObject(dc.GetSafeHdc(), old);
        DeleteObject(bitmap);
        unsigned expected = strtoul(argv[6], NULL, 16);
        unsigned actual = GetRValue(color) << 16 | GetGValue(color) << 8 | GetBValue(color);
        if (actual != expected) {
            fprintf(stderr, "%s %dx GDI pixel %06x, expected %06x\n", argv[1], factor, actual, expected);
            return 9;
        }
        checked = true;
    }
    return checked ? 0 : 10;
}
