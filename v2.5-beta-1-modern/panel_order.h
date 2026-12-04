#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <span>
#include <vector>

namespace classic_panel {
struct Neighbors { int right{}, left{}; bool facingLeft{}; };
struct Speaker {
    int avatar{};
    std::uintptr_t participant{};
    Neighbors last;
    std::vector<std::uintptr_t> addressees;
    bool facingLeft{};
};

// Original EvalPair. Both pair directions contribute independently.
inline int pairRating(const Speaker& speaker,const Speaker& other,int displacement) {
    const bool desiredLeft=displacement<0;
    if (speaker.addressees.empty())
        return 4*(speaker.facingLeft!=desiredLeft)+2*(other.facingLeft==desiredLeft);
    int rating=0;
    for (auto target : speaker.addressees) {
        if (target!=other.participant) continue;
        rating+=speaker.facingLeft==desiredLeft ? 4*(std::abs(displacement)-1) : 40;
        if (other.facingLeft==desiredLeft) rating+=4;
    }
    return rating;
}

// ComputeDisplacementPenalty, EvalPlacement and DoGreedyOrdering from panel.cpp.
// The first minimum wins. A facing tie retains the actor's previous direction.
inline std::vector<int> orderSpeakers(std::span<Speaker> speakers) {
    std::vector<int> order;
    for (int next=0; next<static_cast<int>(speakers.size()); ++next) {
        int bestScore=(std::numeric_limits<int>::max)(), bestPosition=0;
        bool bestDirection=speakers[next].last.facingLeft;
        for (int pos=0; pos<=next; ++pos) {
            order.insert(order.begin()+pos,next);
            int penalty=0;
            for (int i=0; i<=next; ++i) {
                const auto& last=speakers[order[i]].last;
                if (i>0 && last.right!=speakers[order[i-1]].avatar) ++penalty;
                if (i<next && last.left!=speakers[order[i+1]].avatar) ++penalty;
            }
            auto score=[&](bool facingLeft) {
                speakers[next].facingLeft=facingLeft;
                int result=penalty;
                for (int i=0; i<next; ++i) for (int j=i+1; j<=next; ++j) {
                    const auto& a=speakers[order[i]];
                    const auto& b=speakers[order[j]];
                    result+=pairRating(a,b,j-i)+pairRating(b,a,i-j);
                }
                return result;
            };
            const int right=score(false), left=score(true);
            const int rating=(std::min)(right,left);
            if (rating<bestScore) {
                bestScore=rating;
                bestPosition=pos;
                bestDirection=left==right ? speakers[next].last.facingLeft : left<right;
            }
            order.erase(order.begin()+pos);
        }
        speakers[next].facingLeft=bestDirection;
        order.insert(order.begin()+bestPosition,next);
    }
    return order;
}
}
