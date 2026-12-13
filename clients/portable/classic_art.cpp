#include "classic_art.h"
#include "art_import.h"
#include "../windows/pose_selector.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QRegularExpression>
#include <QResource>
#include <QSaveFile>
#include <QStandardPaths>
#include <numbers>
#include <vector>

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
    loadBundled();
    refreshCustomArt();
}

void ClassicArt::loadBundled() {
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
        if (!buildPack(it.key(), entry, pack)) return;
        bundled_ << it.key().toLower() << pack.wireName.toLower();
        addPack(it.key(), entry.value("kind").toString(), std::move(pack));
    }
}

bool ClassicArt::buildPack(const QString& key, const QJsonObject& entry, ArtPack& pack) const {
    pack.icon=entry.value("icon").toString();
    pack.wireName=entry.value("wireName").toString(key);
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
        if (pose.drawing.isEmpty() && pose.drawingHD.isEmpty() && !records.isEmpty()) {
            const auto& prior = records.back();
            pose.drawing = prior.drawing; pose.mask = prior.mask; pose.aura = prior.aura;
            pose.drawingHD = prior.drawingHD; pose.maskHD = prior.maskHD; pose.auraHD = prior.auraHD;
            pose.size = prior.size;
        }
        if (pose.size.width <= 0 || pose.size.height <= 0) return false;
        records.push_back(std::move(pose));
    }
    return true;
}

void ClassicArt::addPack(const QString& key, const QString& kind, ArtPack pack) {
    if (kind == "backdrop") backdrops << key;
    else if (pack.wireName!=key) alternateAvatars << key;
    else avatars << key;
    packs_.emplace(key,std::move(pack));
}

QString ClassicArt::customArtFolder() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/art");
}

namespace {
// Custom art keeps its file's base name, which is also announced on IRC
// ("# Appears as name"): one short word.
bool customName(const QString& name) {
    static const QRegularExpression word(QStringLiteral("^[a-z0-9_][a-z0-9_.-]{0,63}$"));
    return word.match(name).hasMatch();
}
// Decoded planes of custom art, by SHA-256, for every ClassicArt.
QHash<QString,QByteArray>& customBlobs() {
    static QHash<QString,QByteArray> blobs;
    return blobs;
}
// Decoded catalog entries of custom files, by file and stamp, so each page's
// art does not decode the same file again.
QHash<QString,std::pair<QString,QJsonObject>>& customEntries() {
    static QHash<QString,std::pair<QString,QJsonObject>> entries;
    return entries;
}
QString stampOf(const QFileInfo& info) {
    return QString::number(info.size()) + u'@' + QString::number(info.lastModified().toMSecsSinceEpoch());
}
}

QString ClassicArt::loadCustomFile(const QString& file, QString* error) {
    auto failed = [&](const QString& why) { if (error) *error = why; return QString(); };
    const QFileInfo info(file);
    const QString path = info.absoluteFilePath(), name = info.completeBaseName().toLower();
    const QString suffix = info.suffix().toLower();
    if (suffix != "avb" && suffix != "bgb") return failed(QStringLiteral("Comic Chat art files end in .avb or .bgb."));
    if (!customName(name))
        return failed(QStringLiteral("Name the file with letters, digits, '_', '-' or '.' (up to 64), such as mychar.avb."));
    if (bundled_.contains(name))
        return failed(QStringLiteral("\u201c%1\u201d is the name of built-in art. Rename the file and try again.").arg(name));
    const QString owner = customFiles_.value(name);
    if (!owner.isEmpty() && owner != path && QFileInfo::exists(owner))
        return failed(QStringLiteral("Art named \u201c%1\u201d is already installed from %2.").arg(name, QFileInfo(owner).fileName()));
    const QString stamp = stampOf(info);
    if (customStamps_.value(path) == stamp && packs_.contains(name)) return name;
    if (info.size() > art_import::maxFileBytes) return failed(QStringLiteral("The file is too large."));
    QJsonObject entry;
    auto& cache = customEntries();
    if (auto hit = cache.constFind(path); hit != cache.cend() && hit->first == stamp) {
        entry = hit->second;
    } else {
        QFile in(path);
        if (!in.open(QIODevice::ReadOnly)) return failed(in.errorString());
        QString why;
        auto decoded = art_import::decode(in.read(art_import::maxFileBytes + 1), name, &why);
        if (!decoded) return failed(QStringLiteral("This is not a Comic Chat art file it can read (%1).").arg(why));
        for (auto it = decoded->blobs.cbegin(); it != decoded->blobs.cend(); ++it) customBlobs().insert(it.key(), it.value());
        entry = decoded->entry;
        cache.insert(path, {stamp, entry});
    }
    ArtPack pack;
    if (!buildPack(name, entry, pack) || pack.bodies.isEmpty())
        return failed(QStringLiteral("The file has no poses that can be drawn."));
    if (auto old = packs_.find(name); old != packs_.end()) {
        avatars.removeAll(name);
        alternateAvatars.removeAll(name);
        backdrops.removeAll(name);
        portraits_.erase(name);
        retired_.push_back(packs_.extract(old));
    }
    addPack(name, entry.value("kind").toString(), std::move(pack));
    customStamps_.insert(path, stamp);
    customFiles_.insert(name, path);
    return name;
}

bool ClassicArt::refreshCustomArt() {
    const QDir folder(customArtFolder());
    if (!folder.exists()) return false;
    const qsizetype before = avatars.size() + backdrops.size();
    bool changed = false;
    for (const auto& info : folder.entryInfoList({"*.avb", "*.bgb", "*.AVB", "*.BGB"}, QDir::Files, QDir::Name)) {
        const QString path = info.absoluteFilePath();
        if (customStamps_.value(path) == stampOf(info)) continue;
        QString why;
        if (loadCustomFile(path, &why).isEmpty()) {
            customStamps_.insert(path, stampOf(info));  // reported once, not on every refresh
            qWarning("Comic Chat art %s was not loaded: %s", qUtf8Printable(info.fileName()), qUtf8Printable(why));
        } else {
            changed = true;
        }
    }
    return changed || avatars.size() + backdrops.size() != before;
}

QString ClassicArt::installArt(const QString& path, QString* error) {
    auto failed = [&](const QString& why) { if (error) *error = why; return QString(); };
    const QFileInfo source(path);
    const QString suffix = source.suffix().toLower(), name = source.completeBaseName().toLower();
    if (suffix != "avb" && suffix != "bgb")
        return failed(QStringLiteral("Choose a Comic Chat character (.avb) or background (.bgb) file."));
    if (!customName(name))
        return failed(QStringLiteral("Name the file with letters, digits, '_', '-' or '.' (up to 64), such as mychar.avb."));
    if (bundled_.contains(name))
        return failed(QStringLiteral("\u201c%1\u201d is the name of built-in art. Rename the file and try again.").arg(name));
    if (!source.isFile()) return failed(QStringLiteral("The file could not be found."));
    if (source.size() > art_import::maxFileBytes) return failed(QStringLiteral("The file is too large."));
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly)) return failed(in.errorString());
    const QByteArray data = in.read(art_import::maxFileBytes + 1);
    // Check it before it goes into the folder.
    QString why;
    const auto decoded = art_import::decode(data, name, &why);
    if (!decoded) return failed(QStringLiteral("This is not a Comic Chat art file it can read (%1).").arg(why));
    ArtPack pack;
    if (!buildPack(name, decoded->entry, pack) || pack.bodies.isEmpty())
        return failed(QStringLiteral("The file has no poses that can be drawn."));
    const QString folder = customArtFolder();
    if (!QDir().mkpath(folder)) return failed(QStringLiteral("Could not create %1.").arg(QDir::toNativeSeparators(folder)));
    const QString target = folder + u'/' + name + u'.' + suffix;
    if (QFileInfo(target).canonicalFilePath() != source.canonicalFilePath()) {
        QSaveFile out(target);
        if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit())
            return failed(QStringLiteral("Could not copy the file into %1: %2").arg(QDir::toNativeSeparators(folder), out.errorString()));
    }
    // A character and a backdrop cannot share a name.
    const QString other = folder + u'/' + name + (suffix == "avb" ? ".bgb" : ".avb");
    if (QFileInfo::exists(other)) QFile::remove(other);
    for (auto it = decoded->blobs.cbegin(); it != decoded->blobs.cend(); ++it) customBlobs().insert(it.key(), it.value());
    // Loaded again even when an earlier copy had the same size and time.
    const QFileInfo installed(target);
    customEntries().insert(installed.absoluteFilePath(), {stampOf(installed), decoded->entry});
    customStamps_.remove(installed.absoluteFilePath());
    return loadCustomFile(target, error);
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
    // Installed art first; its planes are named by content like the bundle's.
    const auto custom = customBlobs().constFind(name);
    // Bundled 4x paintings are JPEG, everything else BMP; read either by content.
    auto bitmap = (custom != customBlobs().cend() ? QImage::fromData(*custom) : QImage(":/classic/" + name))
                      .convertToFormat(QImage::Format_RGB32);
    if (bitmap.isNull()) return nullptr;
    const int cost = static_cast<int>(bitmap.sizeInBytes()/1024) + 1;
    if (!images_.insert(name,new QImage(std::move(bitmap)),cost)) return nullptr;
    return images_.object(name);
}

const QImage* ClassicArt::portrait(const QString& avatar, const ArtPack& pack) {
    if (auto it = portraits_.find(avatar); it != portraits_.end()) return it->second.isNull() ? nullptr : &it->second;
    QImage& out = portraits_[avatar];
    const int index = neutral(pack.faces, -1);
    if (index < 0) {
        // Whole-body characters have no separate head: cut their icon out of
        // its white surround, as the 1996 list did by drawing it on white.
        const QImage* icon = image(pack.icon);
        if (!icon) return nullptr;
        QImage cut = icon->convertToFormat(QImage::Format_ARGB32);
        const int w = cut.width(), h = cut.height();
        std::vector<QPoint> todo;
        for (int x = 0; x < w; ++x) todo.insert(todo.end(), {QPoint(x, 0), QPoint(x, h - 1)});
        for (int y = 0; y < h; ++y) todo.insert(todo.end(), {QPoint(0, y), QPoint(w - 1, y)});
        while (!todo.empty()) {
            const QPoint p = todo.back();
            todo.pop_back();
            if (p.x() < 0 || p.y() < 0 || p.x() >= w || p.y() >= h) continue;
            QRgb& px = reinterpret_cast<QRgb*>(cut.scanLine(p.y()))[p.x()];
            if (!qAlpha(px) || qMin(qRed(px), qMin(qGreen(px), qBlue(px))) < 235) continue;
            px = 0;
            todo.insert(todo.end(), {p + QPoint(1, 0), p - QPoint(1, 0), p + QPoint(0, 1), p - QPoint(0, 1)});
        }
        QRect inked;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (qAlpha(cut.pixel(x, y))) inked |= QRect(x, y, 1, 1);
        if (inked.isEmpty()) return nullptr;
        out = cut.copy(inked);
        return &out;
    }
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

QImage ClassicArt::coverage(const QString& plane, int upscale, QSize size) {
    const QImage* source = image(plane);
    if (!source) return {};
    // Black marks coverage. Round off the stair steps of the 1996 planes, which
    // the detail planes keep as 4 pixel blocks: enlarge, soften, then firm the
    // edge up again before scaling to size.
    QImage cover = source->convertToFormat(QImage::Format_Grayscale8);
    cover.invertPixels();
    const QSize big = cover.size() * upscale;
    const int blocks = upscale > 1 ? 5 : 4;
    cover = cover.scaled(big, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                .scaled(big / blocks, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                .scaled(big, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                .convertToFormat(QImage::Format_Grayscale8);
    for (int y = 0; y < cover.height(); ++y) {
        uchar* line = cover.scanLine(y);
        for (int x = 0; x < cover.width(); ++x) line[x] = uchar(qBound(0, (line[x] - 128) * 3 + 128, 255));
    }
    return cover.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
}

const QImage* ClassicArt::outline(const QString& plane, int upscale, QSize size) {
    const QString key = plane + u'@' + QString::number(size.width()) + u'x' + QString::number(size.height());
    if (auto cached = sprites_.object(key)) return cached;
    const QImage cover = coverage(plane, upscale, size);
    if (cover.isNull()) return nullptr;
    QImage white(size, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < size.height(); ++y) {
        const uchar* in = cover.constScanLine(y);
        auto* out = reinterpret_cast<QRgb*>(white.scanLine(y));
        for (int x = 0; x < size.width(); ++x) out[x] = qRgba(in[x], in[x], in[x], in[x]);
    }
    const int cost = int(white.sizeInBytes() / 1024) + 1;
    if (!sprites_.insert(key, new QImage(std::move(white)), cost)) return nullptr;
    return sprites_.object(key);
}

const QImage* ClassicArt::painting(const QString& name, QSize size, const QString& edge, int upscale) {
    const QString key = name + u'|' + edge + u'@' + QString::number(size.width()) + u'x' + QString::number(size.height());
    if (auto cached = sprites_.object(key)) return cached;
    const QImage* source = image(name);
    if (!source) return nullptr;
    QImage scaled = source->scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                        .convertToFormat(QImage::Format_RGB32);
    // Fade the ink to white outside the rounded silhouette, so blocky edges
    // painted up to the old 4 pixel mask come out smooth.
    const QImage cover = edge.isEmpty() ? QImage() : coverage(edge, upscale, size);
    if (!cover.isNull()) {
        for (int y = 0; y < size.height(); ++y) {
            const uchar* in = cover.constScanLine(y);
            auto* line = reinterpret_cast<QRgb*>(scaled.scanLine(y));
            for (int x = 0; x < size.width(); ++x) {
                const int k = in[x];
                if (k == 255) continue;
                auto ink = [k](int c) { return 255 - (255 - c) * k / 255; };
                line[x] = qRgb(ink(qRed(line[x])), ink(qGreen(line[x])), ink(qBlue(line[x])));
            }
        }
    }
    const int cost = int(scaled.sizeInBytes() / 1024) + 1;
    if (!sprites_.insert(key, new QImage(std::move(scaled)), cost)) return nullptr;
    return sprites_.object(key);
}

bool ClassicArt::drawSmoothActor(QPainter& painter, const ArtActor& actor, QRect headRect, QRect bodyRect) {
    const auto& torso = actor.pack->bodies[actor.body];
    const ArtPose* head = actor.face < 0 ? nullptr : &actor.pack->faces[actor.face];
    auto pixels = [&](QRect dest) { return painter.deviceTransform().mapRect(QRectF(dest)).size().toSize(); };
    // Painted 4x art is drawn from the painting at every size; only art
    // without one (installed 1996 characters) keeps the GDI raster path.
    auto painted = [&](const ArtPose& pose, QRect dest) {
        const QSize size = pixels(dest);
        return !pose.drawingHD.isEmpty() && size.width() <= 4096 && size.height() <= 4096;
    };
    if (!painted(torso, bodyRect) || (head && !painted(*head, headRect))) return false;
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    auto cover = [&](QRect dest, const QString& base, const QString& detail) {
        if (base.isEmpty() && detail.isEmpty()) return;
        const bool fine = !detail.isEmpty();
        if (const auto* white = outline(fine ? detail : base, fine ? 1 : 4, pixels(dest))) {
            painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
            painter.drawImage(QRectF(dest), *white);
        }
    };
    cover(bodyRect, torso.aura, torso.auraHD);
    if (head) cover(headRect, head->aura, head->auraHD);
    auto draw = [&](const ArtPose& pose, QRect dest, bool mask) {
        if (mask) cover(dest, pose.mask, pose.maskHD);
        const bool fine = !pose.maskHD.isEmpty();
        if (const auto* art = painting(pose.drawingHD, pixels(dest), fine ? pose.maskHD : pose.mask, fine ? 1 : 4)) {
            painter.setCompositionMode(QPainter::CompositionMode_Multiply);
            painter.drawImage(QRectF(dest), *art);
        }
    };
    if (!head) draw(torso, bodyRect, false);
    else {
        const int flags = actor.pack->flags;
        if (flags & 4) draw(torso, bodyRect, flags & 2);
        draw(*head, headRect, flags & 1);
        if (!(flags & 4)) draw(torso, bodyRect, flags & 2);
    }
    painter.restore();
    return true;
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
        painter.save();
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(QRectF(bounds.center()-QPointF(size.width()/2.,size.height()/2.),size),*icon);
        painter.restore();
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
    if (drawSmoothActor(painter,actor,headRect,bodyRect)) { painter.restore(); return; }
    painter.setRenderHint(QPainter::Antialiasing,false);
    painter.setRenderHint(QPainter::SmoothPixmapTransform,false);
    auto plane = [&](const ArtPose& pose, QRect dest, const QString& base, const QString& detail, QPainter::CompositionMode op) {
        const auto physical = painter.deviceTransform().mapRect(QRectF(dest)).size().toSize();
        const bool enlarged = physical.width() > pose.size.width || physical.height() > pose.size.height;
        // A painted pose has no 1x drawing: it always draws from its painting.
        const bool useDetail = (enlarged || base.isEmpty()) && !detail.isEmpty();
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
    if (!pose.drawingHD.isEmpty()) {
        if (const auto* detail=image(pose.drawingHD)) {
            const int scale=detail->width()/pose.size.width;
            if (scale>1 && detail->width()==scale*pose.size.width && detail->height()==scale*pose.size.height) {
                painter.save();
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                painter.drawImage(target,*detail,QRect(crop.x()*scale,crop.y()*scale,crop.width()*scale,crop.height()*scale));
                painter.restore();
                return;
            }
        }
    }
    if (const auto* base=image(pose.drawing)) painter.drawImage(target,*base,crop);
}
