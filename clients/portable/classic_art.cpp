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
#include <array>
#include <atomic>
#include <cstring>
#include <numbers>
#include <thread>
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

namespace {
uint16_t readLE16(const uchar* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
uint32_t readLE32(const uchar* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
int32_t readLES32(const uchar* p) { return static_cast<int32_t>(readLE32(p)); }

QByteArray rawResourceBytes(const QString& name, const QByteArray& customBlob) {
    if (!customBlob.isEmpty()) return customBlob;
    const QResource res(QStringLiteral(":/classic/") + name);
    return res.isValid() ? res.uncompressedData() : QByteArray{};
}

QImage decodeRawData(const QString& name, const QByteArray& data) {
    if (!data.isEmpty()) {
        if (name.endsWith(u".jpg")) return QImage::fromData(data, "JPG");
        if (name.endsWith(u".bmp")) return QImage::fromData(data, "BMP");
        return QImage::fromData(data);
    }
    return QImage(QStringLiteral(":/classic/") + name);
}

QImage decodeRgb32(const QString& name, const QByteArray& customBlob) {
    QImage raw = decodeRawData(name, rawResourceBytes(name, customBlob));
    if (raw.isNull()) return {};
    return raw.format() == QImage::Format_RGB32 ? std::move(raw) : raw.convertToFormat(QImage::Format_RGB32);
}

QImage buildSoftMask(const QString& plane, const QByteArray& customBlob, const QImage& existingRgb32, int upscale) {
    QImage cover;
    QSize big;
    bool alreadyDownscaled = false;
    const int blocks = upscale > 1 ? 5 : 4;
    if (!existingRgb32.isNull()) {
        cover = existingRgb32.convertToFormat(QImage::Format_Grayscale8);
        cover.invertPixels();
        big = cover.size() * upscale;
    } else {
        const QByteArray bytes = rawResourceBytes(plane, customBlob);
        // Fast direct parse for bottom-up 1-bit uncompressed BMPs (all bundled HD masks/auras):
        // skips QBmpHandler and full-size 1-bit QImage allocation, computing the exact 4x4 box downscale directly.
        if (upscale == 1 && bytes.size() >= 62 && bytes[0] == 'B' && bytes[1] == 'M') {
            const auto* b = reinterpret_cast<const uchar*>(bytes.constData());
            const uint32_t offBits = readLE32(b + 10);
            const uint32_t biSize = readLE32(b + 14);
            const int32_t w = readLES32(b + 18);
            const int32_t h = readLES32(b + 22);
            const uint16_t planes = readLE16(b + 26);
            const uint16_t bitCount = readLE16(b + 28);
            const uint32_t compression = readLE32(b + 30);
            if (biSize == 40 && planes == 1 && bitCount == 1 && compression == 0 &&
                w > 0 && h > 0 && (w % 4 == 0) && (h % 4 == 0)) {
                const qsizetype stride = ((qsizetype(w) + 31) / 32) * 4;
                if (qsizetype(offBits) + stride * h <= bytes.size()) {
                    const uchar g0 = uchar(255 - qGray(b[56], b[55], b[54]));
                    const uchar g1 = uchar(255 - qGray(b[60], b[59], b[58]));
                    if ((g0 == 255 && g1 == 0) || (g0 == 0 && g1 == 255)) {
                        static constexpr uchar pop4[16] = {0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4};
                        static constexpr uchar lut17[17] = {
                            0, 15, 31, 47, 63, 79, 95, 111, 127, 143, 159, 175, 191, 207, 223, 239, 255
                        };
                        const uchar xorMask = g0 == 255 ? 0xff : 0x00;
                        const int sw = w / 4, sh = h / 4;
                        const int pairs = sw / 2;
                        const uchar* px = b + offBits;
                        big = QSize(w, h);
                        cover = QImage(sw, sh, QImage::Format_Grayscale8);
                        for (int y = 0; y < sh; ++y) {
                            const uchar* r0 = px + qsizetype(h - 1 - (y * 4)) * stride;
                            const uchar* r1 = r0 - stride;
                            const uchar* r2 = r1 - stride;
                            const uchar* r3 = r2 - stride;
                            uchar* dst = cover.scanLine(y);
                            for (int i = 0; i < pairs; ++i) {
                                const uchar b0 = r0[i] ^ xorMask, b1 = r1[i] ^ xorMask;
                                const uchar b2 = r2[i] ^ xorMask, b3 = r3[i] ^ xorMask;
                                dst[2 * i]     = lut17[pop4[b0 >> 4]  + pop4[b1 >> 4]  + pop4[b2 >> 4]  + pop4[b3 >> 4]];
                                dst[2 * i + 1] = lut17[pop4[b0 & 15]  + pop4[b1 & 15]  + pop4[b2 & 15]  + pop4[b3 & 15]];
                            }
                            if (sw & 1) {
                                const int i = pairs;
                                const uchar b0 = r0[i] ^ xorMask, b1 = r1[i] ^ xorMask;
                                const uchar b2 = r2[i] ^ xorMask, b3 = r3[i] ^ xorMask;
                                dst[sw - 1] = lut17[pop4[b0 >> 4] + pop4[b1 >> 4] + pop4[b2 >> 4] + pop4[b3 >> 4]];
                            }
                        }
                        alreadyDownscaled = true;
                    }
                }
            }
        }
        if (!alreadyDownscaled) {
            QImage raw = decodeRawData(plane, bytes);
            if (raw.isNull()) return {};
            const int w = raw.width(), h = raw.height();
            big = raw.size() * upscale;
            if (raw.format() == QImage::Format_Mono) {
                const uchar g0 = uchar(255 - qGray(raw.color(0)));
                const uchar g1 = uchar(255 - qGray(raw.color(1)));
                cover = QImage(w, h, QImage::Format_Grayscale8);
                const int fullBytes = w >> 3;
                for (int y = 0; y < h; ++y) {
                    const uchar* src = raw.constScanLine(y);
                    uchar* dst = cover.scanLine(y);
                    for (int i = 0; i < fullBytes; ++i) {
                        const uchar bv = src[i];
                        dst[0] = (bv & 0x80) ? g1 : g0;
                        dst[1] = (bv & 0x40) ? g1 : g0;
                        dst[2] = (bv & 0x20) ? g1 : g0;
                        dst[3] = (bv & 0x10) ? g1 : g0;
                        dst[4] = (bv & 0x08) ? g1 : g0;
                        dst[5] = (bv & 0x04) ? g1 : g0;
                        dst[6] = (bv & 0x02) ? g1 : g0;
                        dst[7] = (bv & 0x01) ? g1 : g0;
                        dst += 8;
                    }
                    for (int x = fullBytes << 3; x < w; ++x)
                        *dst++ = (src[x >> 3] & (0x80 >> (x & 7))) ? g1 : g0;
                }
            } else {
                cover = raw.convertToFormat(QImage::Format_Grayscale8);
                cover.invertPixels();
            }
        }
    }
    if (!alreadyDownscaled) {
        if (upscale > 1)
            cover = cover.scaled(big, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        cover = cover.scaled(big / blocks, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    cover = cover.scaled(big, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                .convertToFormat(QImage::Format_Grayscale8);
    static constexpr auto contrastLut = [] {
        std::array<QRgb, 256> lut{};
        for (int i = 0; i < 256; ++i) {
            const int c = std::clamp((i - 128) * 3 + 128, 0, 255);
            lut[i] = qRgb(c, c, c);
        }
        return lut;
    }();
    QImage rgb(cover.size(), QImage::Format_RGB32);
    const int cw = cover.width(), ch = cover.height();
    for (int y = 0; y < ch; ++y) {
        const uchar* src = cover.constScanLine(y);
        auto* dst = reinterpret_cast<QRgb*>(rgb.scanLine(y));
        for (int x = 0; x < cw; ++x) dst[x] = contrastLut[src[x]];
    }
    return rgb;
}

QImage scaleCoverage(const QImage& soft, QSize size) {
    if (soft.isNull()) return {};
    if (size.width() <= soft.width() && size.height() <= soft.height())
        return soft.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return soft.convertToFormat(QImage::Format_Grayscale8)
        .scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
        .convertToFormat(QImage::Format_Grayscale8);
}

QImage buildOutlineImage(const QImage& soft, QSize size) {
    const QImage cover = scaleCoverage(soft, size);
    if (cover.isNull()) return {};
    static constexpr auto whiteLut = [] {
        std::array<QRgb, 256> lut{};
        for (int i = 0; i < 256; ++i) lut[i] = qRgba(i, i, i, i);
        return lut;
    }();
    QImage white(size, QImage::Format_ARGB32_Premultiplied);
    if (cover.format() == QImage::Format_RGB32) {
        for (int y = 0; y < size.height(); ++y) {
            const auto* in = reinterpret_cast<const QRgb*>(cover.constScanLine(y));
            auto* out = reinterpret_cast<QRgb*>(white.scanLine(y));
            for (int x = 0; x < size.width(); ++x) out[x] = whiteLut[in[x] & 0xffu];
        }
    } else {
        for (int y = 0; y < size.height(); ++y) {
            const uchar* in = cover.constScanLine(y);
            auto* out = reinterpret_cast<QRgb*>(white.scanLine(y));
            for (int x = 0; x < size.width(); ++x) out[x] = whiteLut[in[x]];
        }
    }
    return white;
}

QImage buildPaintingImage(const QImage& source, QSize size, const QImage& cachedOutline, const QImage& soft) {
    if (source.isNull()) return {};
    QImage scaled = source.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (scaled.format() != QImage::Format_RGB32) scaled = scaled.convertToFormat(QImage::Format_RGB32);
    QImage cover;
    const QImage* maskImg = nullptr;
    if (!cachedOutline.isNull()) {
        maskImg = &cachedOutline;
    } else if (!soft.isNull()) {
        cover = scaleCoverage(soft, size);
        if (!cover.isNull()) maskImg = &cover;
    }
    if (maskImg) {
        if (maskImg->format() == QImage::Format_Grayscale8) {
            for (int y = 0; y < size.height(); ++y) {
                const uchar* in = maskImg->constScanLine(y);
                auto* line = reinterpret_cast<QRgb*>(scaled.scanLine(y));
                for (int x = 0; x < size.width(); ++x) {
                    const int k = in[x];
                    if (k == 255) continue;
                    if (k == 0) { line[x] = 0xffffffffu; continue; }
                    auto ink = [k](int c) { return 255 - (255 - c) * k / 255; };
                    line[x] = qRgb(ink(qRed(line[x])), ink(qGreen(line[x])), ink(qBlue(line[x])));
                }
            }
        } else {
            for (int y = 0; y < size.height(); ++y) {
                const auto* in = reinterpret_cast<const QRgb*>(maskImg->constScanLine(y));
                auto* line = reinterpret_cast<QRgb*>(scaled.scanLine(y));
                for (int x = 0; x < size.width(); ++x) {
                    const int k = in[x] & 0xff;
                    if (k == 255) continue;
                    if (k == 0) { line[x] = 0xffffffffu; continue; }
                    auto ink = [k](int c) { return 255 - (255 - c) * k / 255; };
                    line[x] = qRgb(ink(qRed(line[x])), ink(qGreen(line[x])), ink(qBlue(line[x])));
                }
            }
        }
    }
    return scaled;
}

QImage buildPortraitImage(const QImage& drawing, const QImage& maskIn, const QImage& auraIn, bool wholeBody) {
    if (drawing.isNull()) return {};
    if (wholeBody) {
        QImage cut = drawing.convertToFormat(QImage::Format_ARGB32);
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
        return inked.isEmpty() ? QImage{} : cut.copy(inked);
    }
    bool colour = false;
    for (int y = 0; y < drawing.height() && !colour; ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(drawing.constScanLine(y));
        for (int x = 0; x < drawing.width(); ++x)
            if (qRed(line[x]) != qGreen(line[x]) || qGreen(line[x]) != qBlue(line[x])) { colour = true; break; }
    }
    if (!colour) return {};
    auto fitPlane = [&](const QImage& raw) -> QImage {
        if (raw.isNull()) return {};
        if (raw.format() == QImage::Format_Mono && raw.size() == drawing.size()) return raw;
        QImage rgb = raw.format() == QImage::Format_RGB32 ? raw : raw.convertToFormat(QImage::Format_RGB32);
        return rgb.size() == drawing.size() ? rgb : rgb.scaled(drawing.size());
    };
    const QImage mask = fitPlane(maskIn), aura = fitPlane(auraIn);
    const bool mMono = !mask.isNull() && mask.format() == QImage::Format_Mono;
    const bool aMono = !aura.isNull() && aura.format() == QImage::Format_Mono;
    const bool mBit0 = mMono && qGray(mask.color(0)) < 128, mBit1 = mMono && qGray(mask.color(1)) < 128;
    const bool aBit0 = aMono && qGray(aura.color(0)) < 128, aBit1 = aMono && qGray(aura.color(1)) < 128;
    QImage cut(drawing.size(), QImage::Format_ARGB32);
    int minX = drawing.width(), minY = drawing.height(), maxX = -1, maxY = -1;
    const int w = drawing.width(), h = drawing.height();
    for (int y = 0; y < h; ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(drawing.constScanLine(y));
        const uchar* mb = mMono ? mask.constScanLine(y) : nullptr;
        const uchar* ab = aMono ? aura.constScanLine(y) : nullptr;
        const auto* m = (!mask.isNull() && !mMono) ? reinterpret_cast<const QRgb*>(mask.constScanLine(y)) : nullptr;
        const auto* a = (!aura.isNull() && !aMono) ? reinterpret_cast<const QRgb*>(aura.constScanLine(y)) : nullptr;
        auto* target = reinterpret_cast<QRgb*>(cut.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const bool inM = mMono ? ((mb[x >> 3] & (0x80 >> (x & 7))) ? mBit1 : mBit0) : (m && qGray(m[x]) < 128);
            const bool inA = aMono ? ((ab[x >> 3] & (0x80 >> (x & 7))) ? aBit1 : aBit0) : (a && qGray(a[x]) < 128);
            const bool inside = inM || inA || (mask.isNull() && aura.isNull() && qGray(line[x]) < 250);
            target[x] = inside ? (line[x] | 0xff000000u) : 0;
            if (inside) {
                if (x < minX) minX = x;
                if (x > maxX) maxX = x;
                if (y < minY) minY = y;
                if (y > maxY) maxY = y;
            }
        }
    }
    if (maxX < minX || maxY < minY) return {};
    return cut.copy(QRect(minX, minY, maxX - minX + 1, maxY - minY + 1));
}

QImage buildBackdropTile(const QImage& detail, QRect srcRect, QSize physSize) {
    QImage tile(physSize, QImage::Format_RGB32);
    QPainter p(&tile);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(QRect(QPoint(0, 0), physSize), detail, srcRect);
    p.end();
    return tile;
}

template <class Fn>
void runParallel(size_t count, Fn&& fn) {
    if (count == 0) return;
    if (count == 1) { fn(0); return; }
    const unsigned hw = std::clamp<unsigned>(std::thread::hardware_concurrency(), 1u, 8u);
    const size_t workers = std::min<size_t>(count, hw);
    if (workers <= 1) {
        for (size_t i = 0; i < count; ++i) fn(i);
        return;
    }
    std::atomic<size_t> next{0};
    auto worker = [&] {
        for (;;) {
            const size_t i = next.fetch_add(1, std::memory_order_relaxed);
            if (i >= count) break;
            fn(i);
        }
    };
    std::vector<std::thread> pool;
    pool.reserve(workers - 1);
    for (size_t t = 1; t < workers; ++t) pool.emplace_back(worker);
    worker();
    for (auto& th : pool) th.join();
}

QString softMaskKey(const QString& plane, int upscale) {
    return upscale == 1 ? plane : (plane + u'*' + QString::number(upscale));
}
QString outlineKeyFor(const QString& plane, QSize size) {
    return plane + u'@' + QString::number(size.width()) + u'x' + QString::number(size.height());
}
QString paintingKeyFor(const QString& name, const QString& edge, QSize size) {
    return name + u'|' + edge + u'@' + QString::number(size.width()) + u'x' + QString::number(size.height());
}
QString backdropKeyFor(const QString& name, QRect srcRect, QSize physSize) {
    return QStringLiteral("bg|") + name + u'|' +
           QString::number(srcRect.x()) + u',' + QString::number(srcRect.y()) + u',' +
           QString::number(srcRect.width()) + u',' + QString::number(srcRect.height()) + u'@' +
           QString::number(physSize.width()) + u'x' + QString::number(physSize.height());
}
QRect backdropCrop(const ArtPose& pose, QRect target, classic_panel::Camera camera) {
    const int delta = camera.fixedY - classic_panel::rounded(camera.fixedY / camera.zoom);
    const int width = classic_panel::rounded(target.width() / camera.zoom);
    const int height = classic_panel::rounded(target.height() / camera.zoom);
    const auto sx = [&](int x) { return classic_panel::rounded(double(x) * pose.size.width / target.width()); };
    const auto sy = [&](int y) { return classic_panel::rounded(double(y) * pose.size.height / target.height()); };
    return QRect(0, sy(-delta), sx(width), sy(height - delta) - sy(-delta));
}
} // namespace

QImage ClassicArt::loadRaw(const QString& name) const {
    const auto custom = customBlobs().constFind(name);
    const QByteArray blob = custom != customBlobs().cend() ? *custom : QByteArray{};
    return decodeRawData(name, rawResourceBytes(name, blob));
}

const QImage* ClassicArt::image(const QString& name) {
    if (name.isEmpty()) return nullptr;
    if (auto cached = images_.object(name)) return cached;
    const auto custom = customBlobs().constFind(name);
    QImage bitmap = decodeRgb32(name, custom != customBlobs().cend() ? *custom : QByteArray{});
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
        const QImage* icon = image(pack.icon);
        if (!icon) return nullptr;
        out = buildPortraitImage(*icon, {}, {}, true);
        return out.isNull() ? nullptr : &out;
    }
    const ArtPose& face = pack.faces[index];
    const bool detail = !face.drawingHD.isEmpty();
    const QImage* drawing = image(detail ? face.drawingHD : face.drawing);
    if (!drawing) return nullptr;
    auto loadMask = [&](const QString& hd, const QString& base) -> QImage {
        const QString name = detail && !hd.isEmpty() ? hd : base;
        if (name.isEmpty()) return {};
        if (const QImage* cached = images_.object(name)) return *cached;
        return loadRaw(name);
    };
    out = buildPortraitImage(*drawing, loadMask(face.maskHD, face.mask), loadMask(face.auraHD, face.aura), false);
    return out.isNull() ? nullptr : &out;
}

const QImage* ClassicArt::softMask(const QString& plane, int upscale) {
    const QString key = softMaskKey(plane, upscale);
    if (auto cached = masks_.object(key)) return cached;
    const QImage* existing = images_.object(plane);
    const auto custom = customBlobs().constFind(plane);
    QImage rgb = buildSoftMask(plane, custom != customBlobs().cend() ? *custom : QByteArray{},
                               existing ? *existing : QImage{}, upscale);
    if (rgb.isNull()) return nullptr;
    const int cost = int(rgb.sizeInBytes() / 1024) + 1;
    if (!masks_.insert(key, new QImage(std::move(rgb)), cost)) return nullptr;
    return masks_.object(key);
}

const QImage* ClassicArt::outline(const QString& plane, int upscale, QSize size) {
    const QString key = outlineKeyFor(plane, size);
    if (auto cached = sprites_.object(key)) return cached;
    const QImage* soft = softMask(plane, upscale);
    if (!soft) return nullptr;
    QImage white = buildOutlineImage(*soft, size);
    if (white.isNull()) return nullptr;
    const int cost = int(white.sizeInBytes() / 1024) + 1;
    if (!sprites_.insert(key, new QImage(std::move(white)), cost)) return nullptr;
    return sprites_.object(key);
}

const QImage* ClassicArt::painting(const QString& name, QSize size, const QString& edge, int upscale) {
    const QString key = paintingKeyFor(name, edge, size);
    if (auto cached = sprites_.object(key)) return cached;
    const QImage* source = image(name);
    if (!source) return nullptr;
    QImage cachedOutline, soft;
    if (!edge.isEmpty()) {
        if (const QImage* o = sprites_.object(outlineKeyFor(edge, size))) {
            cachedOutline = *o;
        } else if (const QImage* s = softMask(edge, upscale)) {
            soft = *s;
        }
    }
    QImage scaled = buildPaintingImage(*source, size, cachedOutline, soft);
    if (scaled.isNull()) return nullptr;
    const int cost = int(scaled.sizeInBytes() / 1024) + 1;
    if (!sprites_.insert(key, new QImage(std::move(scaled)), cost)) return nullptr;
    return sprites_.object(key);
}

void ClassicArt::prepare(const Prefetch& batch) {
    // Collect unique missing resources on the main thread (QCache is not thread-safe).
    struct ImgJob { QString name; QByteArray blob; QImage out; };
    struct MaskJob { QString key, plane; int upscale; QByteArray blob; QImage existing; QImage out; };
    struct PortraitJob {
        QString avatar, drawName, maskName, auraName;
        QByteArray maskBlob, auraBlob;
        QImage drawing, existingMask, existingAura, out;
        bool wholeBody{};
    };
    struct PaintingJob { QString key, drawName, outlineKey, maskKey; QSize size; QImage source, outlineImg, soft, out; };
    struct OutlineJob { QString key, maskKey; QSize size; QImage soft, out; std::vector<size_t> dependents; };
    struct BackdropJob { QString key, name; QRect crop; classic_panel::Dimensions baseSize; QSize physSize; QImage detail, out; };

    QSet<QString> seenImg, seenMask, seenPainting, seenBackdrop, seenPortrait;
    QHash<QString, size_t> outlineIndex;
    std::vector<ImgJob> imgJobs;
    std::vector<MaskJob> maskJobs;
    std::vector<PortraitJob> portraitJobs;
    std::vector<OutlineJob> outlineJobs;
    std::vector<BackdropJob> backdropJobs;
    std::vector<PaintingJob> paintingJobs;

    auto blobOf = [](const QString& name) -> QByteArray {
        const auto it = customBlobs().constFind(name);
        return it != customBlobs().cend() ? *it : QByteArray{};
    };
    auto needImage = [&](const QString& name) {
        if (name.isEmpty() || seenImg.contains(name) || images_.contains(name)) return;
        seenImg.insert(name);
        imgJobs.push_back({name, blobOf(name), {}});
    };
    auto needMask = [&](const QString& plane, int upscale) {
        if (plane.isEmpty()) return;
        const QString key = softMaskKey(plane, upscale);
        if (seenMask.contains(key) || masks_.contains(key)) return;
        seenMask.insert(key);
        const QImage* existing = images_.object(plane);
        maskJobs.push_back({key, plane, upscale, blobOf(plane), existing ? *existing : QImage{}, {}});
    };
    auto needOutline = [&](const QString& plane, int upscale, QSize size) {
        if (plane.isEmpty()) return;
        const QString key = outlineKeyFor(plane, size);
        if (outlineIndex.contains(key) || sprites_.contains(key)) return;
        outlineIndex.insert(key, outlineJobs.size());
        needMask(plane, upscale);
        outlineJobs.push_back({key, softMaskKey(plane, upscale), size, {}, {}, {}});
    };

    for (const QString& avatar : batch.portraits) {
        if (seenPortrait.contains(avatar) || portraits_.contains(avatar)) continue;
        const ArtPack* pack = avatarPack(avatar);
        if (!pack) continue;
        seenPortrait.insert(avatar);
        const int idx = neutral(pack->faces, -1);
        if (idx < 0) {
            if (pack->icon.isEmpty()) continue;
            needImage(pack->icon);
            portraitJobs.push_back({avatar, pack->icon, {}, {}, {}, {}, {}, {}, {}, {}, true});
        } else {
            const ArtPose& face = pack->faces[idx];
            const bool detail = !face.drawingHD.isEmpty();
            const QString drawName = detail ? face.drawingHD : face.drawing;
            if (drawName.isEmpty()) continue;
            needImage(drawName);
            const QString mName = detail && !face.maskHD.isEmpty() ? face.maskHD : face.mask;
            const QString aName = detail && !face.auraHD.isEmpty() ? face.auraHD : face.aura;
            const QImage* em = mName.isEmpty() ? nullptr : images_.object(mName);
            const QImage* ea = aName.isEmpty() ? nullptr : images_.object(aName);
            portraitJobs.push_back({avatar, drawName, mName, aName,
                                    em ? QByteArray{} : blobOf(mName),
                                    ea ? QByteArray{} : blobOf(aName),
                                    {}, em ? *em : QImage{}, ea ? *ea : QImage{}, {}, false});
        }
    }

    for (const auto& bg : batch.backdrops) {
        auto it = packs_.find(bg.name);
        if (it == packs_.end() || it->second.bodies.isEmpty() || bg.target.isEmpty() || bg.camera.zoom <= 0) continue;
        const auto& pose = it->second.bodies.front();
        if (pose.drawingHD.isEmpty() || bg.physicalSize.isEmpty() ||
            bg.physicalSize.width() > 4096 || bg.physicalSize.height() > 4096) continue;
        const QRect crop = backdropCrop(pose, bg.target, bg.camera);
        if (crop.isEmpty()) continue;
        needImage(pose.drawingHD);
        const QString bkey = pose.drawingHD + u'|' + QString::number(crop.x()) + u',' + QString::number(crop.y()) +
                             u',' + QString::number(crop.width()) + u',' + QString::number(crop.height()) +
                             u'@' + QString::number(bg.physicalSize.width()) + u'x' + QString::number(bg.physicalSize.height());
        if (seenBackdrop.contains(bkey)) continue;
        seenBackdrop.insert(bkey);
        backdropJobs.push_back({{}, pose.drawingHD, crop, pose.size, bg.physicalSize, {}, {}});
    }

    for (const auto& entry : batch.actors) {
        const auto& actor = entry.actor;
        if (!actor.pack || actor.body < 0) continue;
        const auto& torso = actor.pack->bodies[actor.body];
        const auto* head = actor.face < 0 ? nullptr : &actor.pack->faces[actor.face];
        QRect bodyRect = qrect(entry.target), headRect = bodyRect;
        if (head) {
            const auto parts = classic_panel::bodyBox(head->size, torso.size,
                                                      torso.cx + head->dx - head->cx,
                                                      torso.cy + head->dy - head->cy, entry.target);
            headRect = qrect(parts.head);
            bodyRect = qrect(parts.torso);
        } else {
            bodyRect = qrect(classic_panel::bodyBox(torso.size, entry.target));
        }
        const QTransform scaleXf = QTransform::fromScale(entry.dpr, entry.dpr);
        auto pixels = [&](QRect dest) { return scaleXf.mapRect(QRectF(dest)).size().toSize(); };
        auto painted = [&](const ArtPose& pose, QRect dest) {
            const QSize sz = pixels(dest);
            return !pose.drawingHD.isEmpty() && sz.width() <= 4096 && sz.height() <= 4096;
        };
        if (!painted(torso, bodyRect) || (head && !painted(*head, headRect))) continue;
        auto addAura = [&](QRect dest, const QString& base, const QString& detail) {
            if (base.isEmpty() && detail.isEmpty()) return;
            const bool fine = !detail.isEmpty();
            needOutline(fine ? detail : base, fine ? 1 : 4, pixels(dest));
        };
        addAura(bodyRect, torso.aura, torso.auraHD);
        if (head) addAura(headRect, head->aura, head->auraHD);
        auto addPose = [&](const ArtPose& pose, QRect dest, bool useMask) {
            const QSize sz = pixels(dest);
            if (useMask) addAura(dest, pose.mask, pose.maskHD);
            const bool fine = !pose.maskHD.isEmpty();
            const QString& edge = fine ? pose.maskHD : pose.mask;
            const int upscale = fine ? 1 : 4;
            const QString pkey = paintingKeyFor(pose.drawingHD, edge, sz);
            if (seenPainting.contains(pkey) || sprites_.contains(pkey)) return;
            seenPainting.insert(pkey);
            needImage(pose.drawingHD);
            const QString okey = edge.isEmpty() ? QString{} : outlineKeyFor(edge, sz);
            const QString mkey = edge.isEmpty() ? QString{} : softMaskKey(edge, upscale);
            if (!edge.isEmpty() && !sprites_.contains(okey) && !outlineIndex.contains(okey))
                needMask(edge, upscale);
            paintingJobs.push_back({pkey, pose.drawingHD, okey, mkey, sz, {}, {}, {}, {}});
        };
        if (!head) addPose(torso, bodyRect, false);
        else {
            const int flags = actor.pack->flags;
            if (flags & 4) addPose(torso, bodyRect, flags & 2);
            addPose(*head, headRect, flags & 1);
            if (!(flags & 4)) addPose(torso, bodyRect, flags & 2);
        }
    }

    if (imgJobs.empty() && maskJobs.empty() && portraitJobs.empty() &&
        outlineJobs.empty() && backdropJobs.empty() && paintingJobs.empty())
        return;

    // Wave 1: decode raw images and build pre-softened coverage masks in parallel.
    const size_t nImg = imgJobs.size(), nMask = maskJobs.size();
    runParallel(nImg + nMask, [&](size_t idx) {
        if (idx < nImg) {
            imgJobs[idx].out = decodeRgb32(imgJobs[idx].name, imgJobs[idx].blob);
        } else {
            auto& j = maskJobs[idx - nImg];
            j.out = buildSoftMask(j.plane, j.blob, j.existing, j.upscale);
        }
    });
    // Keep shallow QImage handles locally across waves so QCache size limits
    // can never evict an input needed by Wave 2.
    QHash<QString, QImage> waveImages, waveMasks;
    waveImages.reserve(int(nImg));
    waveMasks.reserve(int(nMask));
    for (auto& j : imgJobs) {
        if (!j.out.isNull()) {
            waveImages.insert(j.name, j.out);
            const int cost = int(j.out.sizeInBytes() / 1024) + 1;
            images_.insert(j.name, new QImage(j.out), cost);
        }
    }
    for (auto& j : maskJobs) {
        if (!j.out.isNull()) {
            waveMasks.insert(j.key, j.out);
            const int cost = int(j.out.sizeInBytes() / 1024) + 1;
            masks_.insert(j.key, new QImage(j.out), cost);
        }
    }
    auto findImage = [&](const QString& key) -> QImage {
        if (auto it = waveImages.constFind(key); it != waveImages.cend()) return *it;
        if (const QImage* p = images_.object(key)) return *p;
        return {};
    };
    auto findMask = [&](const QString& key) -> QImage {
        if (auto it = waveMasks.constFind(key); it != waveMasks.cend()) return *it;
        if (const QImage* p = masks_.object(key)) return *p;
        return {};
    };

    // Wave 2: build portraits, outlines (+ any painting sharing that outline while
    // hot in cache), independent paintings, and scaled backdrop tiles in parallel.
    for (auto& j : portraitJobs) j.drawing = findImage(j.drawName);
    for (auto& j : outlineJobs) j.soft = findMask(j.maskKey);
    std::vector<size_t> independentPaintings;
    independentPaintings.reserve(paintingJobs.size());
    for (size_t i = 0; i < paintingJobs.size(); ++i) {
        auto& j = paintingJobs[i];
        j.source = findImage(j.drawName);
        if (!j.outlineKey.isEmpty()) {
            if (auto it = outlineIndex.constFind(j.outlineKey); it != outlineIndex.cend()) {
                outlineJobs[*it].dependents.push_back(i);
                continue;
            }
            if (const QImage* o = sprites_.object(j.outlineKey)) j.outlineImg = *o;
            else j.soft = findMask(j.maskKey);
        }
        independentPaintings.push_back(i);
    }
    std::vector<BackdropJob> activeBackdrops;
    activeBackdrops.reserve(backdropJobs.size());
    for (auto& j : backdropJobs) {
        const QImage d = findImage(j.name);
        if (d.isNull()) continue;
        const int scale = d.width() / j.baseSize.width;
        if (scale <= 1 || d.width() != scale * j.baseSize.width || d.height() != scale * j.baseSize.height) continue;
        const QRect srcRect(j.crop.x() * scale, j.crop.y() * scale, j.crop.width() * scale, j.crop.height() * scale);
        j.key = backdropKeyFor(j.name, srcRect, j.physSize);
        if (sprites_.contains(j.key)) continue;
        j.crop = srcRect;
        j.detail = d;
        activeBackdrops.push_back(std::move(j));
    }
    const size_t nPort = portraitJobs.size(), nOut = outlineJobs.size(),
                 nInd = independentPaintings.size(), nBg = activeBackdrops.size();
    runParallel(nPort + nOut + nInd + nBg, [&](size_t idx) {
        if (idx < nPort) {
            auto& j = portraitJobs[idx];
            if (j.drawing.isNull()) return;
            if (j.wholeBody) {
                j.out = buildPortraitImage(j.drawing, {}, {}, true);
            } else {
                QImage m = !j.existingMask.isNull() ? j.existingMask
                         : (j.maskName.isEmpty() ? QImage{} : decodeRawData(j.maskName, rawResourceBytes(j.maskName, j.maskBlob)));
                QImage a = !j.existingAura.isNull() ? j.existingAura
                         : (j.auraName.isEmpty() ? QImage{} : decodeRawData(j.auraName, rawResourceBytes(j.auraName, j.auraBlob)));
                j.out = buildPortraitImage(j.drawing, m, a, false);
            }
        } else if (idx < nPort + nOut) {
            auto& j = outlineJobs[idx - nPort];
            j.out = buildOutlineImage(j.soft, j.size);
            if (!j.out.isNull()) {
                for (size_t pi : j.dependents) {
                    auto& pj = paintingJobs[pi];
                    pj.out = buildPaintingImage(pj.source, pj.size, j.out, {});
                }
            }
        } else if (idx < nPort + nOut + nInd) {
            auto& pj = paintingJobs[independentPaintings[idx - nPort - nOut]];
            if (!pj.outlineKey.isEmpty() && pj.outlineImg.isNull() && pj.soft.isNull()) return;
            pj.out = buildPaintingImage(pj.source, pj.size, pj.outlineImg, pj.soft);
        } else {
            auto& j = activeBackdrops[idx - nPort - nOut - nInd];
            j.out = buildBackdropTile(j.detail, j.crop, j.physSize);
        }
    });
    for (auto& j : portraitJobs) portraits_[j.avatar] = std::move(j.out);
    for (auto& j : outlineJobs) {
        if (!j.out.isNull()) {
            const int cost = int(j.out.sizeInBytes() / 1024) + 1;
            sprites_.insert(j.key, new QImage(std::move(j.out)), cost);
        }
    }
    for (auto& j : paintingJobs) {
        if (!j.out.isNull()) {
            const int cost = int(j.out.sizeInBytes() / 1024) + 1;
            sprites_.insert(j.key, new QImage(std::move(j.out)), cost);
        }
    }
    for (auto& j : activeBackdrops) {
        if (!j.out.isNull()) {
            const int cost = int(j.out.sizeInBytes() / 1024) + 1;
            sprites_.insert(j.key, new QImage(std::move(j.out)), cost);
        }
    }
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
    const QTransform xform = painter.deviceTransform();
    const bool axisAligned = xform.type() <= QTransform::TxScale && xform.m11() > 0 && xform.m22() > 0;
    auto isExact1to1 = [&](QRect dest, QSize imgSize) {
        if (!axisAligned) return false;
        const QRectF phys = xform.mapRect(QRectF(dest));
        return qFuzzyCompare(phys.width(), qreal(imgSize.width())) &&
               qFuzzyCompare(phys.height(), qreal(imgSize.height())) &&
               qFuzzyCompare(phys.x(), std::round(phys.x())) &&
               qFuzzyCompare(phys.y(), std::round(phys.y()));
    };
    auto cover = [&](QRect dest, const QString& base, const QString& detail) {
        if (base.isEmpty() && detail.isEmpty()) return;
        const bool fine = !detail.isEmpty();
        if (const auto* white = outline(fine ? detail : base, fine ? 1 : 4, pixels(dest))) {
            painter.setRenderHint(QPainter::SmoothPixmapTransform, !isExact1to1(dest, white->size()));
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
            painter.setRenderHint(QPainter::SmoothPixmapTransform, !isExact1to1(dest, art->size()));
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
    const QRect crop = backdropCrop(pose, target, camera);
    if (crop.isEmpty()) return;
    if (!pose.drawingHD.isEmpty()) {
        if (const auto* detail=image(pose.drawingHD)) {
            const int scale=detail->width()/pose.size.width;
            if (scale>1 && detail->width()==scale*pose.size.width && detail->height()==scale*pose.size.height) {
                const QRect srcRect(crop.x()*scale,crop.y()*scale,crop.width()*scale,crop.height()*scale);
                const QTransform xform = painter.deviceTransform();
                const QRectF physF = xform.mapRect(QRectF(target));
                const QSize physSize = physF.size().toSize();
                const bool exactPhys = xform.type() <= QTransform::TxScale && xform.m11() > 0 && xform.m22() > 0 &&
                                       physSize.width() > 0 && physSize.height() > 0 &&
                                       physSize.width() <= 4096 && physSize.height() <= 4096 &&
                                       qFuzzyCompare(physF.width(), qreal(physSize.width())) &&
                                       qFuzzyCompare(physF.height(), qreal(physSize.height())) &&
                                       qFuzzyCompare(physF.x(), std::round(physF.x())) &&
                                       qFuzzyCompare(physF.y(), std::round(physF.y()));
                if (exactPhys) {
                    const QString key = backdropKeyFor(pose.drawingHD, srcRect, physSize);
                    const QImage* cached = sprites_.object(key);
                    if (!cached) {
                        QImage tile = buildBackdropTile(*detail, srcRect, physSize);
                        const int cost = int(tile.sizeInBytes() / 1024) + 1;
                        if (sprites_.insert(key, new QImage(std::move(tile)), cost)) cached = sprites_.object(key);
                    }
                    if (cached) {
                        painter.save();
                        painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
                        painter.drawImage(target, *cached);
                        painter.restore();
                        return;
                    }
                }
                painter.save();
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                painter.drawImage(target,*detail,srcRect);
                painter.restore();
                return;
            }
        }
    }
    if (const auto* base=image(pose.drawing)) painter.drawImage(target,*base,crop);
}
