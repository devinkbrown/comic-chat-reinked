// Included only by the gated native balloon reference translation unit.
#include "../onyx_native/private_pair.h"
#include <tuple>

// Independent two-body specialization of the archived 2.5 LayoutAvatars,
// with its original short widths, float reduction, double arrow ratio and
// integer margins. The first establishing shot has no previous neighbors.
static bool matchesArchivedPair(const std::array<classic_private_pair::Actor,2>& actors) {
    const auto actual=classic_private_pair::establish(actors);
    if (!actual) return false;
    short widths[2],heights[2]{2178,2178};
    for (int i=0;i<2;++i) {
        const float scale=2178.0f/actors[i].poseHeight;
        widths[i]=static_cast<short>(scale*actors[i].poseWidth+0.5);
    }
    const int total=widths[0]+widths[1];
    if (total>4800) {
        const float scale=4800.0f/total;
        for (int i=0;i<2;++i) {
            widths[i]=static_cast<short>(widths[i]*scale+0.5);
            heights[i]=static_cast<short>(heights[i]*scale+0.5);
        }
    }
    const int margin=(4800-widths[0]-widths[1])/3;
    int x=margin;
    for (unsigned i=0;i<2;++i) {
        const auto& a=actors[i];
        const auto& p=(*actual)[i];
        const int face=i ? a.poseWidth-a.faceX : a.faceX;
        const int arrow=x+static_cast<int>((double(face)/a.poseWidth)*widths[i]+0.5);
        if (p.input!=i || p.facingLeft!=(i!=0) || p.left!=x || p.top!=-4140+heights[i] ||
            p.right!=x+widths[i] || p.bottom!=-4140 || p.arrowX!=arrow) return false;
        x+=widths[i]+margin;
    }
    return true;
}

bool checkPrivatePair(CWnd& owner) {
    using namespace classic_private_pair;
    std::array<Actor,2> actors{{{1,100,100,50,20,false},{2,100,100,50,20,false}}};
    auto expected=[&](int x1,int x2,int w,int h,int a1,int a2) {
        const auto slots=establish(actors);
        if (!slots) return false;
        for (unsigned i=0;i<2;++i) {
            const auto& p=(*slots)[i];
            const int x=i ? x2 : x1;
            if (p.input!=i || p.facingLeft!=(i==1) || p.left!=x || p.right!=x+w ||
                p.bottom!=-classic_private_pair::height || p.top!=-classic_private_pair::height+h ||
                p.arrowX!=(i ? a2 : a1)) return false;
        }
        return true;
    };
    // Hand-computed original 4800 x 4140 twip establishing shots: separate
    // square poses, then two wide poses which must scale to the entire width.
    for (unsigned mask=0;mask<4;++mask) {
        actors[0].addressesOther=(mask&1)!=0;
        actors[1].addressesOther=(mask&2)!=0;
        if (!expected(148,2474,2178,2178,584,4216)) return false;
    }
    actors[0].poseWidth=actors[1].poseWidth=200;
    if (!expected(0,2400,2400,1200,240,4560)) return false;
    const auto second=actors[1];
    for (auto invalid : {Actor{1,200,100,50,20,true},Actor{0,200,100,50,20,true},
                         Actor{2,4097,100,50,20,true},Actor{2,200,0,50,20,true},
                         Actor{2,200,100,101,20,true},Actor{2,200,100,50,201,true},
                         Actor{2,200,100,50,-1,true},Actor{2,1,4097,2,0,true},
                         Actor{2,4096,1,1,0,true}}) {
        actors[1]=invalid;
        if (establish(actors)) return false;
    }
    actors[1]=second;
    for (int w : {35,69,130,207}) for (int h : {70,121,169,231})
        for (int other : {45,79,165,220}) for (int mask=0;mask<4;++mask) {
            const std::array<Actor,2> sample{{{0x100000001ULL,w,h,h/2,w/3,(mask&1)!=0},
                                              {1,other,126,63,other/4,(mask&2)!=0}}};
            if (!matchesArchivedPair(sample)) return false;
        }
    // This reference alone reads the public avatar registry. The preceding live
    // pose comparison installed Bolo. The adapter receives numeric metrics only.
    auto* art=dynamic_cast<CAvatarComplex*>(GetAvatar("Bolo"));
    if (!art || !art->fRec || !art->bRec || art->nFaces<2 || art->nTorsos<2) return false;
    const auto last=std::tuple{art->m_lastLeft,art->m_lastRight,art->m_lastDir};
    const auto clipboard=GetClipboardSequenceNumber();
    const auto handles=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    for (unsigned i=0;i<2;++i) {
        CBodyDouble body(art->m_avatarID);
        body.m_faceRec=art->fRec+i;
        body.m_torsoRec=art->bRec+i;
        body.m_flip=FALSE;
        short w,h,n,head,face;
        body.GetDimInfo(w,h,n,head,face);
        if (n!=100) return false;
        actors[i]={i+1,w,h,head,face,true};
        body.m_flip=TRUE;
        short flipped;
        body.GetDimInfo(w,h,n,head,flipped);
        if (flipped!=w-face) return false;
    }
    const auto slots=establish(actors);
    if (!slots || !matchesArchivedPair(actors) || (*slots)[0].input==(*slots)[1].input ||
        (*slots)[0].arrowX>=(*slots)[1].arrowX)
        return false;
    Pixels control(classic_private_balloon::width*classic_private_balloon::height),pixels(control),previous;
    for (const auto& slot : *slots) {
        const int anchor=MulDiv(slot.arrowX,1,15);
        if (!classic_private_balloon::draw("HI",144,anchor,pixels) ||
            !reference(owner,"HI",144,anchor,control)) return false;
        for (size_t i=0;i<pixels.size();++i)
            if ((pixels[i]^control[i])&0xffffffu) return false;
        if (pixels==previous) return false;
        previous=pixels;
    }
    return last==std::tuple{art->m_lastLeft,art->m_lastRight,art->m_lastDir} &&
           GetClipboardSequenceNumber()==clipboard && GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)<=handles;
}
