// Compiled with the original character drawing implementation in bodycam.cpp.
#include "onyx_native/private_pose.h"
#include <memory>

bool classic_pose::draw(int avatar, int face, int torso, unsigned *pixels, size_t count) {
    if (!pixels || count != side * side || avatar < 0 || avatar >= static_cast<int>(library.size()) ||
        face < 0 || face > 127 || torso < 0 || torso > 127)
        return false;
    char path[MAX_PATH]{};
    const auto len = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (!len || len >= MAX_PATH)
        return false;
    auto *slash = strrchr(path, '\\');
    if (!slash)
        return false;
    *slash = 0;
    CString name;
    name.Format("%s\\%s\\%s.avb", path, avatar < 25 ? "ComicArt" : "ArtPack1", library[avatar].data());
    try {
        auto stream = std::make_unique<CAvatarFileStream>(name);
        auto art = std::unique_ptr<CAvatarX>(CAvatarX::LoadAvatar(stream.get()));
        if (!art || art->m_origID != 0)
            return false;
        art->SetStream(stream.release());
        CDC dc;
        if (!dc.CreateCompatibleDC(nullptr))
            return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = side;
        info.bmiHeader.biHeight = -side;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void *bits = nullptr;
        CBitmap bitmap;
        const auto handle = CreateDIBSection(dc.GetSafeHdc(), &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!handle)
            return false;
        if (!bitmap.Attach(handle)) {
            DeleteObject(handle);
            return false;
        }
        const int saved = dc.SaveDC();
        if (!saved)
            return false;
        struct Restore {
            CDC &dc;
            int saved;
            ~Restore() { dc.RestoreDC(saved); }
        } restore{dc, saved};
        if (!dc.SelectObject(&bitmap))
            return false;
        memset(bits, 0xff, count * sizeof(unsigned));
        RECT bounds{0, 0, side, side}, drawn{};
        if (auto *complex = dynamic_cast<CAvatarComplex *>(art.get())) {
            if (face >= complex->nFaces || torso >= complex->nTorsos || !complex->fRec || !complex->bRec)
                return false;
            CBodyDouble body(0);
            body.m_faceRec = complex->fRec + face;
            body.m_torsoRec = complex->bRec + torso;
            drawn = body.DrawFromAvatar(&dc, bounds, TRUE, *complex);
        } else if (auto *simple = dynamic_cast<CAvatarSimple *>(art.get())) {
            if (torso >= simple->m_nBodies || !simple->bRec)
                return false;
            CBodySingle body(0);
            body.m_bodyRec = simple->bRec + torso;
            drawn = body.DrawFromAvatar(&dc, bounds, TRUE, *simple);
        }
        if (IsRectEmpty(&drawn) || !GdiFlush())
            return false;
        memcpy(pixels, bits, count * sizeof(unsigned));
        return true;
    } catch (CException *ex) {
        ex->Delete();
        return false;
    } catch (const std::bad_alloc &) {
        return false;
    }
}
