// Only linked by -TestNativePairBinding. Fit two short ASCII speeches on a
// private memory DC using the original panel's joint routing calls.
#include "pair-snapshot.h"
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW_ACCEPTANCE
#include "../onyx_native/private_pair_panel.h"
#include <span>
#endif
#include <functional>
#include <memory>
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW_ACCEPTANCE
// GDI objects the first product draw left behind, once a repeat draw proved it holds no more.
long pairViewRetainedHandles=0;
#endif
BOOL GetInterveningBBox(CBalloon*[],int,RECT&,RECT&);
void AdjustRouteRgns(CBalloon*[],int);

bool routeBoundPair(const PairSnapshot& snapshot,const std::function<bool()>& current,
                    const std::function<bool()>& publicProjection) {
    using namespace classic_private_pair;
    if (!current()) return false;
    auto* art=dynamic_cast<CAvatarComplex*>(GetAvatar("Bolo"));
    if (!art || art->m_origID || !art->fRec || !art->bRec) return false;
    CBodyDouble firstBody(art->m_avatarID),secondBody(art->m_avatarID);
    CBodyDouble* participants[]{&firstBody,&secondBody};
    std::array<Actor,2> actors{};
    for (int i=0;i<2;++i) {
        const auto& s=snapshot.speech[i];
        if (s.avatar!=2 || s.face<0 || s.face>=art->nFaces || s.torso<0 || s.torso>=art->nTorsos ||
            !s.text[0] || s.text.back()!=0) return false;
        for (const char c : std::string_view(s.text.data())) if (c<32 || c>126) return false;
        auto& body=*participants[i];
        body.m_faceRec=art->fRec+s.face; body.m_torsoRec=art->bRec+s.torso; body.m_flip=FALSE;
        CPose *facePose=nullptr,*bodyPose=nullptr;
        if (!art->GetPosesFromIDs(body.m_faceRec->poseID,body.m_torsoRec->poseID,&facePose,&bodyPose) ||
            !facePose || !bodyPose || !facePose->GetDrawing() || !bodyPose->GetDrawing()) return false;
        short w,h,n,head,face;
        body.GetDimInfo(w,h,n,head,face);
        if (n!=100) return false;
        actors[i]={static_cast<unsigned>(i+1),w,h,head,face,false};
    }
    const auto slots=establish(actors);
    if (!slots || !matchesArchivedPair(actors)) return false;
    CDC dc;
    if (!dc.CreateCompatibleDC(nullptr)) return false;
    map(dc);
    LOGFONTA lf{};
    lf.lfHeight=-180; lf.lfCharSet=ANSI_CHARSET; strcpy_s(lf.lfFaceName,"Comic Sans MS");
    CFont font;
    if (!font.CreateFontIndirect(&lf)) return false;
    const int saved=dc.SaveDC();
    if (!saved) return false;
    struct Restore { CDC& dc; int saved; ~Restore(){dc.RestoreDC(saved);} } restore{dc,saved};
    if (!dc.SelectObject(&font)) return false;
    char face[LF_FACESIZE]{};
    const bool kern=GetTextFaceA(dc.GetSafeHdc(),LF_FACESIZE,face) && !strcmp(face,"Comic Sans MS");
    CFontInfo metrics(dc,&font,RGB(0,0,0),kern?-40:0,kern?30:0);
    if (metrics.m_lineHeight<=0) return false;
    CBWoodringNormal first(snapshot.speech[0].text.data(),nullptr,nullptr,0,&metrics);
    struct Wipe { CBalloon& b; ~Wipe(){if(b.m_str) SecureZeroMemory(b.m_str,strlen(b.m_str));} } wipeFirst{first};
    CBWoodringNormal second(snapshot.speech[1].text.data(),nullptr,nullptr,0,&metrics);
    Wipe wipeSecond{second};
    CBWoodringNormal* speeches[]{&first,&second};
    std::array<CBodyDouble*,2> bodies{};
    CBalloon* balloons[2]{};
    RECT available{0,-90,classic_private_pair::width,-classic_private_pair::height/2};
    RECT clouds[2]{};
    for (int i=0;i<2;++i) {
        const auto& slot=(*slots)[i];
        bodies[i]=participants[slot.input];
        balloons[i]=speeches[slot.input];
        auto& b=*speeches[slot.input];
        bodies[i]->m_flip=slot.facingLeft;
        bodies[i]->SetBBox(slot.left,slot.bottom,slot.right,slot.top);
        bodies[i]->m_arrowX=static_cast<short>(slot.arrowX);
        b.m_speaker=bodies[i];
        b.m_bbox={};
        b.m_bbox.Right=2000;
        if (!b.ComputeInternals(dc,false) || !b.m_fInfo || !b.m_spline) return false;
        const auto& fit=*b.m_fInfo;
        if (fit.m_nLines<1 || fit.m_nLines>3) return false;
        const auto* end=fit.m_rgszStarts[fit.m_nLines-1]+fit.m_rgiLengths[fit.m_nLines-1];
        if (*end) return false;
        const int w=b.m_trueBox.Right-b.m_trueBox.Left;
        if (w<1 || w>2000) return false;
        const int x=std::clamp(slot.arrowX-w/2,0,classic_private_pair::width-w);
        RECT dock{x,0,x+w,0};
        if (!GetInterveningBBox(balloons,i,available,dock) || dock.right-dock.left<w) return false;
        b.m_bbox.Left=static_cast<short>(dock.left-b.m_trueBox.Left);
        b.m_bbox.Top=static_cast<short>(dock.top-b.m_trueBox.Top);
        b.GetCloudBBox(&clouds[i]);
        b.GetCloudBBox(&b.m_routeRgn);
        if (clouds[i].left<0 || clouds[i].right>available.right || clouds[i].top>available.top ||
            clouds[i].bottom<available.bottom+100 || clouds[i].left>=clouds[i].right ||
            clouds[i].bottom>=clouds[i].top) return false;
        AdjustRouteRgns(balloons,i);
    }
    // A stricter establishing-shot limit: both entire clouds and each
    // speaker's root-to-mouth corridor must be horizontally disjoint.
    if (clouds[0].right>=clouds[1].left) return false;
    for (int i=0;i<2;++i) {
        const auto& r=balloons[i]->m_routeRgn;
        if (r.Left>=r.Right || r.Left<clouds[i].left || r.Right>clouds[i].right) return false;
    }
    const int leftEdge=(std::max)(int(balloons[0]->m_routeRgn.Right),int(bodies[0]->m_arrowX));
    const int rightEdge=(std::min)(int(balloons[1]->m_routeRgn.Left),int(bodies[1]->m_arrowX));
    if (leftEdge>=rightEdge) return false;
    constexpr int pixelWidth=320,pixelHeight=276;
    BITMAPINFO info{};
    info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=pixelWidth; info.bmiHeader.biHeight=-pixelHeight;
    info.bmiHeader.biPlanes=1; info.bmiHeader.biBitCount=32; info.bmiHeader.biCompression=BI_RGB;
    void* bits=nullptr;
    CBitmap bitmap;
    auto handle=CreateDIBSection(dc.GetSafeHdc(),&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if (!handle) return false;
    if (!bitmap.Attach(handle)) {DeleteObject(handle);return false;}
    auto* old=dc.SelectObject(&bitmap);
    if (!old) return false;
    struct ClearSurface {
        CDC& dc; CBitmap* old; void* bits;
        ~ClearSurface(){GdiFlush();SecureZeroMemory(bits,pixelWidth*pixelHeight*4);dc.SelectObject(old);}
    } clearSurface{dc,old,bits};
    memset(bits,0xff,pixelWidth*pixelHeight*4);
    POINT origin{};
    RECT page{0,0,classic_private_pair::width,-classic_private_pair::height};
    const int divider=(leftEdge+rightEdge)/30;
    std::uint64_t baseline=0;
    if (!current()) return false;
    for (int i=0;i<2;++i) {
        balloons[i]->Draw(&dc,&origin,&page);
        if (!GdiFlush()) return false;
        const int tipX=(*slots)[i].arrowX/15, tipY=(-(*slots)[i].top-200)/15;
        bool inkAtTip=false;
        std::uint64_t leftInk=0;
        const auto* pixels=static_cast<const std::uint32_t*>(bits);
        for (int y=0;y<pixelHeight;++y) for (int x=0;x<pixelWidth;++x) {
            const auto rgb=pixels[y*pixelWidth+x]&0xffffffu;
            if (rgb==0xffffffu) continue;
            if (i==0 && x>=divider) return false;
            if (x<divider) leftInk=leftInk*1099511628211ULL+(y*pixelWidth+x)*0x1000000ULL+rgb;
            if (abs(x-tipX)<=5 && abs(y-tipY)<=5) inkAtTip=true;
        }
        if (!inkAtTip || !leftInk || (i && leftInk!=baseline)) return false;
        baseline=leftInk;
    }
    // The original panel draws bodies below its speech elements. Use detached
    // CBodyDouble objects; all pixels stay within this private memory DC.
    if (!current()) return false;
    memset(bits,0xff,pixelWidth*pixelHeight*4);
    for (auto* body : bodies) body->Draw(&dc,&origin,&page);
    for (auto* balloon : balloons) balloon->Draw(&dc,&origin,&page);
    if (!GdiFlush()) return false;

    using Frame=std::array<std::uint32_t,pixelWidth*pixelHeight>;
    std::unique_ptr<Frame> joint(new(std::nothrow) Frame);
    if (!joint) return false;
    struct WipeFrame {
        Frame& frame;
        ~WipeFrame(){ SecureZeroMemory(frame.data(),sizeof(frame)); }
    } wipeFrame{*joint};
    memcpy(joint->data(),bits,sizeof(Frame));
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW_ACCEPTANCE
    {
        // The product pair view must reproduce this verified joint frame exactly.
        std::unique_ptr<Frame> product(new(std::nothrow) Frame);
        if (!product) return false;
        struct WipeProduct { Frame& frame; ~WipeProduct(){ SecureZeroMemory(frame.data(),sizeof(frame)); } } wipeProduct{*product};
        using classic_private_pair_panel::Speech;
        const auto& a=snapshot.speech[0]; const auto& b=snapshot.speech[1];
        const auto first=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
        if (!classic_private_pair_panel::draw(Speech{2,a.face,a.torso,a.text.data()},Speech{2,b.face,b.torso,b.text.data()},
                                              std::span<std::uint32_t>(product->data(),product->size())))
            return false;
        for (size_t i=0;i<product->size();++i)
            if ((((*product)[i])^((*joint)[i]))&0xffffffu) return false;
        // A repeated draw must not hold any further GDI object.
        const auto settled=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
        if (!classic_private_pair_panel::draw(Speech{2,a.face,a.torso,a.text.data()},Speech{2,b.face,b.torso,b.text.data()},
                                              std::span<std::uint32_t>(product->data(),product->size())) ||
            GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)!=settled)
            return false;
        pairViewRetainedHandles=long(settled)-long(first);
    }
#endif

    // Reconstruct each side with a fresh original body and explicit DrawBody
    // bounds. The independent archived-layout comparator above checks the slot
    // geometry, orientation and arrow against this particular pair's metrics.
    for (int i=0;i<2;++i) {
        const auto& slot=(*slots)[i];
        const auto& speech=snapshot.speech[slot.input];
        CBodyDouble reference(art->m_avatarID);
        reference.m_faceRec=art->fRec+speech.face;
        reference.m_torsoRec=art->bRec+speech.torso;
        reference.m_flip=slot.facingLeft;
        RECT bounds{slot.left,slot.top,slot.right,slot.bottom};
        memset(bits,0xff,sizeof(Frame));
        reference.DrawBody(&dc,bounds,TRUE);
        if (!GdiFlush()) return false;
        const auto* pixels=static_cast<const std::uint32_t*>(bits);
        unsigned bodyInk=0;
        for (int y=0;y<pixelHeight;++y) for (int x=0;x<pixelWidth;++x) {
            if ((pixels[y*pixelWidth+x]&0xffffffu)==0xffffffu) continue;
            if ((x<divider)!=(i==0) || x<slot.left/15-1 || x>(slot.right+14)/15+1 ||
                y<(-slot.top)/15-1 || y>(-slot.bottom+14)/15+1) return false;
            ++bodyInk;
        }
        if (bodyInk<40) return false;
        balloons[i]->Draw(&dc,&origin,&page);
        if (!GdiFlush()) return false;
        for (int y=0;y<pixelHeight;++y) for (int x=0;x<pixelWidth;++x) {
            const int index=y*pixelWidth+x;
            const auto expected=(x<divider)==(i==0) ? ((*joint)[index]&0xffffffu) : 0xffffffu;
            if ((pixels[index]&0xffffffu)!=expected) return false;
        }
    }
    // Exercise public projections while both private bodies and speeches
    // actually reside in the selected DIB. Recheck the original revision on
    // both sides of the host call. No private raster crosses this boundary.
    if (!current()) return false;
    memcpy(bits,joint->data(),sizeof(Frame));
    return publicProjection() && current();
}
