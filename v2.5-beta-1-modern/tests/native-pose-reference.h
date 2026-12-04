// Test the registered original MFC character path independently of the private adapter.
#include "avatar.h"
#include <array>
#include <memory>
int GetAvatarUpperBound();

static bool drawRegisteredBolo(int face, int torso,
                               std::array<unsigned, classic_pose::side * classic_pose::side> &pixels) {
    constexpr int side = classic_pose::side;
    char path[MAX_PATH]{};
    auto length = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (!length || length >= MAX_PATH)
        return false;
    auto *slash = strrchr(path, '\\');
    if (!slash)
        return false;
    *slash = 0;
    if (GetAvatarUpperBound() < 0)
        InitializeAvatars();
    auto *avatar = GetAvatar("Bolo");
    if (!avatar) {
        auto stream = std::make_unique<CAvatarFileStream>(CString(path) + "\\ComicArt\\bolo.avb");
        auto art = std::unique_ptr<CAvatarX>(CAvatarX::LoadAvatar(stream.get()));
        if (!art)
            return false;
        art->SetStream(stream.release());
        avatar = art.release()->IndexAvatar();
    }
    auto *a = dynamic_cast<CAvatarComplex *>(avatar);
    if (!a || face < 0 || face >= a->nFaces || torso < 0 || torso >= a->nTorsos)
        return false;
    CBodyDouble body(a->m_avatarID);
    body.m_faceRec = a->fRec + face;
    body.m_torsoRec = a->bRec + torso;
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
    auto handle = CreateDIBSection(dc.GetSafeHdc(), &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!handle)
        return false;
    auto saved = ::SelectObject(dc.GetSafeHdc(), handle);
    dc.FillSolidRect(0, 0, side, side, RGB(255, 255, 255));
    RECT rect{0, 0, side, side};
    RECT drawn = body.DrawBody(&dc, rect, TRUE);
    const bool ok = !IsRectEmpty(&drawn) && GdiFlush();
    if (ok)
        memcpy(pixels.data(), bits, pixels.size() * sizeof(unsigned));
    ::SelectObject(dc.GetSafeHdc(), saved);
    DeleteObject(handle);
    return ok;
}

// An installed record may carry registration metadata without a drawable plane.
static bool skipsEmptyDrawing() {
    char path[MAX_PATH]{};
    unsigned length = GetModuleFileNameA(nullptr,path,MAX_PATH);
    if (!length || length>=MAX_PATH) return false;
    DWORD offsets[3]{};
    BYTE formats[3]{};
    auto empty=[&](CAvatarX& avatar){
        avatar.SetStream(new CAvatarFileStream(path));
        avatar.m_arrPoses.Add(new CPose(offsets,formats,formats));
    };
    CAvatarSimple simple;
    CAvatarComplex complex;
    empty(simple);
    empty(complex);
    CBodySingle one(0);
    CBodyDouble two(0);
    RBODYREC singleRecord{};
    FACEREC face{};
    BODYREC torso{};
    singleRecord.poseID=face.poseID=torso.poseID=1;
    one.m_bodyRec=&singleRecord;
    two.m_faceRec=&face;
    two.m_torsoRec=&torso;
    RECT bounds{0,0,96,96};
    CDC dc;
    if (!dc.CreateCompatibleDC(nullptr)) return false;
    auto simpleBounds=one.DrawFromAvatar(&dc,bounds,TRUE,simple);
    auto complexBounds=two.DrawFromAvatar(&dc,bounds,TRUE,complex);
    return IsRectEmpty(&simpleBounds) && IsRectEmpty(&complexBounds);
}
