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


// Decoder hardening: crafted bitmap files and compressed blocks must be
// rejected before allocation or drawing, and RLE data must stay in bounds.
namespace hostile {
struct Bitmap {
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    std::vector<RGBQUAD> colors;
    std::vector<BYTE> bits;
    std::vector<BYTE> bytes() const {
        std::vector<BYTE> out(sizeof(file) + sizeof(info));
        memcpy(out.data(), &file, sizeof(file));
        memcpy(out.data() + sizeof(file), &info, sizeof(info));
        const auto* table = reinterpret_cast<const BYTE*>(colors.data());
        out.insert(out.end(), table, table + colors.size() * sizeof(RGBQUAD));
        out.insert(out.end(), bits.begin(), bits.end());
        return out;
    }
};
static Bitmap valid(int width, int height, WORD bitCount, DWORD compression, std::vector<BYTE> bits) {
    Bitmap b;
    b.info.biSize = sizeof(BITMAPINFOHEADER);
    b.info.biWidth = width;
    b.info.biHeight = height;
    b.info.biPlanes = 1;
    b.info.biBitCount = bitCount;
    b.info.biCompression = compression;
    if (bitCount <= 8) b.colors.resize(size_t(1) << bitCount);
    for (size_t i = 0; i < b.colors.size(); ++i) b.colors[i] = RGBQUAD{BYTE(i), BYTE(i), BYTE(i), 0};
    b.bits = std::move(bits);
    b.file.bfType = 0x4D42;
    b.file.bfOffBits = DWORD(sizeof(b.file) + sizeof(b.info) + b.colors.size() * sizeof(RGBQUAD));
    b.file.bfSize = DWORD(b.file.bfOffBits + b.bits.size());
    return b;
}
static bool write(const std::string& path, const std::vector<BYTE>& data) {
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") || !f) return false;
    const bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    return fclose(f) == 0 && ok;
}
// Loads through the AVB/BGB bitmap reader, the live entry point for BMP data.
static int loads(const std::string& path, std::vector<BYTE>* pixels = nullptr) {
    CAvatarDIB avatar;
    CAvatarFileStream stream(path.c_str());
    const bool a = stream.Open() && avatar.Load(&stream);
    stream.Close();
    if (a && pixels) {
        const BITMAPINFOHEADER& h = avatar.GetBitmapInfoAddress()->bmiHeader;
        if (h.biCompression != BI_RGB) return -1;
        const size_t size = size_t(DIBStorageWidth(h.biWidth, h.biBitCount)) * size_t(abs(h.biHeight));
        const auto* bits = static_cast<const BYTE*>(avatar.GetBitsAddress());
        pixels->assign(bits, bits + size);
    }
    return a ? 1 : 0;
}
static int check(const char* dir) {
    int failures = 0, cases = 0;
    const std::string base = std::string(dir) + "\\hostile-";
    auto expect = [&](const char* name, const Bitmap& b, int expected, const std::vector<BYTE>* pixels = nullptr) {
        const std::string path = base + name + ".bmp";
        ++cases;
        std::vector<BYTE> decoded;
        const int got = write(path, b.bytes()) ? loads(path, &decoded) : -2;
        const bool pass = got == expected && (!pixels || decoded == *pixels);
        if (!pass) { std::fprintf(stderr, "decoder case %s: got %d, expected %d\n", name, got, expected); ++failures; }
        DeleteFileA(path.c_str());
    };
    // 4x2 8-bit control, rows padded to four bytes.
    const std::vector<BYTE> plain{1, 2, 3, 4, 5, 6, 7, 8};
    expect("control", valid(4, 2, 8, BI_RGB, plain), 1, &plain);
    expect("top-down", valid(4, -2, 8, BI_RGB, plain), 1, &plain);
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.file.bfOffBits = 20; expect("offset-inside-header", b, 0); }
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.file.bfSize = b.file.bfOffBits - 1; expect("size-before-bits", b, 0); }
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.file.bfSize = 0x7fffffff; expect("size-huge", b, 0); }
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.file.bfSize -= 1; expect("bits-short", b, 0); }
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.info.biWidth = 0; expect("width-zero", b, 0); }
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.info.biWidth = -4; expect("width-negative", b, 0); }
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.info.biWidth = 0x40000000; expect("width-huge", b, 0); }
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.info.biHeight = 0; expect("height-zero", b, 0); }
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.info.biWidth = 16384; b.info.biHeight = 16384; expect("decoded-over-limit", b, 0); }
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.info.biPlanes = 2; expect("planes", b, 0); }
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.info.biBitCount = 7; expect("bit-count", b, 0); }
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.info.biCompression = BI_BITFIELDS; expect("bitfields", b, 0); }
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.info.biCompression = BI_RLE4; expect("rle-depth", b, 0); }
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.info.biSize = 20; expect("header-size", b, 0); }
    { auto b = valid(2, 2, 24, BI_RGB, std::vector<BYTE>(16)); b.info.biClrUsed = 0x10000; expect("true-color-palette", b, 0); }
    { auto b = valid(4, 2, 8, BI_RGB, plain); b.info.biClrUsed = 0x7fffffff; expect("palette-count-clamped", b, 1, &plain); }
    // RLE8: a 255-pixel run, an absolute run and a far delta stay inside 4x2.
    const std::vector<BYTE> rleExpected{9, 9, 9, 9, 7, 8, 6, 0xff};
    const std::vector<BYTE> rle{255, 9, 0, 0, 0, 3, 7, 8, 6, 0, 0, 2, 200, 200, 4, 5, 0, 1};
    expect("rle8-bounded", valid(4, 2, 8, BI_RLE8, rle), 1, &rleExpected);
    expect("rle8-truncated-absolute", valid(4, 2, 8, BI_RLE8, {0, 3, 7, 8, 6, 0, 0, 0, 0, 200}), 1);
    { auto b = valid(4, 2, 8, BI_RLE8, rle); b.info.biHeight = -2; expect("rle-top-down", b, 0); }
    // RLE4: runs alternate nibbles and an absolute run pads to a word.
    const std::vector<BYTE> rle4Expected{0x12, 0x10, 0, 0, 0x34, 0x50, 0, 0};
    expect("rle4-bounded", valid(3, 2, 4, BI_RLE4, {3, 0x12, 0, 0, 0, 3, 0x34, 0x50, 0, 1}), 1, &rle4Expected);

    // Compressed AVB blocks are bounded and must be present before allocation.
    auto block = [&](const char* name, DWORD uncompressed, DWORD compressed, size_t present, bool expected) {
        const std::string path = base + name + ".blk";
        std::vector<BYTE> data(8 + present);
        memcpy(data.data(), &uncompressed, 4);
        memcpy(data.data() + 4, &compressed, 4);
        ++cases;
        bool got = false;
        if (write(path, data)) {
            CAvatarFileStream stream(path.c_str());
            void* buffer = nullptr;
            UINT size = 0;
            got = stream.Open() && stream.AllocAndReadCompressedBuffer(&buffer, &size);
            free(buffer);
            stream.Close();
        }
        if (got != expected) { std::fprintf(stderr, "compressed case %s: got %d\n", name, got); ++failures; }
        DeleteFileA(path.c_str());
    };
    block("block-huge-output", 0x7fffffff, 16, 16, false);
    block("block-huge-input", 16, 0x7fffffff, 16, false);
    block("block-missing-input", 16, 4096, 16, false);
    block("block-empty-input", 16, 0, 0, false);
    block("block-not-zlib", 16, 16, 16, false);
    std::printf("Decoder hardening: %d of %d cases passed.\n", cases - failures, cases);
    return failures ? 12 : 0;
}
// Every shipped character and backdrop, and every pose of each, still loads.
static int corpus(int count, char** dirs) {
    int files = 0, poses = 0;
    for (int d = 0; d < count; ++d) {
        WIN32_FIND_DATAA found{};
        const std::string root = dirs[d];
        HANDLE search = FindFirstFileA((root + "\\*.*").c_str(), &found);
        if (search == INVALID_HANDLE_VALUE) return 13;
        do {
            const char* ext = strrchr(found.cFileName, '.');
            if (!ext || (_stricmp(ext, ".avb") && _stricmp(ext, ".bgb"))) continue;
            const std::string path = root + "\\" + found.cFileName;
            CAvatarFileStream stream(path.c_str());
            ++files;
            if (!_stricmp(ext, ".bgb")) {
                std::unique_ptr<CChatBackdrop> backdrop(CChatBackdrop::LoadBackdrop(&stream));
                if (!backdrop || !backdrop->GetDrawing() || backdrop->GetDrawing()->GetWidth() <= 0) {
                    std::fprintf(stderr, "backdrop failed: %s\n", path.c_str()); FindClose(search); return 14;
                }
                continue;
            }
            std::unique_ptr<CAvatarX> avatar(CAvatarX::LoadAvatar(&stream));
            if (!avatar || !avatar->GetPoseCount()) { std::fprintf(stderr, "avatar failed: %s\n", path.c_str()); FindClose(search); return 15; }
            for (int i = 0; i < avatar->GetPoseCount(); ++i, ++poses)
                if (!avatar->m_arrPoses.GetAt(i)->Load(&stream, &avatar->m_palette) || !avatar->m_arrPoses.GetAt(i)->GetDrawing()) {
                    std::fprintf(stderr, "pose %d failed: %s\n", i, path.c_str()); FindClose(search); return 16;
                }
        } while (FindNextFileA(search, &found));
        FindClose(search);
    }
    std::printf("Decoder corpus: %d files and %d poses loaded.\n", files, poses);
    return files ? 0 : 17;
}
} // namespace hostile

int AddMemberPortrait(CImageList& list, CAvatarX* avatar);

// Renders the member-list portrait and counts colored pixels. Optionally saves
// it as a 24-bit BMP for inspection.
static int checkPortrait(const char* path, bool expectColor, const char* output) {
    CAvatarFileStream stream(path);
    std::unique_ptr<CAvatarX> avatar(CAvatarX::LoadAvatar(&stream));
    if (!avatar || !avatar->GetPoseCount()) return 5;
    for (int i = 0; i < avatar->GetPoseCount(); ++i)
        if (!avatar->m_arrPoses.GetAt(i)->Load(&stream, &avatar->m_palette)) return 6;
    CImageList list;
    if (!list.Create(40, 40, ILC_COLOR32, 1, 1)) return 7;
    const int index = AddMemberPortrait(list, avatar.get());
    IMAGEINFO image{};
    if (index < 0 || !list.GetImageInfo(index, &image)) return 8;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = 40;
    info.bmiHeader.biHeight = 40;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    std::vector<unsigned char> pixels(40 * 40 * 4);
    CClientDC screen(nullptr);
    if (GetDIBits(screen.GetSafeHdc(), image.hbmImage, 0, 40, pixels.data(), &info, DIB_RGB_COLORS) != 40) return 9;
    int colored = 0, inked = 0;
    for (size_t i = 0; i < pixels.size(); i += 4) {
        const int b = pixels[i], g = pixels[i + 1], r = pixels[i + 2];
        const int high = max(r, max(g, b)), low = min(r, min(g, b));
        if (high - low > 40) ++colored;
        if (high < 200) ++inked;
    }
    if (output) {
        FILE* file = nullptr;
        if (fopen_s(&file, output, "wb") || !file) return 10;
        BITMAPFILEHEADER header{0x4D42, DWORD(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + pixels.size()), 0, 0,
                                DWORD(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER))};
        fwrite(&header, sizeof(header), 1, file);
        fwrite(&info.bmiHeader, sizeof(info.bmiHeader), 1, file);
        fwrite(pixels.data(), 1, pixels.size(), file);
        fclose(file);
    }
    std::printf("Portrait %s: %d colored, %d inked pixels\n", path, colored, inked);
    if (inked < 40) return 11;
    return (colored >= 40) == expectColor ? 0 : 12;
}

int main(int argc, char** argv) {
    if ((argc == 4 || argc == 5) && !strcmp(argv[1], "--portrait")) {
        if (!AfxWinInit(GetModuleHandle(NULL), NULL, GetCommandLineA(), SW_HIDE)) return 3;
        return checkPortrait(argv[2], !strcmp(argv[3], "color"), argc == 5 ? argv[4] : nullptr);
    }
    if (argc == 3 && !strcmp(argv[1], "--hostile")) {
        if (!AfxWinInit(GetModuleHandle(NULL), NULL, GetCommandLineA(), SW_HIDE)) return 3;
        return hostile::check(argv[2]);
    }
    if (argc >= 3 && !strcmp(argv[1], "--corpus")) {
        if (!AfxWinInit(GetModuleHandle(NULL), NULL, GetCommandLineA(), SW_HIDE)) return 3;
        return hostile::corpus(argc - 2, argv + 2);
    }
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
