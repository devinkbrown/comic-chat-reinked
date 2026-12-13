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
#include <limits>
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
        const auto* b = reinterpret_cast<const uchar*>(data.constData());
        if (data.size() >= 3 && b[0] == 0xff && b[1] == 0xd8 && b[2] == 0xff) {
            if (QImage img = QImage::fromData(data, "JPG"); !img.isNull()) return img;
        } else if (data.size() >= 2 && b[0] == 'B' && b[1] == 'M') {
            if (QImage img = QImage::fromData(data, "BMP"); !img.isNull()) return img;
        }
        return QImage::fromData(data);
    }
    if (name.isEmpty()) return {};
    return QImage(QStringLiteral(":/classic/") + name);
}

QImage decodeRgb32(const QString& name, const QByteArray& customBlob) {
    QImage raw = decodeRawData(name, rawResourceBytes(name, customBlob));
    if (raw.isNull()) return {};
    return raw.format() == QImage::Format_RGB32 ? std::move(raw) : raw.convertToFormat(QImage::Format_RGB32);
}

constexpr int32_t maxDim = 65536; // art_import max: 8192 base * 8x detail

qsizetype rgb32KiB(qint64 w, qint64 h) {
    if (w <= 0 || h <= 0) return 1;
    return qsizetype((w * h * 4) / 1024 + 1);
}
qsizetype gray8KiB(qint64 w, qint64 h) {
    if (w <= 0 || h <= 0) return 1;
    return qsizetype((w * h) / 1024 + 1);
}
qsizetype rgb32KiB(QSize sz) {
    return rgb32KiB(sz.width(), sz.height());
}

QSize peekImageSize(const uchar* data, qsizetype len) {
    if (!data || len < 26) return {};
    if (data[0] == 'B' && data[1] == 'M') {
        const int32_t w = readLES32(data + 18);
        const int32_t h = readLES32(data + 22);
        if (w < 1 || w > maxDim || h == 0 || h < -maxDim || h > maxDim) return {};
        return QSize(w, h < 0 ? -h : h);
    }
    if (data[0] == 0xff && data[1] == 0xd8) {
        qsizetype i = 2;
        while (i + 3 < len) {
            while (i < len && data[i] != 0xff) ++i;
            while (i < len && data[i] == 0xff) ++i;
            if (i >= len) break;
            const uchar marker = data[i++];
            if (marker == 0xd9 || marker == 0xda) break;
            if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) continue;
            if (i + 1 >= len) break;
            const qsizetype segLen = (qsizetype(data[i]) << 8) | data[i + 1];
            if (segLen < 2 || i + segLen > len) break;
            if ((marker >= 0xc0 && marker <= 0xc3) || (marker >= 0xc5 && marker <= 0xc7) ||
                (marker >= 0xc9 && marker <= 0xcb) || (marker >= 0xcd && marker <= 0xcf)) {
                if (segLen >= 7) {
                    const int h = (int(data[i + 3]) << 8) | data[i + 4];
                    const int w = (int(data[i + 5]) << 8) | data[i + 6];
                    if (w > 0 && h > 0) return QSize(w, h);
                }
                break;
            }
            i += segLen;
        }
    }
    return {};
}

QImage buildSoftMask(const QString& plane, const QByteArray& customBlob, const QImage& existingRgb32,
                     int upscale, qsizetype maxResultKiB = 0) {
    if (upscale < 1) return {};
    auto exceedsLimit = [&](qint64 w, qint64 h) {
        if (w <= 0 || h <= 0) return true;
        const qint64 bw = w * upscale, bh = h * upscale;
        if (bw <= 0 || bh <= 0 || bw > std::numeric_limits<int>::max() || bh > std::numeric_limits<int>::max())
            return true;
        return maxResultKiB > 0 && gray8KiB(bw, bh) > maxResultKiB;
    };
    QImage cover;
    QSize big;
    bool alreadyDownscaled = false;
    const int blocks = upscale > 1 ? 5 : 4;
    if (!existingRgb32.isNull()) {
        if (exceedsLimit(existingRgb32.width(), existingRgb32.height())) return {};
        cover = existingRgb32.convertToFormat(QImage::Format_Grayscale8);
        if (cover.isNull()) return {};
        cover.invertPixels();
        if (cover.isNull()) return {};
        big = cover.size() * upscale;
    } else {
        const QByteArray bytes = rawResourceBytes(plane, customBlob);
        if (maxResultKiB > 0 && !bytes.isEmpty()) {
            const QSize peeked = peekImageSize(reinterpret_cast<const uchar*>(bytes.constData()), bytes.size());
            if (!peeked.isEmpty() && exceedsLimit(peeked.width(), peeked.height())) return {};
        }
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
                w > 0 && h > 0 && w <= maxDim && h <= maxDim && (w % 4 == 0) && (h % 4 == 0)) {
                if (exceedsLimit(w, h)) return {};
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
                        if (cover.isNull()) return {};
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
            if (exceedsLimit(w, h)) return {};
            big = raw.size() * upscale;
            if (raw.format() == QImage::Format_Mono) {
                const uchar g0 = uchar(255 - qGray(raw.color(0)));
                const uchar g1 = uchar(255 - qGray(raw.color(1)));
                cover = QImage(w, h, QImage::Format_Grayscale8);
                if (cover.isNull()) return {};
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
                if (cover.isNull()) return {};
                cover.invertPixels();
                if (cover.isNull()) return {};
            }
        }
    }
    if (!alreadyDownscaled) {
        if (upscale > 1) {
            cover = cover.scaled(big, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            if (cover.isNull()) return {};
        }
        const QSize shrunk = big / blocks;
        if (shrunk.isEmpty()) return {};
        cover = cover.scaled(shrunk, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (cover.isNull()) return {};
    }
    cover = cover.scaled(big, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                .convertToFormat(QImage::Format_Grayscale8);
    if (cover.isNull()) return {};
    static constexpr auto contrastLut = [] {
        std::array<uchar, 256> lut{};
        for (int i = 0; i < 256; ++i)
            lut[i] = uchar(std::clamp((i - 128) * 3 + 128, 0, 255));
        return lut;
    }();
    // Keep soft masks in Grayscale8 (matching main's coverage() format) so Qt's
    // QImage::scaled(..., SmoothTransformation) selects the identical filter at
    // every target scale (including >0.5x at DPR 3) and uses 4x less cache RAM.
    cover.detach();
    if (cover.isNull()) return {};
    const int cw = cover.width(), ch = cover.height();
    for (int y = 0; y < ch; ++y) {
        uchar* line = cover.scanLine(y);
        for (int x = 0; x < cw; ++x) line[x] = contrastLut[line[x]];
    }
    return cover;
}

QImage scaleCoverage(const QImage& soft, QSize size) {
    if (soft.isNull() || size.isEmpty()) return {};
    const QImage gray = soft.format() == QImage::Format_Grayscale8 ? soft : soft.convertToFormat(QImage::Format_Grayscale8);
    if (gray.isNull()) return {};
    QImage out = gray.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (out.isNull()) return {};
    return out.format() == QImage::Format_Grayscale8 ? std::move(out)
                                                     : out.convertToFormat(QImage::Format_Grayscale8);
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
    if (white.isNull()) return {};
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
    if (source.isNull() || size.isEmpty()) return {};
    QImage scaled = source.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (scaled.isNull()) return {};
    if (scaled.format() != QImage::Format_RGB32) {
        scaled = scaled.convertToFormat(QImage::Format_RGB32);
        if (scaled.isNull()) return {};
    }
    QImage cover;
    const QImage* maskImg = nullptr;
    if (!cachedOutline.isNull()) {
        maskImg = &cachedOutline;
    } else if (!soft.isNull()) {
        cover = scaleCoverage(soft, size);
        if (!cover.isNull()) maskImg = &cover;
    }
    if (maskImg) {
        scaled.detach();
        if (scaled.isNull()) return {};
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

struct PortraitResult {
    QImage image;
    bool definitive{};
};

PortraitResult buildPortraitImage(const QImage& drawing, const QImage& maskIn, const QImage& auraIn,
                                  bool wholeBody, bool expectMask = false, bool expectAura = false) {
    if (drawing.isNull()) return {};
    if (wholeBody) {
        QImage cut = drawing.convertToFormat(QImage::Format_ARGB32);
        cut.detach();
        if (cut.isNull()) return {};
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
        if (inked.isEmpty()) return {{}, true};
        QImage cropped = cut.copy(inked);
        const bool ok = !cropped.isNull();
        return {std::move(cropped), ok};
    }
    bool colour = false;
    for (int y = 0; y < drawing.height() && !colour; ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(drawing.constScanLine(y));
        for (int x = 0; x < drawing.width(); ++x)
            if (qRed(line[x]) != qGreen(line[x]) || qGreen(line[x]) != qBlue(line[x])) { colour = true; break; }
    }
    if (!colour) return {{}, true};
    if ((expectMask && maskIn.isNull()) || (expectAura && auraIn.isNull())) return {};
    auto fitPlane = [&](const QImage& raw) -> QImage {
        if (raw.isNull()) return {};
        if (raw.format() == QImage::Format_Mono && raw.size() == drawing.size()) return raw;
        QImage rgb = raw.format() == QImage::Format_RGB32 ? raw : raw.convertToFormat(QImage::Format_RGB32);
        if (rgb.isNull()) return {};
        return rgb.size() == drawing.size() ? rgb : rgb.scaled(drawing.size());
    };
    const QImage mask = fitPlane(maskIn), aura = fitPlane(auraIn);
    if ((expectMask && mask.isNull()) || (expectAura && aura.isNull())) return {};
    const bool mMono = !mask.isNull() && mask.format() == QImage::Format_Mono;
    const bool aMono = !aura.isNull() && aura.format() == QImage::Format_Mono;
    const bool mBit0 = mMono && qGray(mask.color(0)) < 128, mBit1 = mMono && qGray(mask.color(1)) < 128;
    const bool aBit0 = aMono && qGray(aura.color(0)) < 128, aBit1 = aMono && qGray(aura.color(1)) < 128;
    QImage cut(drawing.size(), QImage::Format_ARGB32);
    if (cut.isNull()) return {};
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
    if (maxX < minX || maxY < minY) return {{}, true};
    QImage cropped = cut.copy(QRect(minX, minY, maxX - minX + 1, maxY - minY + 1));
    const bool ok = !cropped.isNull();
    return {std::move(cropped), ok};
}

QImage buildBackdropTile(const QImage& detail, QRect srcRect, QSize physSize) {
    if (detail.isNull() || physSize.isEmpty()) return {};
    QImage tile(physSize, QImage::Format_RGB32);
    if (tile.isNull()) return {};
    QPainter p(&tile);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(QRect(QPoint(0, 0), physSize), detail, srcRect);
    p.end();
    return tile;
}

// Estimate decoded plane KiB (RGB32 for images, Grayscale8 for soft masks)
// without decompressing a bundled .rcc resource.
qsizetype estimatePlaneKiB(const QString& name, const QByteArray& customBlob,
                           const QImage* cached, classic_panel::Dimensions baseSize,
                           int upscale, bool isMask, int hintScale = 0) {
    if (cached && !cached->isNull()) return qsizetype(cached->sizeInBytes() / 1024) + 1;
    auto sizeKiB = [&](qint64 w, qint64 h) { return isMask ? gray8KiB(w, h) : rgb32KiB(w, h); };
    if (!customBlob.isEmpty()) {
        const QSize sz = peekImageSize(reinterpret_cast<const uchar*>(customBlob.constData()), customBlob.size());
        if (!sz.isEmpty()) return sizeKiB(qint64(sz.width()) * upscale, qint64(sz.height()) * upscale);
    } else if (!name.isEmpty()) {
        const QResource res(QStringLiteral(":/classic/") + name);
        if (res.isValid()) {
            if (res.compressionAlgorithm() == QResource::NoCompression) {
                const QSize sz = peekImageSize(res.data(), res.size());
                if (!sz.isEmpty()) return sizeKiB(qint64(sz.width()) * upscale, qint64(sz.height()) * upscale);
            }
            const qint64 uncomp = res.uncompressedSize();
            if (isMask && uncomp > 62)
                return qsizetype(((uncomp - 62) * 8 * upscale * upscale) / 1024 + 1);
            if (baseSize.width > 0 && baseSize.height > 0) {
                const qint64 basePixels = qint64(baseSize.width) * baseSize.height;
                int scale = hintScale > 0 ? hintScale : (upscale > 1 ? 1 : 4);
                if (hintScale <= 0 && upscale == 1 && uncomp > basePixels * 3) scale = 8;
                return sizeKiB(qint64(baseSize.width) * scale * upscale, qint64(baseSize.height) * scale * upscale);
            }
            if (uncomp > 0) return qsizetype((uncomp * (isMask ? 2 : 8)) / 1024 + 1);
        }
    }
    if (baseSize.width > 0 && baseSize.height > 0) {
        const int s = hintScale > 0 ? hintScale : 4;
        return sizeKiB(qint64(baseSize.width) * s * upscale, qint64(baseSize.height) * s * upscale);
    }
    return isMask ? 1024 : 4096;
}

int inferMaskScale(const QString& maskHD, const QByteArray& customBlob, classic_panel::Dimensions baseSize) {
    if (maskHD.isEmpty() || baseSize.width <= 0 || baseSize.height <= 0) return 0;
    if (!customBlob.isEmpty()) {
        const QSize sz = peekImageSize(reinterpret_cast<const uchar*>(customBlob.constData()), customBlob.size());
        if (sz.width() > 0 && sz.width() % baseSize.width == 0) return sz.width() / baseSize.width;
        return 0;
    }
    const QResource res(QStringLiteral(":/classic/") + maskHD);
    if (!res.isValid()) return 0;
    const qint64 uncomp = res.uncompressedSize();
    const qint64 basePixels = qint64(baseSize.width) * baseSize.height;
    return uncomp > basePixels * 4 ? 8 : 4;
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
    // Prefetch is only a head start: a job that throws (out of memory) leaves its
    // result empty and the normal drawing path builds it later.
    auto worker = [&] {
        for (;;) {
            const size_t i = next.fetch_add(1, std::memory_order_relaxed);
            if (i >= count) break;
            try { fn(i); } catch (...) {}
        }
    };
    std::vector<std::thread> pool;
    try {
        pool.reserve(workers - 1);
        for (size_t t = 1; t < workers; ++t) pool.emplace_back(worker);
    } catch (...) {
        // No more threads to be had: the ones started and this one finish the work.
    }
    worker();
    for (auto& th : pool) th.join();
}

QString softMaskKey(const QString& plane, int upscale) {
    return upscale == 1 ? plane : (plane + u'*' + QString::number(upscale));
}
QString outlineKeyFor(const QString& plane, int upscale, QSize size) {
    return softMaskKey(plane, upscale) + u'@' + QString::number(size.width()) + u'x' + QString::number(size.height());
}
QString paintingKeyFor(const QString& name, const QString& edge, int upscale, QSize size) {
    const QString edgeKey = edge.isEmpty() ? QString{} : softMaskKey(edge, upscale);
    return name + u'|' + edgeKey + u'@' + QString::number(size.width()) + u'x' + QString::number(size.height());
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

void ClassicArt::setCacheLimits(qsizetype imagesKiB, qsizetype masksKiB, qsizetype spritesKiB) {
    images_.setMaxCost(std::max<qsizetype>(0, imagesKiB));
    masks_.setMaxCost(std::max<qsizetype>(0, masksKiB));
    sprites_.setMaxCost(std::max<qsizetype>(0, spritesKiB));
}

ClassicArt::CacheStats ClassicArt::cacheStats() const {
    return {images_.totalCost(), masks_.totalCost(), sprites_.totalCost(),
            images_.size(), masks_.size(), sprites_.size()};
}

QImage ClassicArt::loadRaw(const QString& name) const {
    const auto custom = customBlobs().constFind(name);
    const QByteArray blob = custom != customBlobs().cend() ? *custom : QByteArray{};
    return decodeRawData(name, rawResourceBytes(name, blob));
}

QImage ClassicArt::image(const QString& name) {
    if (name.isEmpty()) return {};
    if (directRender_) {
        const auto custom = customBlobs().constFind(name);
        return (custom != customBlobs().cend() ? QImage::fromData(*custom) : QImage(":/classic/" + name))
            .convertToFormat(QImage::Format_RGB32);
    }
    if (const QImage* cached = images_.object(name)) return *cached;
    const auto custom = customBlobs().constFind(name);
    QImage bitmap = decodeRgb32(name, custom != customBlobs().cend() ? *custom : QByteArray{});
    if (bitmap.isNull()) return {};
    const qsizetype cost = qsizetype(bitmap.sizeInBytes() / 1024) + 1;
    images_.insert(name, new QImage(bitmap), cost);
    return bitmap;
}

const QImage* ClassicArt::portrait(const QString& avatar, const ArtPack& pack) {
    if (directRender_) {
        directPortrait_ = {};
        const int index = neutral(pack.faces, -1);
        PortraitResult result;
        if (index < 0) {
            const QImage icon = image(pack.icon);
            if (icon.isNull()) return nullptr;
            result = buildPortraitImage(icon, {}, {}, true);
        } else {
            const ArtPose& face = pack.faces[index];
            const bool detail = !face.drawingHD.isEmpty();
            const QImage drawing = image(detail ? face.drawingHD : face.drawing);
            if (drawing.isNull()) return nullptr;
            const QString maskName = detail && !face.maskHD.isEmpty() ? face.maskHD : face.mask;
            const QString auraName = detail && !face.auraHD.isEmpty() ? face.auraHD : face.aura;
            result = buildPortraitImage(drawing, image(maskName), image(auraName), false,
                                        !maskName.isEmpty(), !auraName.isEmpty());
        }
        if (!result.definitive || result.image.isNull()) return nullptr;
        directPortrait_ = std::move(result.image);
        return &directPortrait_;
    }
    if (auto it = portraits_.find(avatar); it != portraits_.end()) return it->second.isNull() ? nullptr : &it->second;
    const int index = neutral(pack.faces, -1);
    PortraitResult result;
    if (index < 0) {
        const QImage icon = image(pack.icon);
        if (icon.isNull()) return nullptr;
        result = buildPortraitImage(icon, {}, {}, true);
    } else {
        const ArtPose& face = pack.faces[index];
        const bool detail = !face.drawingHD.isEmpty();
        const QImage drawing = image(detail ? face.drawingHD : face.drawing);
        if (drawing.isNull()) return nullptr;
        const QString maskName = detail && !face.maskHD.isEmpty() ? face.maskHD : face.mask;
        const QString auraName = detail && !face.auraHD.isEmpty() ? face.auraHD : face.aura;
        auto loadMask = [&](const QString& name) -> QImage {
            if (name.isEmpty()) return {};
            if (const QImage* cached = images_.object(name)) return *cached;
            return loadRaw(name);
        };
        result = buildPortraitImage(drawing, loadMask(maskName), loadMask(auraName), false,
                                    !maskName.isEmpty(), !auraName.isEmpty());
    }
    if (!result.definitive) return nullptr;
    QImage& out = portraits_[avatar];
    out = std::move(result.image);
    return out.isNull() ? nullptr : &out;
}

QImage ClassicArt::directCoverage(const QString& plane, int upscale, QSize size) {
    const QImage source = image(plane);
    if (source.isNull() || size.isEmpty()) return {};
    QImage cover = source.convertToFormat(QImage::Format_Grayscale8);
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

QImage ClassicArt::softMask(const QString& plane, int upscale) {
    const QString key = softMaskKey(plane, upscale);
    if (const QImage* cached = masks_.object(key)) return *cached;
    const QImage* existing = images_.object(plane);
    const auto custom = customBlobs().constFind(plane);
    QImage mask = buildSoftMask(plane, custom != customBlobs().cend() ? *custom : QByteArray{},
                                existing ? *existing : QImage{}, upscale);
    if (mask.isNull()) return {};
    const qsizetype cost = qsizetype(mask.sizeInBytes() / 1024) + 1;
    masks_.insert(key, new QImage(mask), cost);
    return mask;
}

QImage ClassicArt::outline(const QString& plane, int upscale, QSize size) {
    if (directRender_) {
        const QImage cover = directCoverage(plane, upscale, size);
        if (cover.isNull()) return {};
        QImage white(size, QImage::Format_ARGB32_Premultiplied);
        if (white.isNull()) return {};
        for (int y = 0; y < size.height(); ++y) {
            const uchar* in = cover.constScanLine(y);
            auto* out = reinterpret_cast<QRgb*>(white.scanLine(y));
            for (int x = 0; x < size.width(); ++x) out[x] = qRgba(in[x], in[x], in[x], in[x]);
        }
        return white;
    }
    const QString key = outlineKeyFor(plane, upscale, size);
    if (const QImage* cached = sprites_.object(key)) return *cached;
    const QImage soft = softMask(plane, upscale);
    if (soft.isNull()) return {};
    QImage white = buildOutlineImage(soft, size);
    if (white.isNull()) return {};
    const qsizetype cost = qsizetype(white.sizeInBytes() / 1024) + 1;
    sprites_.insert(key, new QImage(white), cost);
    return white;
}

QImage ClassicArt::painting(const QString& name, QSize size, const QString& edge, int upscale) {
    if (directRender_) {
        const QImage source = image(name);
        if (source.isNull() || size.isEmpty()) return {};
        QImage scaled = source.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                            .convertToFormat(QImage::Format_RGB32);
        scaled.detach();  // may share the source's pixels; written below
        if (scaled.isNull()) return {};
        const QImage cover = edge.isEmpty() ? QImage() : directCoverage(edge, upscale, size);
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
        return scaled;
    }
    const QString key = paintingKeyFor(name, edge, upscale, size);
    if (const QImage* cached = sprites_.object(key)) return *cached;
    const QImage source = image(name);
    if (source.isNull()) return {};
    QImage cachedOutline, soft;
    if (!edge.isEmpty()) {
        if (const QImage* o = sprites_.object(outlineKeyFor(edge, upscale, size))) {
            cachedOutline = *o;
        } else {
            soft = softMask(edge, upscale);
        }
    }
    QImage scaled = buildPaintingImage(source, size, cachedOutline, soft);
    if (scaled.isNull()) return {};
    const qsizetype cost = qsizetype(scaled.sizeInBytes() / 1024) + 1;
    sprites_.insert(key, new QImage(scaled), cost);
    return scaled;
}

void ClassicArt::prepare(const Prefetch& batch) {
    if (directRender_) return;
    // Collect unique missing consumer jobs on the main thread (QCache is not thread-safe)
    // and execute them in memory-bounded batches so prefetch never holds more than the caches.
    struct MaskSpec { QString key, plane; int upscale{}; qsizetype estKiB{}; };
    struct PortraitSpec {
        QString avatar, drawName, maskName, auraName;
        bool wholeBody{};
        qsizetype extraKiB{};  // the mask, aura and portrait a worker builds besides the drawing
    };
    struct PaintingSpec {
        QString key, drawName, outlineKey, maskKey, maskPlane;
        int maskUpscale{};
        QSize size;
    };
    struct OutlineSpec {
        QString key, maskKey, plane;
        int upscale{};
        QSize size;
        std::vector<size_t> dependents;
    };
    struct BackdropSpec {
        QString name;
        QRect crop;
        classic_panel::Dimensions baseSize;
        QSize physSize;
    };

    QSet<QString> seenPortrait, seenBackdrop, seenPainting;
    QHash<QString, size_t> outlineIndex;
    QHash<QString, qsizetype> imgEstKiB;
    QHash<QString, MaskSpec> maskSpecs;
    std::vector<PortraitSpec> portraitSpecs;
    std::vector<BackdropSpec> backdropSpecs;
    std::vector<OutlineSpec> outlineSpecs;
    std::vector<PaintingSpec> paintingSpecs;

    auto blobOf = [](const QString& name) -> QByteArray {
        if (name.isEmpty()) return {};
        const auto it = customBlobs().constFind(name);
        return it != customBlobs().cend() ? *it : QByteArray{};
    };
    auto noteImage = [&](const QString& name, classic_panel::Dimensions baseSize, int hintScale = 0) {
        if (name.isEmpty() || imgEstKiB.contains(name)) return;
        const QImage* cached = images_.object(name);
        imgEstKiB.insert(name, estimatePlaneKiB(name, cached ? QByteArray{} : blobOf(name),
                                                cached, baseSize, 1, false, hintScale));
    };
    auto noteMask = [&](const QString& plane, int upscale, classic_panel::Dimensions baseSize) {
        if (plane.isEmpty()) return;
        const QString key = softMaskKey(plane, upscale);
        if (maskSpecs.contains(key)) return;
        const QImage* cached = masks_.object(key);
        const qsizetype est = estimatePlaneKiB(plane, cached ? QByteArray{} : blobOf(plane),
                                               cached, baseSize, upscale, true);
        maskSpecs.insert(key, {key, plane, upscale, est});
    };
    auto needOutline = [&](const QString& plane, int upscale, QSize size, classic_panel::Dimensions baseSize) {
        if (plane.isEmpty() || size.isEmpty()) return;
        const QString key = outlineKeyFor(plane, upscale, size);
        if (outlineIndex.contains(key) || sprites_.contains(key)) return;
        outlineIndex.insert(key, outlineSpecs.size());
        noteMask(plane, upscale, baseSize);
        outlineSpecs.push_back({key, softMaskKey(plane, upscale), plane, upscale, size, {}});
    };

    for (const QString& avatar : batch.portraits) {
        if (seenPortrait.contains(avatar) || portraits_.contains(avatar)) continue;
        const ArtPack* pack = avatarPack(avatar);
        if (!pack) continue;
        seenPortrait.insert(avatar);
        const int idx = neutral(pack->faces, -1);
        if (idx < 0) {
            if (pack->icon.isEmpty()) continue;
            noteImage(pack->icon, {40, 40}, 4);
            portraitSpecs.push_back({avatar, pack->icon, {}, {}, true, imgEstKiB.value(pack->icon, 4096)});
        } else {
            const ArtPose& face = pack->faces[idx];
            const bool detail = !face.drawingHD.isEmpty();
            const QString drawName = detail ? face.drawingHD : face.drawing;
            if (drawName.isEmpty()) continue;
            const int hint = detail ? inferMaskScale(face.maskHD, blobOf(face.maskHD), face.size) : 1;
            noteImage(drawName, face.size, hint);
            const QString mName = detail && !face.maskHD.isEmpty() ? face.maskHD : face.mask;
            const QString aName = detail && !face.auraHD.isEmpty() ? face.auraHD : face.aura;
            const auto planeKiB = [&](const QString& plane) {
                return plane.isEmpty() ? qsizetype(0) : estimatePlaneKiB(plane, blobOf(plane), nullptr, face.size, 1, false, hint);
            };
            portraitSpecs.push_back({avatar, drawName, mName, aName, false,
                                     planeKiB(mName) + planeKiB(aName) + imgEstKiB.value(drawName, 4096)});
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
        const QString bkey = pose.drawingHD + u'|' + QString::number(crop.x()) + u',' + QString::number(crop.y()) +
                             u',' + QString::number(crop.width()) + u',' + QString::number(crop.height()) +
                             u'@' + QString::number(bg.physicalSize.width()) + u'x' + QString::number(bg.physicalSize.height());
        if (seenBackdrop.contains(bkey)) continue;
        seenBackdrop.insert(bkey);
        noteImage(pose.drawingHD, pose.size);
        backdropSpecs.push_back({pose.drawingHD, crop, pose.size, bg.physicalSize});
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
        auto addAura = [&](QRect dest, const QString& base, const QString& detail, classic_panel::Dimensions baseSize) {
            if (base.isEmpty() && detail.isEmpty()) return;
            const bool fine = !detail.isEmpty();
            needOutline(fine ? detail : base, fine ? 1 : 4, pixels(dest), baseSize);
        };
        addAura(bodyRect, torso.aura, torso.auraHD, torso.size);
        if (head) addAura(headRect, head->aura, head->auraHD, head->size);
        auto addPose = [&](const ArtPose& pose, QRect dest, bool useMask) {
            const QSize sz = pixels(dest);
            if (useMask) addAura(dest, pose.mask, pose.maskHD, pose.size);
            const bool fine = !pose.maskHD.isEmpty();
            const QString& edge = fine ? pose.maskHD : pose.mask;
            const int upscale = fine ? 1 : 4;
            const QString pkey = paintingKeyFor(pose.drawingHD, edge, upscale, sz);
            if (seenPainting.contains(pkey) || sprites_.contains(pkey)) return;
            seenPainting.insert(pkey);
            const int hint = fine ? inferMaskScale(pose.maskHD, blobOf(pose.maskHD), pose.size) : 0;
            noteImage(pose.drawingHD, pose.size, hint);
            const QString okey = edge.isEmpty() ? QString{} : outlineKeyFor(edge, upscale, sz);
            const QString mkey = edge.isEmpty() ? QString{} : softMaskKey(edge, upscale);
            if (!edge.isEmpty() && !sprites_.contains(okey) && !outlineIndex.contains(okey))
                noteMask(edge, upscale, pose.size);
            paintingSpecs.push_back({pkey, pose.drawingHD, okey, mkey, edge, upscale, sz});
        };
        if (!head) addPose(torso, bodyRect, false);
        else {
            const int flags = actor.pack->flags;
            if (flags & 4) addPose(torso, bodyRect, flags & 2);
            addPose(*head, headRect, flags & 1);
            if (!(flags & 4)) addPose(torso, bodyRect, flags & 2);
        }
    }

    std::vector<size_t> independentPaintings;
    independentPaintings.reserve(paintingSpecs.size());
    for (size_t i = 0; i < paintingSpecs.size(); ++i) {
        const auto& pj = paintingSpecs[i];
        if (!pj.outlineKey.isEmpty()) {
            if (auto it = outlineIndex.constFind(pj.outlineKey); it != outlineIndex.cend()) {
                outlineSpecs[*it].dependents.push_back(i);
                continue;
            }
        }
        independentPaintings.push_back(i);
    }

    enum class UnitKind : uint8_t { Portrait, Backdrop, Outline, Painting };
    struct Unit { UnitKind kind; size_t index; };
    std::vector<Unit> units;
    units.reserve(portraitSpecs.size() + backdropSpecs.size() + outlineSpecs.size() + independentPaintings.size());
    for (size_t i = 0; i < portraitSpecs.size(); ++i) units.push_back({UnitKind::Portrait, i});
    for (size_t i = 0; i < backdropSpecs.size(); ++i) units.push_back({UnitKind::Backdrop, i});
    for (size_t i = 0; i < outlineSpecs.size(); ++i) units.push_back({UnitKind::Outline, i});
    for (size_t idx : independentPaintings) units.push_back({UnitKind::Painting, idx});
    if (units.empty()) return;

    const qsizetype maxImg = images_.maxCost();
    const qsizetype maxMask = masks_.maxCost();
    const qsizetype maxSprite = sprites_.maxCost();
    const qsizetype imgBudget = std::min<qsizetype>(maxImg, 256 * 1024);
    const qsizetype maskBudget = std::min<qsizetype>(maxMask, 192 * 1024);
    const qsizetype spriteBudget = std::min<qsizetype>(maxSprite, 128 * 1024);

    auto trimCache = [](QCache<QString, QImage>& cache, qsizetype incomingKiB) {
        const qsizetype limit = cache.maxCost();
        if (incomingKiB <= 0 || cache.totalCost() + incomingKiB <= limit) return;
        cache.setMaxCost(std::max<qsizetype>(0, limit - incomingKiB));
        cache.setMaxCost(limit);
    };

    auto executeBatch = [&](const std::vector<Unit>& batchUnits,
                            const QSet<QString>& batchImgNames,
                            const QSet<QString>& batchMaskKeys) {
        struct WaveImg { QString name; QByteArray blob; QImage out; };
        struct WaveMask { QString key, plane; int upscale{}; QByteArray blob; QImage existing; QImage out; };
        std::vector<WaveImg> w1Imgs;
        std::vector<WaveMask> w1Masks;
        qsizetype newImgKiB = 0, newMaskKiB = 0;
        for (const QString& name : batchImgNames) {
            if (images_.object(name)) continue;
            w1Imgs.push_back({name, blobOf(name), {}});
            newImgKiB += imgEstKiB.value(name, 4096);
        }
        for (const QString& key : batchMaskKeys) {
            if (masks_.object(key)) continue;
            const auto it = maskSpecs.constFind(key);
            if (it == maskSpecs.cend()) continue;
            const QImage* existing = images_.object(it->plane);
            w1Masks.push_back({it->key, it->plane, it->upscale, blobOf(it->plane),
                               existing ? *existing : QImage{}, {}});
            newMaskKiB += it->estKiB;
        }
        // Promote cached inputs needed by this batch to MRU before trimming older LRU entries.
        for (const QString& name : batchImgNames) (void)images_.object(name);
        trimCache(images_, newImgKiB);
        for (const QString& key : batchMaskKeys) (void)masks_.object(key);
        trimCache(masks_, newMaskKiB);

        const size_t nImg = w1Imgs.size(), nMask = w1Masks.size();
        runParallel(nImg + nMask, [&](size_t idx) {
            if (idx < nImg) {
                w1Imgs[idx].out = decodeRgb32(w1Imgs[idx].name, w1Imgs[idx].blob);
                w1Imgs[idx].blob.clear();
            } else {
                auto& j = w1Masks[idx - nImg];
                j.out = buildSoftMask(j.plane, j.blob, j.existing, j.upscale, maskBudget);
                j.existing = {};
                j.blob.clear();
            }
        });

        // Insert Wave 1 results immediately; keep local handles only for entries
        // that fit the budget but were not retained by QCache until Wave 2 finishes.
        QHash<QString, QImage> uncachedImgs, uncachedMasks;
        for (auto& j : w1Imgs) {
            if (!j.out.isNull()) {
                QImage img = std::move(j.out);
                const qsizetype cost = qsizetype(img.sizeInBytes() / 1024) + 1;
                if (cost <= imgBudget && !images_.insert(j.name, new QImage(img), cost))
                    uncachedImgs.insert(j.name, std::move(img));
            }
        }
        w1Imgs.clear();
        w1Imgs.shrink_to_fit();
        for (auto& j : w1Masks) {
            if (!j.out.isNull()) {
                QImage img = std::move(j.out);
                const qsizetype cost = qsizetype(img.sizeInBytes() / 1024) + 1;
                if (cost <= maskBudget && !masks_.insert(j.key, new QImage(img), cost))
                    uncachedMasks.insert(j.key, std::move(img));
            }
        }
        w1Masks.clear();
        w1Masks.shrink_to_fit();

        auto findImage = [&](const QString& key) -> QImage {
            if (auto it = uncachedImgs.constFind(key); it != uncachedImgs.cend()) return *it;
            if (const QImage* p = images_.object(key)) return *p;
            return {};
        };
        auto findMask = [&](const QString& key) -> QImage {
            if (auto it = uncachedMasks.constFind(key); it != uncachedMasks.cend()) return *it;
            if (const QImage* p = masks_.object(key)) return *p;
            return {};
        };

        struct W2Portrait {
            QString avatar, drawName, maskName, auraName;
            QByteArray drawBlob, maskBlob, auraBlob;
            QImage drawing, existingMask, existingAura;
            bool wholeBody{};
            PortraitResult result;
        };
        struct W2DepPainting {
            QString key, drawName;
            QByteArray drawBlob;
            QSize size;
            QImage source, out;
        };
        struct W2Outline {
            QString key, plane;
            int upscale{};
            QByteArray maskBlob;
            QSize size;
            QImage soft, out;
            std::vector<W2DepPainting> dependents;
        };
        struct W2Painting {
            QString key, drawName, outlineKey, maskPlane;
            int maskUpscale{};
            QByteArray drawBlob, maskBlob;
            QSize size;
            QImage source, outlineImg, soft, out;
        };
        struct W2Backdrop {
            QString key, name;
            QByteArray blob;
            QRect crop;
            classic_panel::Dimensions baseSize;
            QSize physSize;
            QImage detail, out;
            bool resolved{};
        };

        std::vector<W2Portrait> w2Portraits;
        std::vector<W2Outline> w2Outlines;
        std::vector<W2Painting> w2Paintings;
        std::vector<W2Backdrop> w2Backdrops;
        qsizetype newSpriteKiB = 0;

        for (const Unit& u : batchUnits) {
            if (u.kind == UnitKind::Portrait) {
                const auto& s = portraitSpecs[u.index];
                QImage d = findImage(s.drawName);
                const QImage* em = s.maskName.isEmpty() ? nullptr : images_.object(s.maskName);
                const QImage* ea = s.auraName.isEmpty() ? nullptr : images_.object(s.auraName);
                w2Portraits.push_back({s.avatar, s.drawName, s.maskName, s.auraName,
                                       d.isNull() ? blobOf(s.drawName) : QByteArray{},
                                       em ? QByteArray{} : blobOf(s.maskName),
                                       ea ? QByteArray{} : blobOf(s.auraName),
                                       std::move(d), em ? *em : QImage{}, ea ? *ea : QImage{},
                                       s.wholeBody, {}});
            } else if (u.kind == UnitKind::Backdrop) {
                const auto& s = backdropSpecs[u.index];
                QImage d = findImage(s.name);
                if (!d.isNull()) {
                    const int scale = d.width() / s.baseSize.width;
                    if (scale <= 1 || d.width() != scale * s.baseSize.width || d.height() != scale * s.baseSize.height)
                        continue;
                    const QRect srcRect(s.crop.x() * scale, s.crop.y() * scale,
                                        s.crop.width() * scale, s.crop.height() * scale);
                    const QString key = backdropKeyFor(s.name, srcRect, s.physSize);
                    if (sprites_.contains(key)) continue;
                    w2Backdrops.push_back({key, s.name, {}, srcRect, s.baseSize, s.physSize, std::move(d), {}, true});
                    newSpriteKiB += rgb32KiB(s.physSize);
                } else {
                    w2Backdrops.push_back({{}, s.name, blobOf(s.name), s.crop, s.baseSize, s.physSize, {}, {}, false});
                    newSpriteKiB += rgb32KiB(s.physSize);
                }
            } else if (u.kind == UnitKind::Outline) {
                const auto& s = outlineSpecs[u.index];
                QImage soft = findMask(s.maskKey);
                W2Outline outJob{s.key, s.plane, s.upscale,
                                 soft.isNull() ? blobOf(s.plane) : QByteArray{},
                                 s.size, std::move(soft), {}, {}};
                newSpriteKiB += rgb32KiB(s.size);
                outJob.dependents.reserve(s.dependents.size());
                for (size_t pi : s.dependents) {
                    const auto& ps = paintingSpecs[pi];
                    QImage src = findImage(ps.drawName);
                    outJob.dependents.push_back({ps.key, ps.drawName,
                                                 src.isNull() ? blobOf(ps.drawName) : QByteArray{},
                                                 ps.size, std::move(src), {}});
                    newSpriteKiB += rgb32KiB(ps.size);
                }
                w2Outlines.push_back(std::move(outJob));
            } else {
                const auto& ps = paintingSpecs[u.index];
                if (sprites_.contains(ps.key)) continue;
                QImage src = findImage(ps.drawName);
                QImage outlineImg, soft;
                QByteArray mBlob;
                if (!ps.outlineKey.isEmpty()) {
                    if (const QImage* o = sprites_.object(ps.outlineKey)) {
                        outlineImg = *o;
                    } else {
                        soft = findMask(ps.maskKey);
                        if (soft.isNull()) mBlob = blobOf(ps.maskPlane);
                    }
                }
                w2Paintings.push_back({ps.key, ps.drawName, ps.outlineKey, ps.maskPlane, ps.maskUpscale,
                                       src.isNull() ? blobOf(ps.drawName) : QByteArray{}, std::move(mBlob),
                                       ps.size, std::move(src), std::move(outlineImg), std::move(soft), {}});
                newSpriteKiB += rgb32KiB(ps.size);
            }
        }
        // Release local uncached handles before Wave 2 so workers free each input as soon as done.
        uncachedImgs.clear();
        uncachedMasks.clear();
        trimCache(sprites_, newSpriteKiB);

        const size_t nPort = w2Portraits.size(), nOut = w2Outlines.size(),
                     nInd = w2Paintings.size(), nBg = w2Backdrops.size();
        runParallel(nPort + nOut + nInd + nBg, [&](size_t idx) {
            if (idx < nPort) {
                auto& j = w2Portraits[idx];
                if (j.drawing.isNull()) j.drawing = decodeRgb32(j.drawName, j.drawBlob);
                j.drawBlob.clear();
                if (!j.drawing.isNull()) {
                    if (j.wholeBody) {
                        j.result = buildPortraitImage(j.drawing, {}, {}, true);
                    } else {
                        QImage m = !j.existingMask.isNull() ? j.existingMask
                                 : (j.maskName.isEmpty() ? QImage{} : decodeRawData(j.maskName, rawResourceBytes(j.maskName, j.maskBlob)));
                        QImage a = !j.existingAura.isNull() ? j.existingAura
                                 : (j.auraName.isEmpty() ? QImage{} : decodeRawData(j.auraName, rawResourceBytes(j.auraName, j.auraBlob)));
                        j.result = buildPortraitImage(j.drawing, m, a, false, !j.maskName.isEmpty(), !j.auraName.isEmpty());
                    }
                }
                j.drawing = {};
                j.existingMask = {};
                j.existingAura = {};
                j.maskBlob.clear();
                j.auraBlob.clear();
            } else if (idx < nPort + nOut) {
                auto& j = w2Outlines[idx - nPort];
                if (j.soft.isNull()) j.soft = buildSoftMask(j.plane, j.maskBlob, {}, j.upscale, maskBudget);
                j.maskBlob.clear();
                j.out = buildOutlineImage(j.soft, j.size);
                j.soft = {};
                if (!j.out.isNull()) {
                    for (auto& pj : j.dependents) {
                        if (pj.source.isNull()) pj.source = decodeRgb32(pj.drawName, pj.drawBlob);
                        pj.drawBlob.clear();
                        pj.out = buildPaintingImage(pj.source, pj.size, j.out, {});
                        pj.source = {};
                    }
                } else {
                    for (auto& pj : j.dependents) {
                        pj.source = {};
                        pj.drawBlob.clear();
                    }
                }
            } else if (idx < nPort + nOut + nInd) {
                auto& pj = w2Paintings[idx - nPort - nOut];
                if (pj.source.isNull()) pj.source = decodeRgb32(pj.drawName, pj.drawBlob);
                pj.drawBlob.clear();
                if (!pj.outlineKey.isEmpty() && pj.outlineImg.isNull() && pj.soft.isNull())
                    pj.soft = buildSoftMask(pj.maskPlane, pj.maskBlob, {}, pj.maskUpscale, maskBudget);
                pj.maskBlob.clear();
                if (pj.outlineKey.isEmpty() || !pj.outlineImg.isNull() || !pj.soft.isNull())
                    pj.out = buildPaintingImage(pj.source, pj.size, pj.outlineImg, pj.soft);
                pj.source = {};
                pj.outlineImg = {};
                pj.soft = {};
            } else {
                auto& j = w2Backdrops[idx - nPort - nOut - nInd];
                if (!j.resolved) {
                    j.detail = decodeRgb32(j.name, j.blob);
                    j.blob.clear();
                    if (!j.detail.isNull()) {
                        const int scale = j.detail.width() / j.baseSize.width;
                        if (scale > 1 && j.detail.width() == scale * j.baseSize.width &&
                            j.detail.height() == scale * j.baseSize.height) {
                            j.crop = QRect(j.crop.x() * scale, j.crop.y() * scale,
                                           j.crop.width() * scale, j.crop.height() * scale);
                            j.key = backdropKeyFor(j.name, j.crop, j.physSize);
                            j.resolved = true;
                        }
                    }
                }
                if (j.resolved && !j.detail.isNull())
                    j.out = buildBackdropTile(j.detail, j.crop, j.physSize);
                j.detail = {};
                j.blob.clear();
            }
        });

        for (auto& j : w2Portraits) {
            if (j.result.definitive) portraits_[j.avatar] = std::move(j.result.image);
        }
        auto insertSprite = [&](const QString& key, QImage& img) {
            if (img.isNull() || key.isEmpty()) return;
            const qsizetype cost = qsizetype(img.sizeInBytes() / 1024) + 1;
            sprites_.insert(key, new QImage(std::move(img)), cost);
        };
        for (auto& j : w2Outlines) {
            insertSprite(j.key, j.out);
            for (auto& pj : j.dependents) insertSprite(pj.key, pj.out);
        }
        for (auto& pj : w2Paintings) insertSprite(pj.key, pj.out);
        for (auto& j : w2Backdrops) insertSprite(j.key, j.out);
    };

    std::vector<Unit> currentUnits;
    QSet<QString> currentImgs, currentMasks;
    qsizetype curImgKiB = 0, curMaskKiB = 0, curSpriteKiB = 0;

    auto flush = [&] {
        if (currentUnits.empty()) return;
        executeBatch(currentUnits, currentImgs, currentMasks);
        currentUnits.clear();
        currentImgs.clear();
        currentMasks.clear();
        curImgKiB = 0;
        curMaskKiB = 0;
        curSpriteKiB = 0;
    };

    auto collectUnit = [&](const Unit& u, const QSet<QString>* alreadyImgs, const QSet<QString>* alreadyMasks,
                           QStringList& imgs, QStringList& masks,
                           qsizetype& imgKiB, qsizetype& maskKiB, qsizetype& spriteKiB) {
        imgs.clear();
        masks.clear();
        imgKiB = 0;
        maskKiB = 0;
        spriteKiB = 0;
        auto addImg = [&](const QString& name) {
            if (name.isEmpty() || (alreadyImgs && alreadyImgs->contains(name)) || imgs.contains(name)) return;
            imgs.append(name);
            imgKiB += imgEstKiB.value(name, 4096);
        };
        auto addMask = [&](const QString& key) {
            if (key.isEmpty() || (alreadyMasks && alreadyMasks->contains(key)) || masks.contains(key)) return;
            masks.append(key);
            if (auto it = maskSpecs.constFind(key); it != maskSpecs.cend()) maskKiB += it->estKiB;
        };
        if (u.kind == UnitKind::Portrait) {
            addImg(portraitSpecs[u.index].drawName);
            imgKiB += portraitSpecs[u.index].extraKiB;
        } else if (u.kind == UnitKind::Backdrop) {
            const auto& s = backdropSpecs[u.index];
            addImg(s.name);
            spriteKiB += rgb32KiB(s.physSize);
        } else if (u.kind == UnitKind::Outline) {
            const auto& s = outlineSpecs[u.index];
            addMask(s.maskKey);
            spriteKiB += rgb32KiB(s.size);
            for (size_t pi : s.dependents) {
                const auto& ps = paintingSpecs[pi];
                addImg(ps.drawName);
                spriteKiB += rgb32KiB(ps.size);
            }
        } else {
            const auto& ps = paintingSpecs[u.index];
            addImg(ps.drawName);
            if (!ps.outlineKey.isEmpty() && !sprites_.contains(ps.outlineKey))
                addMask(ps.maskKey);
            spriteKiB += rgb32KiB(ps.size);
        }
    };

    QStringList unitImgs, unitMasks, addImgs, addMasks;
    for (const Unit& u : units) {
        qsizetype unitImgKiB = 0, unitMaskKiB = 0, unitSpriteKiB = 0;
        collectUnit(u, nullptr, nullptr, unitImgs, unitMasks, unitImgKiB, unitMaskKiB, unitSpriteKiB);
        // Never admit a unit whose standalone working set exceeds any batch budget;
        // leave it to the normal synchronous draw path so prefetch stays strictly bounded.
        if (unitImgKiB > imgBudget || unitMaskKiB > maskBudget || unitSpriteKiB > spriteBudget)
            continue;

        if (currentUnits.empty()) {
            currentUnits.push_back(u);
            for (const QString& name : unitImgs) currentImgs.insert(name);
            for (const QString& key : unitMasks) currentMasks.insert(key);
            curImgKiB = unitImgKiB;
            curMaskKiB = unitMaskKiB;
            curSpriteKiB = unitSpriteKiB;
            continue;
        }

        qsizetype addImgKiB = 0, addMaskKiB = 0, addSpriteKiB = 0;
        collectUnit(u, &currentImgs, &currentMasks, addImgs, addMasks, addImgKiB, addMaskKiB, addSpriteKiB);
        if (curImgKiB + addImgKiB > imgBudget ||
            curMaskKiB + addMaskKiB > maskBudget ||
            curSpriteKiB + addSpriteKiB > spriteBudget) {
            flush();
            currentUnits.push_back(u);
            for (const QString& name : unitImgs) currentImgs.insert(name);
            for (const QString& key : unitMasks) currentMasks.insert(key);
            curImgKiB = unitImgKiB;
            curMaskKiB = unitMaskKiB;
            curSpriteKiB = unitSpriteKiB;
        } else {
            currentUnits.push_back(u);
            for (const QString& name : addImgs) currentImgs.insert(name);
            for (const QString& key : addMasks) currentMasks.insert(key);
            curImgKiB += addImgKiB;
            curMaskKiB += addMaskKiB;
            curSpriteKiB += addSpriteKiB;
        }
    }
    flush();
}

bool ClassicArt::drawSmoothActor(QPainter& painter, const ArtActor& actor, QRect headRect, QRect bodyRect) {
    const auto& torso = actor.pack->bodies[actor.body];
    const ArtPose* head = actor.face < 0 ? nullptr : &actor.pack->faces[actor.face];
    // The painting, outline and mask are built at the device size, but no larger
    // than 4096 pixels a side (a close-up on a 3x screen passes that); beyond it
    // they are enlarged smoothly when drawn, instead of dropping to the blocky
    // 1996 raster path.
    auto pixels = [&](QRect dest) {
        const QSize size = painter.deviceTransform().mapRect(QRectF(dest)).size().toSize();
        return size.width() <= 4096 && size.height() <= 4096 ? size : size.scaled(4096, 4096, Qt::KeepAspectRatio);
    };
    // Painted art is drawn from the painting at every size; only art without
    // one (installed 1996 characters) keeps the GDI raster path.
    auto painted = [&](const ArtPose& pose, QRect) { return !pose.drawingHD.isEmpty(); };
    if (!painted(torso, bodyRect) || (head && !painted(*head, headRect))) return false;
    painter.save();
    const QTransform xform = painter.deviceTransform();
    const bool axisAligned = !directRender_ && xform.type() <= QTransform::TxScale && xform.m11() > 0 && xform.m22() > 0;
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
        if (const QImage white = outline(fine ? detail : base, fine ? 1 : 4, pixels(dest)); !white.isNull()) {
            painter.setRenderHint(QPainter::SmoothPixmapTransform, !isExact1to1(dest, white.size()));
            painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
            painter.drawImage(QRectF(dest), white);
        }
    };
    cover(bodyRect, torso.aura, torso.auraHD);
    if (head) cover(headRect, head->aura, head->auraHD);
    auto draw = [&](const ArtPose& pose, QRect dest, bool mask) {
        if (mask) cover(dest, pose.mask, pose.maskHD);
        const bool fine = !pose.maskHD.isEmpty();
        if (const QImage art = painting(pose.drawingHD, pixels(dest), fine ? pose.maskHD : pose.mask, fine ? 1 : 4); !art.isNull()) {
            painter.setRenderHint(QPainter::SmoothPixmapTransform, !isExact1to1(dest, art.size()));
            painter.setCompositionMode(QPainter::CompositionMode_Multiply);
            painter.drawImage(QRectF(dest), art);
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
    if (const QImage icon=image(pack->icon); !icon.isNull()) {
        const auto size=icon.size().scaled(bounds.size().toSize(),Qt::KeepAspectRatio);
        painter.save();
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(QRectF(bounds.center()-QPointF(size.width()/2.,size.height()/2.),size),icon);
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
        const QImage pixels = image(useDetail ? detail : base);
        if (pixels.isNull()) return;
        painter.setCompositionMode(op);
        painter.setRenderHint(QPainter::SmoothPixmapTransform,useDetail && op == QPainter::RasterOp_SourceAndDestination);
        // A one-unit layer expansion duplicates one source pixel. GDI
        // duplicates the far edge for a forward bitwise DIB stretch. With
        // a reflected, bottom-up DIB its X and Y midpoint tie breaks differ.
        if (!useDetail && physical == dest.size()
            && (dest.width() == pixels.width() || dest.width() == pixels.width()+1)
            && (dest.height() == pixels.height() || dest.height() == pixels.height()+1)) {
            const int w=pixels.width(), h=pixels.height();
            const int cx=dest.width()>w && facingLeft ? (w+1)/2 : w;
            const int cy=dest.height()>h && facingLeft ? h/2+1 : h;
            auto copy=[&](int x,int y,int sx,int sy,int width,int height) {
                if (width>0 && height>0)
                    painter.drawImage(QRect(dest.x()+x,dest.y()+y,width,height),pixels,QRect(sx,sy,width,height));
            };
            copy(0,0,0,0,cx,cy);
            copy(cx,0,cx-1,0,dest.width()-cx,cy);
            copy(0,cy,0,cy-1,cx,dest.height()-cy);
            copy(cx,cy,cx-1,cy-1,dest.width()-cx,dest.height()-cy);
        } else {
            painter.drawImage(dest,pixels);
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
        if (const QImage detail=image(pose.drawingHD); !detail.isNull()) {
            const int scale=detail.width()/pose.size.width;
            if (scale>1 && detail.width()==scale*pose.size.width && detail.height()==scale*pose.size.height) {
                const QRect srcRect(crop.x()*scale,crop.y()*scale,crop.width()*scale,crop.height()*scale);
                const QTransform xform = painter.deviceTransform();
                const QRectF physF = xform.mapRect(QRectF(target));
                const QSize physSize = physF.size().toSize();
                const bool exactPhys = !directRender_ &&
                                       xform.type() <= QTransform::TxScale && xform.m11() > 0 && xform.m22() > 0 &&
                                       physSize.width() > 0 && physSize.height() > 0 &&
                                       physSize.width() <= 4096 && physSize.height() <= 4096 &&
                                       qFuzzyCompare(physF.width(), qreal(physSize.width())) &&
                                       qFuzzyCompare(physF.height(), qreal(physSize.height())) &&
                                       qFuzzyCompare(physF.x(), std::round(physF.x())) &&
                                       qFuzzyCompare(physF.y(), std::round(physF.y()));
                if (exactPhys) {
                    const QString key = backdropKeyFor(pose.drawingHD, srcRect, physSize);
                    QImage tile;
                    if (const QImage* cached = sprites_.object(key)) {
                        tile = *cached;
                    } else {
                        tile = buildBackdropTile(detail, srcRect, physSize);
                        if (!tile.isNull()) {
                            const qsizetype cost = qsizetype(tile.sizeInBytes() / 1024) + 1;
                            sprites_.insert(key, new QImage(tile), cost);
                        }
                    }
                    if (!tile.isNull()) {
                        painter.save();
                        painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
                        painter.drawImage(target, tile);
                        painter.restore();
                        return;
                    }
                }
                painter.save();
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                painter.drawImage(target,detail,srcRect);
                painter.restore();
                return;
            }
        }
    }
    if (const QImage base=image(pose.drawing); !base.isNull()) painter.drawImage(target,base,crop);
}
