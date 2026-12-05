// Geometry for a first, unzoomed two-speaker panel, used by the pair fixture and the gated pair view.
#pragma once
#if !defined(COMIC_CHAT_NATIVE_PAIR_TEST) && !defined(COMIC_CHAT_NATIVE_PAIR_VIEW)
#error Private two-speaker layout is available only in the pair acceptance builds.
#endif
#include "../panel_geometry.h"
#include "../panel_order.h"
#include <array>
#include <cstdint>
#include <new>
#include <optional>

namespace classic_private_pair {
inline constexpr int width = 320 * 15, height = 276 * 15; // original panel twips

struct Actor {
    std::uint64_t participant; // window-local identity, independent of the installed character
    int poseWidth, poseHeight, headHeight, faceX; // original unflipped AVB pose metrics
    bool addressesOther;
};
struct Slot {
    unsigned input;
    bool facingLeft;
    int left, top, right, bottom, arrowX; // original upward-positive panel coordinates
};
using Slots = std::array<Slot,2>;

inline std::optional<Slots> establish(const std::array<Actor,2>& actors) {
    if (!actors[0].participant || !actors[1].participant || actors[0].participant==actors[1].participant)
        return std::nullopt;
    // Bound every operand before the legacy floating-point scale and integer rounding.
    constexpr int bodyHeight=static_cast<int>(height/1.9);
    for (const auto& a : actors)
        if (a.poseWidth<1 || a.poseWidth>4096 || a.poseHeight<1 || a.poseHeight>4096 ||
            a.headHeight<1 || a.headHeight>a.poseHeight || a.faceX<0 || a.faceX>a.poseWidth ||
            a.poseWidth*bodyHeight>32767*a.poseHeight)
            return std::nullopt;
    try {
        std::array<classic_panel::Speaker,2> speakers{};
        for (unsigned i=0;i<2;++i) {
            // Temporary room-local slots preserve distinct users who picked the same AVB.
            speakers[i].avatar=static_cast<int>(i+1);
            speakers[i].participant=i+1;
            if (actors[i].addressesOther) speakers[i].addressees.push_back(2-i);
        }
        const auto order=classic_panel::orderSpeakers(speakers);
        std::array<classic_panel::Body,2> metrics{};
        for (unsigned i=0;i<2;++i) {
            const auto& actor=actors[order[i]];
            const int face=speakers[order[i]].facingLeft ? actor.poseWidth-actor.faceX : actor.faceX;
            metrics[i]={actor.poseWidth,actor.poseHeight,100,actor.headHeight,face};
        }
        classic_panel::layoutBodies(metrics,width,height,[] { return false; });
        Slots result{};
        for (unsigned i=0;i<2;++i) {
            const auto& m=metrics[i];
            if (m.width<=0 || m.height<=0 || m.x<0 || m.x+m.width>width ||
                m.top>0 || m.top-m.height < -height || m.arrow<m.x || m.arrow>m.x+m.width ||
                (i && m.x<result[0].right)) return std::nullopt;
            result[i]={static_cast<unsigned>(order[i]),speakers[order[i]].facingLeft,
                       m.x,m.top,m.x+m.width,m.top-m.height,m.arrow};
        }
        return result;
    } catch (const std::bad_alloc&) {
        return std::nullopt;
    }
}
}
