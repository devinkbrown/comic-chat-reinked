#include "../woodring.h"
#include "../../windows/panel_geometry.h"
#include "../../windows/panel_order.h"
#include <array>
#include <cstdint>
#include <cstdio>

namespace {
void append(std::uint64_t& hash, int v) {
    for (int shift=0; shift<32; shift+=8) {
        hash ^= (std::uint32_t(v)>>shift)&255;
        hash *= 1099511628211ULL;
    }
}
bool referenceStyles() {
// Captured by the original MFC thought/whisper/action trajectories, including
// EMR_ELLIPSE records for the thought tails and GDI MoveTo/LineTo for dashes.
static constexpr std::uint64_t dashed[30]={
    0x921473ad244edf2eULL,0x252cfa3241736b96ULL,0x4884aa6e0f9cc284ULL,
    0x7b9d47008bc114c3ULL,0x2d800347fa887c5fULL,0x9a9d4e840811b82cULL,
    0x9a760d139be40c1cULL,0xbbd4b6fad66218eeULL,0x7f35c1a7ce42c708ULL,
    0x220b8da8415851f9ULL,0x64d06fe381fdda97ULL,0x1a7848bed5a49320ULL,
    0xf49d67c570a66ce0ULL,0xe35631c749720609ULL,0xe76fa1a128857821ULL,
    0x5880b033921b21b9ULL,0xc285a5d3d0f78e37ULL,0x23c0312abebc7dcdULL,
    0x362a60542bf14267ULL,0xae46127a982e1586ULL,0xe17b12c5e8dbeffaULL,
    0x15eb20ad9ee08c30ULL,0xd0010ed53f625514ULL,0x539266b970f881c6ULL,
    0xacac9d8a39d7b314ULL,0x2b95031fe02a04acULL,0xbe6a4bae5c90a4c4ULL,
    0x125e700e70795a3eULL,0x2c2494401584efcaULL,0x3f21a4d48522dd40ULL,
};
static constexpr std::uint64_t cloud[30]={
    0xc4e036b39a935b8aULL,0xbb28d9ddf2295674ULL,0x51959618d32582a6ULL,
    0xd99023e58a1c7844ULL,0x5756ed99567d9d4ULL,0xfcac465982b787beULL,
    0xd151f292784934e5ULL,0xbdf145d3ea935461ULL,0x89616ebcfbd6f20bULL,
    0x18f3e192cf3f1e6fULL,0xfbab4046f04eafb5ULL,0x5d10ab39db850035ULL,
    0x26b22d2578a0ae96ULL,0x8fe2914a561cc1baULL,0x34661e7f7c9a336aULL,
    0xe639c904e7c6834dULL,0xcfa8d51c6788c668ULL,0x49199b99ef70d406ULL,
    0x3f55f88abb052af1ULL,0xff63155359b396c2ULL,0x87c73b32c2d232deULL,
    0xfb75ede60d8a07beULL,0xc07f35ad3cf88c68ULL,0x4067ad80d4df6cdeULL,
    0xede69aab21cdeb15ULL,0xbfe80f46080cd7fULL,0x76483f5ba6f99ee6ULL,
    0x1b3fc10663a6c1f5ULL,0x3ca35605da6c6016ULL,0x9c1138b827e6a614ULL,
};
static constexpr std::uint64_t ellipses[30]={
    0x33faec32c3a7e89ULL,0xe41212c991bbe206ULL,0x8639cf2b3e4d18e2ULL,
    0x839d41dcfc7dbe1fULL,0xf69ace2d829ed732ULL,0xacac99abd8c2302ULL,
    0x44ef3fd9370aa25bULL,0x79f9d725877dcc67ULL,0xdd70b33b5e214ad8ULL,
    0xd259e92b4b0a689dULL,0x648ff59afdb92e26ULL,0x38f5d03c4fe9917dULL,
    0x712a7c6510a8c202ULL,0x438af742edb6900eULL,0xfc67b6ad0e8391c4ULL,
    0xcfcc84d0daae9c08ULL,0x5963b7edbf7e7b06ULL,0x50bb78de4471926fULL,
    0x2db7720a1e2ed8a3ULL,0x6567a5dfb192e04dULL,0x1fb9913381393efeULL,
    0xcbf29ce484222325ULL,0xcbf29ce484222325ULL,0xcbf29ce484222325ULL,
    0xcbf29ce484222325ULL,0xcbf29ce484222325ULL,0xcbf29ce484222325ULL,
    0xcbf29ce484222325ULL,0xcbf29ce484222325ULL,0xcbf29ce484222325ULL,
};
static constexpr std::uint64_t box[30]={
    0x6351e98bc1a28d7fULL,0x2fc02eddf57acb08ULL,0x31ef1ebceb5fbb81ULL,
    0x5006a27bb2e4d4daULL,0xaaac6476459958a2ULL,0x8d8a854e8a1b1585ULL,
    0x91685a50739da96eULL,0x87e4e84e26198279ULL,0xe4d56ebee35130e0ULL,
    0xa7fee33669d426a0ULL,0x37a1670232db7071ULL,0x77a68dfa018f0a1eULL,
    0xc69c8d62b5f7c040ULL,0xf3f3793d9f4a8f37ULL,0xb14b4b0399e9dc16ULL,
    0xb99c5a749cf62adeULL,0xf4e778552abe5817ULL,0x76cfd97227110d0ULL,
    0xab2d7d497965742eULL,0x9d063e2e066f97f1ULL,0x5ccb572fc407ad98ULL,
    0x5f9ec6e369e6e7d4ULL,0x2d9ce7a50743beb5ULL,0x225b2a14246926daULL,
    0xd0eda67308d78c48ULL,0xc380f3249b414dd7ULL,0xb31bffd803f374e6ULL,
    0x42940fda67dedf0eULL,0xd9760f673011fe26ULL,0x5d098ed13af6c0e1ULL,
};
    bool correct=true;
    using Mode=classic_wire::Mode;
    for (int n=1;n<=10;++n) for (int side=0;side<3;++side) {
        const int h=220+n*3,base=side*15,k=(n-1)*3+side;
        const woodring::Layout layout{h,base,side*25,-n*h-base,100+side*350,1100+side*450,{200,-150},{350+side*850,-2400}};
        for (auto mode:{Mode::whisper,Mode::think,Mode::action}) {
            std::vector<woodring::Line> lines;
            for(int i=0;i<n;++i){int w=220+(i*931+n*257)%1710;lines.push_back({mode==Mode::action?0:(2000-w)/2,w});}
            std::vector<woodring::DashPoint> dashes;
            const auto points=woodring::path(lines,layout,mode,&dashes);
            std::uint64_t hash=14695981039346656037ULL;
            if (mode==Mode::whisper) {
                for (const auto d:dashes) {append(hash,d.at.x);append(hash,d.at.y);append(hash,d.ink?2:6);}
            } else for(size_t j=0;j<points.size();j+=(mode==Mode::action?3:1)) {append(hash,points[j].x);append(hash,points[j].y);}
            const auto expected=mode==Mode::whisper?dashed[k]:mode==Mode::think?cloud[k]:box[k];
            if(hash!=expected) {std::fprintf(stderr,"Style %d fixture %d mismatch %llu vs %llu\n",int(mode),k,(unsigned long long)hash,(unsigned long long)expected);correct=false;}
            if (mode==Mode::think) {
                hash=14695981039346656037ULL;
                // EMR_ELLIPSE stores normalized, inclusive device bounds in MM_TEXT.
                for(auto b:woodring::thoughtTail(layout)) for(int v:{b.left,b.bottom,b.right-1,b.top-1}) append(hash,v);
                if(hash!=ellipses[k]) {std::fprintf(stderr,"Ellipses fixture %d mismatch\n",k);correct=false;}
            }
        }
    }
    return correct;
}
bool referenceOrdering() {
    // The original DoGreedyOrdering was run with five indexed AVBs and
    // actual CUserInfo addressee arrays, including duplicates and self.
    std::uint64_t hash=14695981039346656037ULL;
    for (int seed=0; seed<100; ++seed) {
        const int count=1+seed%5;
        std::vector<classic_panel::Speaker> speakers;
        for (int i=0; i<count; ++i) {
            classic_panel::Speaker s{i+1,std::uintptr_t(i+1),
                {(seed*7+i)%6,(seed*11+i)%6,(seed+i)%2!=0}};
            if ((seed+i)%3==0) s.addressees.push_back(1+(seed+1+i)%count);
            if ((seed+i)%5==0) s.addressees.push_back(1+(seed+2+i)%count);
            speakers.push_back(s);
        }
        for (int index : classic_panel::orderSpeakers(speakers)) {
            append(hash,speakers[index].avatar);
            append(hash,speakers[index].facingLeft);
        }
    }
    return hash==0x70ba0f0d0be53314ULL;
}
bool referencePlacement() {
    // MFC's unmodified GetCloudEstimate and GetInterveningBBox, queried
    // with four speakers, 20 fixed seeds and deterministic text metrics.
    std::uint64_t hash=14695981039346656037ULL;
    struct Caption { int arrow; classic_panel::Rect cloud; classic_panel::Span route; };
    for (unsigned initial=1; initial<=20; ++initial) {
        unsigned seed=initial;
        std::vector<Caption> prior;
        const classic_panel::Rect free{60,-60,4860,-1800};
        for (int i=0; i<4; ++i) {
            const int length=100+(int(initial)*77+i*333)%1600;
            const int arrow=240+((i+int(initial))%4)*1050;
            auto estimate=classic_panel::estimateCloud(free,length,length*480,arrow,false,
                [&] {
                    int low=free.top;
                    for (auto c : prior) low=std::min(low,c.cloud.bottom);
                    return low;
                }, [&] { return length/2; }, [&] {
                    seed=214013u*seed+2531011u;
                    return double((seed>>16)&32767u)/32767.0;
                });
            auto box=classic_panel::interveningBox(free,estimate,i,
                [&](int j) { return classic_panel::routeAllowance(prior[j].arrow,prior[j].route,arrow); },
                [&](int j) { return prior[j].cloud; });
            for (int v : {estimate.left,estimate.right,box.left,box.top,box.right}) append(hash,v);
            box.bottom=box.top-280;
            const classic_panel::Span used{box.left,box.right};
            for (auto& p : prior) p.route=classic_panel::excludeRoute(p.arrow,p.route,arrow,used);
            prior.push_back({arrow,box,used});
        }
    }
    return hash==0xb939d234de2e2201ULL;
}
}
int main() {
    // Recorded using CTraj::Draw plus GetPath on an unmodified x64 MFC
    // balloon.obj, spline.obj, splinutl.obj, arc.obj and vector2d.obj.
    constexpr std::array<std::uint64_t, 30> expected = {
        0xdaaed031db18f844ULL, 0x0a3e7b20e274f814ULL, 0x4feef32bef18d70bULL,
        0x8fd76d28b3ce4903ULL, 0xf92062f365c4eaafULL, 0xfc86c3002b28dd63ULL,
        0x875b347a0fd62422ULL, 0x9b99f76fa51040c9ULL, 0x713a311176d5bf48ULL,
        0x4f7c2ab3a96a731cULL, 0x653088cdb383a147ULL, 0x50b5bc8d3d557f12ULL,
        0x429276c87743e9dcULL, 0x5b079f31d3cf18dbULL, 0xe46059623369e8d2ULL,
        0x125ada2f1b1adfa8ULL, 0x5466b17b4277e0abULL, 0x4e409ff0ac52088aULL,
        0x44ed876b37d3da46ULL, 0x8271bff20b18f2f1ULL, 0x61b25da662e3c662ULL,
        0x46839ce59b237926ULL, 0x80ad00f9b61a806eULL, 0xe94bbdb461de3ccbULL,
        0x22f734c93d1e8e89ULL, 0x936aa6eb28307806ULL, 0x82fdf7281bbefe80ULL,
        0x79a1e5e6dd441107ULL, 0x7f2ceef8ae15bd8fULL, 0xd158777cde5cdeadULL
    };
    if (!referenceStyles()) return 4;
    if (!referencePlacement()) return 2;
    if (!referenceOrdering()) return 3;
    // Close-up zoom must stay subtle so torsos, arms and gestures stay framed.
    {
        classic_panel::Body solo{180, 320, 320, 60, 90};
        std::array<classic_panel::Body, 1> bodies{solo};
        const auto cam = classic_panel::layoutBodies(bodies, 800, 600, [] { return true; });
        if (cam.zoom > 1.25 + 1e-9) {
            std::fprintf(stderr, "Close-up zoom exceeded cap: %.4f\n", cam.zoom);
            return 5;
        }
    }
    int total = 0;
    for (int n = 1; n <= 10; ++n) {
        for (int side = 0; side < 3; ++side) {
            const int height = 220+n*3, base = side*15;
            const woodring::Layout layout{height, base, side*25, -n*height-base,
                100+side*350, 1100+side*450, {200,-150}, {350+side*850,-2400}};
            std::vector<woodring::Line> lines;
            for (int i = 0; i < n; ++i) {
                const int width = 220+(i*931+n*257)%1710;
                lines.push_back({(2000-width)/2,width});
            }
            const auto points = woodring::path(lines,layout);
            std::uint64_t hash = 14695981039346656037ULL;
            for (auto p : points) for (auto v : {p.x,p.y}) {
                append(hash,v);
            }
            if (hash != expected[(n-1)*3+side]) {
                std::fprintf(stderr, "Woodring difference at %d lines, route %d, %zu points\n",n,side,points.size());
                return 1;
            }
            total += static_cast<int>(points.size());
        }
    }
    std::printf("100 native speaker arrangements, 80 placements and 30 Woodring trajectories, %d matching control points\n",total);
}
