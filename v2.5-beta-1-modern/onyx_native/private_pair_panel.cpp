// SPDX-License-Identifier: AGPL-3.0-or-later
// Original two-speaker rendering for the separately gated private pair view.
// Adapted from the authenticated pair fixture (tests/native-bound-pair.h), which
// checked this layout and routing against the archived renderer pixel for pixel.
#include "stdafx.h"
#include "chat.h"
#include "bbox.h"
#include "pe.h"
#include "dib.h"
#include "avbfile.h"
#include "avatar.h"
class CSpline;
class CTraj;
#include "balloon.h"
#include "private_pair_panel.h"
#include "private_pose.h"
#include "private_pair.h"
#include <algorithm>
#include <array>
#include <memory>
#include <new>

BOOL GetInterveningBBox(CBalloon *[], int, RECT &, RECT &);
void AdjustRouteRgns(CBalloon *[], int);

namespace classic_private_pair_panel {
namespace {
constexpr int twipsPerPixel = 15;
static_assert(width * twipsPerPixel == classic_private_pair::width &&
              height * twipsPerPixel == classic_private_pair::height);

struct Character {
    std::unique_ptr<CAvatarX> art;
    CAvatarComplex *complex = nullptr;
};

// Loads one installed public AVB by catalog index, as the single-speaker view does.
bool load(int avatar, Character &out) {
    if (avatar < 0 || avatar >= static_cast<int>(classic_pose::library.size()))
        return false;
    char path[MAX_PATH]{};
    const auto length = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (!length || length >= MAX_PATH)
        return false;
    auto *slash = strrchr(path, '\\');
    if (!slash)
        return false;
    *slash = 0;
    CString name;
    name.Format("%s\\%s\\%s.avb", path, avatar < 25 ? "ComicArt" : "ArtPack1",
                classic_pose::library[avatar].data());
    auto stream = std::make_unique<CAvatarFileStream>(name);
    out.art.reset(CAvatarX::LoadAvatar(stream.get()));
    if (!out.art || out.art->m_origID != 0)
        return false;
    out.art->SetStream(stream.release());
    out.complex = dynamic_cast<CAvatarComplex *>(out.art.get());
    return out.complex && out.complex->fRec && out.complex->bRec;
}

// CBodyDouble::GetDimInfo, reading the explicitly loaded AVB instead of the
// room's actor registry.
bool dimensions(const CBodyDouble &body, CAvatarComplex &art, classic_private_pair::Actor &actor) {
    CPose *head = nullptr, *torso = nullptr;
    if (!art.GetPosesFromIDs(body.m_faceRec->poseID, body.m_torsoRec->poseID, &head, &torso) || !head ||
        !torso || !head->GetDrawing() || !torso->GetDrawing())
        return false;
    const int headWidth = head->GetDrawing()->GetWidth(), headHeight = head->GetDrawing()->GetHeight();
    const int torsoWidth = torso->GetDrawing()->GetWidth(), torsoHeight = torso->GetDrawing()->GetHeight();
    const int xOffset = body.m_torsoRec->xCX + body.m_faceRec->delta_xCX - body.m_faceRec->xCX;
    const int yOffset = body.m_torsoRec->yCX + body.m_faceRec->delta_yCX - body.m_faceRec->yCX;
    const int left = (std::min)(0, xOffset), right = (std::max)(torsoWidth, xOffset + headWidth);
    const int top = (std::min)(0, yOffset), headBottom = yOffset + headHeight;
    const int bottom = (std::max)(torsoHeight, headBottom);
    actor.poseWidth = right - left;
    actor.poseHeight = bottom - top;
    actor.headHeight = headBottom - top;
    actor.faceX = body.m_faceRec->faceX + xOffset - left;
    return true;
}

bool printable(std::string_view text) {
    return !text.empty() && text.size() <= 64 && text.find_first_not_of(' ') != text.npos &&
           std::all_of(text.begin(), text.end(), [](char c) { return c >= 32 && c <= 126; });
}
} // namespace

bool draw(const Speech &firstSpeech, const Speech &secondSpeech, std::span<std::uint32_t> destination) {
    using namespace classic_private_pair;
    if (destination.size() != size_t(width) * height)
        return false;
    std::fill(destination.begin(), destination.end(), 0u);
    const Speech *input[]{&firstSpeech, &secondSpeech};
    for (const auto *s : input)
        if (!printable(s->text) || s->face < 0 || s->face > 127 || s->torso < 0 || s->torso > 127)
            return false;
    try {
        std::array<Character, 2> characters;
        std::array<std::unique_ptr<CBodyDouble>, 2> participants;
        std::array<Actor, 2> actors{};
        for (int i = 0; i < 2; ++i) {
            auto &c = characters[i];
            if (!load(input[i]->avatar, c) || input[i]->face >= c.complex->nFaces ||
                input[i]->torso >= c.complex->nTorsos)
                return false;
            participants[i] = std::make_unique<CBodyDouble>(0);
            auto &body = *participants[i];
            body.m_faceRec = c.complex->fRec + input[i]->face;
            body.m_torsoRec = c.complex->bRec + input[i]->torso;
            body.m_flip = FALSE;
            actors[i].participant = unsigned(i + 1);
            if (!dimensions(body, *c.complex, actors[i]))
                return false;
        }
        const auto slots = establish(actors);
        if (!slots)
            return false;

        CDC dc;
        if (!dc.CreateCompatibleDC(nullptr))
            return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void *bits = nullptr;
        auto handle = CreateDIBSection(dc.GetSafeHdc(), &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!handle)
            return false;
        CBitmap bitmap;
        if (!bitmap.Attach(handle)) {
            DeleteObject(handle);
            return false;
        }
        struct WipeSurface {
            void *bits;
            ~WipeSurface() {
                GdiFlush();
                SecureZeroMemory(bits, size_t(width) * height * 4);
            }
        } wipeSurface{bits};
        // Declared before the DC state guard so RestoreDC deselects the font before it is deleted.
        LOGFONTA lf{};
        lf.lfHeight = -180;
        lf.lfCharSet = ANSI_CHARSET;
        strcpy_s(lf.lfFaceName, "Comic Sans MS");
        CFont font;
        const int saved = dc.SaveDC();
        if (!saved)
            return false;
        struct Restore {
            CDC &dc;
            int saved;
            ~Restore() { dc.RestoreDC(saved); }
        } restore{dc, saved};
        if (!dc.SelectObject(&bitmap) || !dc.SetMapMode(MM_ANISOTROPIC) ||
            !SetWindowExtEx(dc.GetSafeHdc(), width * twipsPerPixel, -height * twipsPerPixel, nullptr) ||
            !SetViewportExtEx(dc.GetSafeHdc(), width, height, nullptr))
            return false;
        if (!font.CreateFontIndirect(&lf) || !dc.SelectObject(&font))
            return false;
        char face[LF_FACESIZE]{};
        const bool kern = GetTextFaceA(dc.GetSafeHdc(), LF_FACESIZE, face) && !strcmp(face, "Comic Sans MS");
        CFontInfo metrics(dc, &font, RGB(0, 0, 0), kern ? -40 : 0, kern ? 30 : 0);
        if (metrics.m_lineHeight <= 0)
            return false;

        std::array<std::array<char, 65>, 2> text{};
        struct WipeText {
            std::array<std::array<char, 65>, 2> &text;
            ~WipeText() { SecureZeroMemory(text.data(), sizeof(text)); }
        } wipeText{text};
        for (int i = 0; i < 2; ++i)
            memcpy(text[i].data(), input[i]->text.data(), input[i]->text.size());
        CBWoodringNormal first(text[0].data(), nullptr, nullptr, 0, &metrics);
        CBWoodringNormal second(text[1].data(), nullptr, nullptr, 0, &metrics);
        struct WipeBalloon {
            CBalloon &b;
            ~WipeBalloon() {
                if (b.m_str)
                    SecureZeroMemory(b.m_str, strlen(b.m_str));
            }
        } wipeFirst{first}, wipeSecond{second};
        CBWoodringNormal *speeches[]{&first, &second};

        std::array<CBodyDouble *, 2> bodies{};
        std::array<CAvatarComplex *, 2> arts{};
        CBalloon *balloons[2]{};
        RECT available{0, -90, classic_private_pair::width, -classic_private_pair::height / 2};
        RECT clouds[2]{};
        for (int i = 0; i < 2; ++i) {
            const auto &slot = (*slots)[i];
            bodies[i] = participants[slot.input].get();
            arts[i] = characters[slot.input].complex;
            balloons[i] = speeches[slot.input];
            auto &b = *speeches[slot.input];
            bodies[i]->m_flip = slot.facingLeft;
            bodies[i]->SetBBox(slot.left, slot.bottom, slot.right, slot.top);
            bodies[i]->m_arrowX = static_cast<short>(slot.arrowX);
            b.m_speaker = bodies[i];
            b.m_bbox = {};
            b.m_bbox.Right = 2000;
            if (!b.ComputeInternals(dc, false) || !b.m_fInfo || !b.m_spline)
                return false;
            const auto &fit = *b.m_fInfo;
            if (fit.m_nLines < 1 || fit.m_nLines > 3)
                return false;
            const auto *end = fit.m_rgszStarts[fit.m_nLines - 1] + fit.m_rgiLengths[fit.m_nLines - 1];
            if (*end)
                return false;
            const int w = b.m_trueBox.Right - b.m_trueBox.Left;
            if (w < 1 || w > 2000)
                return false;
            const int x = std::clamp(slot.arrowX - w / 2, 0, classic_private_pair::width - w);
            RECT dock{x, 0, x + w, 0};
            if (!GetInterveningBBox(balloons, i, available, dock) || dock.right - dock.left < w)
                return false;
            b.m_bbox.Left = static_cast<short>(dock.left - b.m_trueBox.Left);
            b.m_bbox.Top = static_cast<short>(dock.top - b.m_trueBox.Top);
            b.GetCloudBBox(&clouds[i]);
            b.GetCloudBBox(&b.m_routeRgn);
            if (clouds[i].left < 0 || clouds[i].right > available.right || clouds[i].top > available.top ||
                clouds[i].bottom < available.bottom + 100 || clouds[i].left >= clouds[i].right ||
                clouds[i].bottom >= clouds[i].top)
                return false;
            AdjustRouteRgns(balloons, i);
        }
        // Keep the establishing shot uncrowded: both clouds and each speaker's
        // tail corridor must be horizontally disjoint.
        if (clouds[0].right >= clouds[1].left)
            return false;
        for (int i = 0; i < 2; ++i) {
            const auto &r = balloons[i]->m_routeRgn;
            if (r.Left >= r.Right || r.Left < clouds[i].left || r.Right > clouds[i].right)
                return false;
        }
        const int leftEdge = (std::max)(int(balloons[0]->m_routeRgn.Right), int(bodies[0]->m_arrowX));
        const int rightEdge = (std::min)(int(balloons[1]->m_routeRgn.Left), int(bodies[1]->m_arrowX));
        if (leftEdge >= rightEdge)
            return false;

        // The original panel draws bodies below its speech elements.
        memset(bits, 0xff, size_t(width) * height * 4);
        POINT origin{};
        RECT page{0, 0, classic_private_pair::width, -classic_private_pair::height};
        for (int i = 0; i < 2; ++i) {
            const auto &slot = (*slots)[i];
            RECT bounds{slot.left, slot.top, slot.right, slot.bottom};
            const RECT drawn = bodies[i]->DrawFromAvatar(&dc, bounds, TRUE, *arts[i]);
            // Twips rectangles run downward to negative y; only a zero extent means nothing drew.
            if (drawn.left == drawn.right || drawn.top == drawn.bottom)
                return false;
        }
        for (auto *balloon : balloons)
            balloon->Draw(&dc, &origin, &page);
        if (!GdiFlush())
            return false;
        const auto *pixels = static_cast<const std::uint32_t *>(bits);
        for (size_t i = 0; i < destination.size(); ++i)
            destination[i] = pixels[i] | 0xff000000u;
        return true;
    } catch (CException *ex) {
        ex->Delete();
    } catch (const std::bad_alloc &) {
    }
    std::fill(destination.begin(), destination.end(), 0u);
    return false;
}
} // namespace classic_private_pair_panel
