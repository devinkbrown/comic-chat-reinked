#include "classic_art.h"
#include "../v2.5-beta-1-modern/pose_selector.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QResource>
#include <numbers>

namespace {
float fileEmotion(int code) {
    // avatario.cpp's emFloats. Stored codes 0, 1 and 9 share angle zero.
    if (code >= 1 && code <= 8) return static_cast<float>((code - 1) * 2 * std::numbers::pi / 8);
    return code >= 10 && code <= 17 ? static_cast<float>(991 + code) : 0.f;
}
int neutral(const QVector<ArtPose>& records, int previous) {
    for (int i = 0; i < records.size(); ++i) {
        previous = (previous + 1) % static_cast<int>(records.size());
        if (records[previous].emotion == 0 && records[previous].intensity == 0) return previous;
    }
    return records.isEmpty() ? -1 : 0;
}

QRect qrect(classic_panel::Rect r) { return {r.left,r.top,r.right-r.left,r.bottom-r.top}; }

bool registerArt() {
    const QDir bin(QCoreApplication::applicationDirPath());
    for (const auto* candidate : {"comic-chat-art.rcc", "../share/comic-chat/comic-chat-art.rcc", "../comic-chat-art.rcc",
                                 "../Resources/comic-chat-art.rcc"})
        if (QResource::registerResource(bin.absoluteFilePath(candidate))) return true;
    return false;
}

bool mountArt() {
    static const bool mounted = registerArt();
    return mounted;
}
}

QIcon ClassicArt::uiIcon(const QString& name) {
    const QString resource = ":/classic/ui/" + name + ".png";
    return mountArt() && QFile::exists(resource) ? QIcon(resource) : QIcon{};
}

ClassicArt::ClassicArt() {
    if (!mountArt()) return;
    QFile titleFile(":/classic/titles.json");
    if (titleFile.open(QIODevice::ReadOnly)) {
        const auto labels=QJsonDocument::fromJson(titleFile.readAll()).object();
        for (const auto name : labels.value("titles").toArray()) titles.append(name.toString());
        starring=labels.value("starring").toString();
        if (!labels.value("family").toString().isEmpty()) {
            comicFont.setFamily(labels.value("family").toString());
            comicFont.setPointSize(labels.value("points").toInt(12));
            comicFont.setWeight(static_cast<QFont::Weight>(labels.value("weight").toInt(700)));
        }
    }
    QFile file(":/classic/catalog.json");
    if (!file.open(QIODevice::ReadOnly)) return;
    const auto catalog = QJsonDocument::fromJson(file.readAll()).object();
    for (auto it = catalog.begin(); it != catalog.end(); ++it) {
        const auto entry = it.value().toObject();
        ArtPack pack;
        pack.icon=entry.value("icon").toString();
        pack.wireName=entry.value("wireName").toString(it.key());
        pack.flags = entry.value("flags").toInt();
        for (const auto value : entry.value("records").toArray()) {
            const auto row = value.toObject();
            const auto anchors = row.value("anchors").toArray();
            const auto size = row.value("size").toArray();
            const auto table = row.value("table").toString();
            ArtPose pose;
            pose.wireEmotion = row.value("emotion").toInt();
            pose.emotion = fileEmotion(pose.wireEmotion);
            pose.intensity = row.value("intensity").toInt() / 255.f;
            pose.cx = anchors.at(0).toInt(); pose.cy = anchors.at(1).toInt();
            pose.dx = anchors.at(2).toInt(); pose.dy = anchors.at(3).toInt();
            pose.faceX = table.startsWith("faces") ? anchors.at(4).toInt() : pose.cx;
            pose.faceY = table.startsWith("faces") ? anchors.at(5).toInt() : pose.cy;
            pose.size = {size.at(0).toInt(), size.at(1).toInt()};
            pose.drawing = row.value("drawing").toString(); pose.mask = row.value("mask").toString();
            pose.aura = row.value("aura").toString(); pose.drawingHD = row.value("drawingHD").toString();
            pose.maskHD = row.value("maskHD").toString(); pose.auraHD = row.value("auraHD").toString();
            auto& records = table.startsWith("faces") ? pack.faces : pack.bodies;
            // An AVB ditto record reuses the preceding pose's drawing planes.
            if (pose.drawing.isEmpty() && !records.isEmpty()) {
                const auto& prior = records.back();
                pose.drawing = prior.drawing; pose.mask = prior.mask; pose.aura = prior.aura;
                pose.drawingHD = prior.drawingHD; pose.maskHD = prior.maskHD; pose.auraHD = prior.auraHD;
                pose.size = prior.size;
            }
            if (pose.size.width <= 0 || pose.size.height <= 0) return;
            records.push_back(std::move(pose));
        }
        if (entry.value("kind").toString() == "backdrop") backdrops << it.key();
        else if (pack.wireName!=it.key()) alternateAvatars << it.key();
        else avatars << it.key();
        packs_.emplace(it.key(),std::move(pack));
    }
}

ArtActor ClassicArt::select(const QString& avatar, const std::vector<ClassicExpression>& emotions, ArtActor previous) const {
    auto found = packs_.find(avatar);
    if (found == packs_.end() || found->second.bodies.isEmpty()) return {};
    const auto& pack = found->second;
    if (previous.pack != &pack) previous = {};
    ArtActor out{&pack};
    constexpr int code[]{7,8,1,5,11,12,10,2,6,4,3};
    for (auto candidate : emotions) {
        const float emotion = fileEmotion(code[static_cast<unsigned>(candidate.emotion)]);
        const bool head = !pack.faces.isEmpty() && emotion <= 2 * std::numbers::pi;
        auto& index = head ? out.face : out.body;
        const auto& records = head ? pack.faces : pack.bodies;
        if (index < 0)
            index = classic_panel::matchingRecord(static_cast<int>(records.size()), [&](int i) -> const auto& { return records[i]; }, emotion, 1.0);
    }
    if (out.face < 0) out.face = neutral(pack.faces,previous.face);
    if (out.body < 0) out.body = neutral(pack.bodies,previous.body);
    return out;
}

const ArtPack* ClassicArt::avatarPack(const QString& name) const {
    auto it=packs_.find(name);
    return it==packs_.end() || it->second.bodies.isEmpty() ? nullptr : &it->second;
}

ArtActor ClassicArt::directed(const QString& avatar, const classic_wire::Display& display, bool matchingAvatar, ArtActor previous) const {
    const auto found=packs_.find(avatar);
    if (found==packs_.end() || found->second.bodies.isEmpty()) return {};
    const auto& pack=found->second;
    if (previous.pack!=&pack) previous=select(avatar,{});
    auto record=[&](const QVector<ArtPose>& rows,int current,const classic_wire::Pose& data,int directIndex) {
        if (rows.isEmpty()) return -1;
        if (matchingAvatar) return directIndex>=0 && directIndex<rows.size() ? directIndex : current;
        // CAvatarSimple/Complex::SetEmotions starts after the previous pose.
        const float emotion=fileEmotion(data.emotion), intensity=data.intensity/10.f;
        int best=-1;
        float nearest=1000;
        for (qsizetype n=1;n<=rows.size();++n) {
            const int i=static_cast<int>((current+n)%rows.size());
            const float distance=std::abs(rows[i].intensity-intensity);
            if (rows[i].emotion==emotion && distance<nearest) {best=i;nearest=distance;}
        }
        return best>=0 ? best : neutral(rows,current);
    };
    return {&pack,record(pack.faces,previous.face,display.expression,display.expression.index),
                  record(pack.bodies,previous.body,pack.faces.isEmpty()?display.expression:display.gesture,display.gesture.index)};
}

classic_panel::Body ArtActor::dimensions() const {
    if (!pack || body < 0) return {100,100,100,50,50};
    const auto& torso = pack->bodies[body];
    if (face < 0) return {torso.size.width,torso.size.height,100,torso.size.height/2,torso.faceX};
    const auto& head = pack->faces[face];
    const int x = torso.cx + head.dx - head.cx, y = torso.cy + head.dy - head.cy;
    const auto bounds = classic_panel::registeredBounds(head.size,torso.size,x,y);
    return {bounds.right-bounds.left,bounds.bottom-bounds.top,100,y+head.size.height-bounds.top,head.faceX+x-bounds.left};
}

const QImage* ClassicArt::image(const QString& name) {
    if (name.isEmpty()) return nullptr;
    if (auto cached = images_.object(name)) return cached;
    auto bitmap = QImage(":/classic/" + name, "BMP").convertToFormat(QImage::Format_RGB32);
    if (bitmap.isNull()) return nullptr;
    const int cost = static_cast<int>(bitmap.sizeInBytes()/1024) + 1;
    if (!images_.insert(name,new QImage(std::move(bitmap)),cost)) return nullptr;
    return images_.object(name);
}

const QImage* ClassicArt::portrait(const QString& avatar, const ArtPack& pack) {
    if (auto it = portraits_.find(avatar); it != portraits_.end()) return it->second.isNull() ? nullptr : &it->second;
    QImage& out = portraits_[avatar];
    const int index = neutral(pack.faces, -1);
    if (index < 0) return nullptr;
    const ArtPose& face = pack.faces[index];
    const bool detail = !face.drawingHD.isEmpty();
    const QImage* drawing = image(detail ? face.drawingHD : face.drawing);
    if (!drawing) return nullptr;
    // Remastered faces are in colour; the original 1996 faces are gray.
    bool colour = false;
    for (int y = 0; y < drawing->height() && !colour; ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(drawing->constScanLine(y));
        for (int x = 0; x < drawing->width(); ++x)
            if (qRed(line[x]) != qGreen(line[x]) || qGreen(line[x]) != qBlue(line[x])) { colour = true; break; }
    }
    if (!colour) return nullptr;
    // Black in the mask or nimbus plane marks the face and its white outline.
    auto plane = [&](const QString& hd, const QString& base) -> QImage {
        const QImage* source = image(detail && !hd.isEmpty() ? hd : base);
        return source ? source->scaled(drawing->size()) : QImage();
    };
    const QImage mask = plane(face.maskHD, face.mask), aura = plane(face.auraHD, face.aura);
    QImage cut(drawing->size(), QImage::Format_ARGB32);
    QRect inked;
    for (int y = 0; y < drawing->height(); ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(drawing->constScanLine(y));
        const auto* m = mask.isNull() ? nullptr : reinterpret_cast<const QRgb*>(mask.constScanLine(y));
        const auto* a = aura.isNull() ? nullptr : reinterpret_cast<const QRgb*>(aura.constScanLine(y));
        auto* target = reinterpret_cast<QRgb*>(cut.scanLine(y));
        for (int x = 0; x < drawing->width(); ++x) {
            const bool inside = (m && qGray(m[x]) < 128) || (a && qGray(a[x]) < 128) ||
                                (!m && !a && qGray(line[x]) < 250);
            target[x] = inside ? (line[x] | 0xff000000u) : 0;
            if (inside) inked |= QRect(x, y, 1, 1);
        }
    }
    if (inked.isEmpty()) return nullptr;
    out = cut.copy(inked);
    return &out;
}

void ClassicArt::drawIcon(QPainter& painter,const QString& avatar,QRectF bounds) {
    const auto* pack=avatarPack(avatar);
    if (!pack) return;
    if (const auto* face=portrait(avatar,*pack)) {
        // The remastered head, centred with its proportions and a thin margin.
        const qreal inset=bounds.width()/20;
        const QRectF box=bounds.adjusted(inset,inset,-inset,-inset);
        const QSizeF size=QSizeF(face->size()).scaled(box.size(),Qt::KeepAspectRatio);
        painter.save();
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.drawImage(QRectF(box.center()-QPointF(size.width()/2,size.height()/2),size),*face);
        painter.restore();
        return;
    }
    drawOriginalIcon(painter,avatar,bounds);
}

void ClassicArt::drawOriginalIcon(QPainter& painter,const QString& avatar,QRectF bounds) {
    const auto* pack=avatarPack(avatar);
    if (!pack) return;
    if (const auto* icon=image(pack->icon)) {
        const auto size=icon->size().scaled(bounds.size().toSize(),Qt::KeepAspectRatio);
        painter.drawImage(QRectF(bounds.center()-QPointF(size.width()/2.,size.height()/2.),size),*icon);
    }
}

void ClassicArt::drawActor(QPainter& painter, const ArtActor& actor, classic_panel::Rect target, bool facingLeft) {
    if (!actor.pack || actor.body < 0) return;
    const auto& torso = actor.pack->bodies[actor.body];
    const auto* head = actor.face < 0 ? nullptr : &actor.pack->faces[actor.face];
    auto bodyRect = qrect(target), headRect = bodyRect;
    QRect full;
    if (head) {
        const auto parts = classic_panel::bodyBox(head->size,torso.size,torso.cx+head->dx-head->cx,torso.cy+head->dy-head->cy,target);
        full = qrect(parts.full);
        headRect = qrect(parts.head);
        bodyRect = qrect(parts.torso);
    } else {
        full = bodyRect = qrect(classic_panel::bodyBox(torso.size, target));
    }
    painter.save();
    if (facingLeft) {
        const qreal deviceScale=std::abs(painter.deviceTransform().m11());
        // GDI includes the starting device pixel for a negative-width DIB.
        painter.translate(2*full.x()+full.width()+(deviceScale>0 ? 1/deviceScale : 0),0);
        painter.scale(-1,1);
    }
    painter.setRenderHint(QPainter::Antialiasing,false);
    painter.setRenderHint(QPainter::SmoothPixmapTransform,false);
    auto plane = [&](const ArtPose& pose, QRect dest, const QString& base, const QString& detail, QPainter::CompositionMode op) {
        const auto physical = painter.deviceTransform().mapRect(QRectF(dest)).size().toSize();
        const bool enlarged = physical.width() > pose.size.width || physical.height() > pose.size.height;
        const bool useDetail = enlarged && !detail.isEmpty();
        const auto* pixels = image(useDetail ? detail : base);
        if (!pixels) return;
        painter.setCompositionMode(op);
        painter.setRenderHint(QPainter::SmoothPixmapTransform,useDetail && op == QPainter::RasterOp_SourceAndDestination);
        // A one-unit layer expansion duplicates one source pixel. GDI
        // duplicates the far edge for a forward bitwise DIB stretch. With
        // a reflected, bottom-up DIB its X and Y midpoint tie breaks differ.
        if (!useDetail && physical == dest.size()
            && (dest.width() == pixels->width() || dest.width() == pixels->width()+1)
            && (dest.height() == pixels->height() || dest.height() == pixels->height()+1)) {
            const int w=pixels->width(), h=pixels->height();
            const int cx=dest.width()>w && facingLeft ? (w+1)/2 : w;
            const int cy=dest.height()>h && facingLeft ? h/2+1 : h;
            auto copy=[&](int x,int y,int sx,int sy,int width,int height) {
                if (width>0 && height>0)
                    painter.drawImage(QRect(dest.x()+x,dest.y()+y,width,height),*pixels,QRect(sx,sy,width,height));
            };
            copy(0,0,0,0,cx,cy);
            copy(cx,0,cx-1,0,dest.width()-cx,cy);
            copy(0,cy,0,cy-1,cx,dest.height()-cy);
            copy(cx,cy,cx-1,cy-1,dest.width()-cx,dest.height()-cy);
        } else {
            painter.drawImage(dest,*pixels);
        }
    };
    // The original MERGEPAINT underlays and SRCAND drawings operate on
    // the existing background. An opaque RGB image keeps the raster ops
    // identical on QWidget, Wayland and offscreen paint devices.
    constexpr auto underlay = QPainter::RasterOp_NotSourceOrDestination;
    plane(torso,bodyRect,torso.aura,torso.auraHD,underlay);
    if (head) plane(*head,headRect,head->aura,head->auraHD,underlay);
    auto draw = [&](const ArtPose& pose, QRect dest, bool mask) {
        if (mask) plane(pose,dest,pose.mask,pose.maskHD,underlay);
        plane(pose,dest,pose.drawing,pose.drawingHD,QPainter::RasterOp_SourceAndDestination);
    };
    if (!head) draw(torso,bodyRect,false);
    else {
        const int flags = actor.pack->flags;
        if (flags & 4) draw(torso,bodyRect,flags & 2);
        draw(*head,headRect,flags & 1);
        if (!(flags & 4)) draw(torso,bodyRect,flags & 2);
    }
    painter.restore();
}

void ClassicArt::drawBackdrop(QPainter& painter, const QString& name, QRect target, classic_panel::Camera camera) {
    auto it = packs_.find(name);
    if (it == packs_.end() || it->second.bodies.isEmpty()) return;
    if (target.isEmpty() || camera.zoom<=0) return;
    const auto& pose=it->second.bodies.front();
    // Retain CBackDrop::Draw's original integer crop in base DIB pixels.
    const int delta = camera.fixedY - classic_panel::rounded(camera.fixedY / camera.zoom);
    const int width = classic_panel::rounded(target.width()/camera.zoom);
    const int height = classic_panel::rounded(target.height()/camera.zoom);
    const auto sx = [&](int x){ return classic_panel::rounded(double(x)*pose.size.width/target.width()); };
    const auto sy = [&](int y){ return classic_panel::rounded(double(y)*pose.size.height/target.height()); };
    QRect crop(0,sy(-delta),sx(width),sy(height-delta)-sy(-delta));
    if (crop.isEmpty()) return;
    const auto physical=painter.deviceTransform().mapRect(QRectF(target)).size();
    if ((physical.width()>crop.width() || physical.height()>crop.height()) && !pose.drawingHD.isEmpty()) {
        if (const auto* detail=image(pose.drawingHD)) {
            const int scale=detail->width()/pose.size.width;
            if (scale>1 && detail->width()==scale*pose.size.width && detail->height()==scale*pose.size.height) {
                painter.drawImage(target,*detail,QRect(crop.x()*scale,crop.y()*scale,crop.width()*scale,crop.height()*scale));
                return;
            }
        }
    }
    if (const auto* base=image(pose.drawing)) painter.drawImage(target,*base,crop);
}
