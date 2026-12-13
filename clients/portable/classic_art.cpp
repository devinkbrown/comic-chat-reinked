#include "classic_art.h"
#include "art_import.h"
#include "jxl_jpeg.h"
#include "../windows/pose_selector.h"
#include <QBuffer>
#include <QCache>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QPainter>
#include <QRegularExpression>
#include <QResource>
#include <QSaveFile>
#include <QStandardPaths>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <numeric>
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
        std::erase_if(portraits_, [&](const auto& kv) { return kv.first.first == name; });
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

bool isJxlBytes(const QByteArray& data) {
    return comic_art::isJxl(reinterpret_cast<const std::uint8_t*>(data.constData()), std::size_t(data.size()));
}

// 8x paintings may be JPEGs losslessly recompressed as JPEG XL: hand on the
// original JPEG, rebuilt byte for byte, so every decode below sees JPEG. Named
// paintings are rebuilt once and kept while the cache has room (decodes run on
// worker threads, hence the lock).
QByteArray jpegFromJxlBytes(const QString& cacheName, const QByteArray& jxl) {
    static QMutex lock;
    static QCache<QString, QByteArray> rebuilt(96 * 1024);  // KiB
    if (!cacheName.isEmpty()) {
        const QMutexLocker locked(&lock);
        if (const QByteArray* hit = rebuilt.object(cacheName)) return *hit;
    }
    std::vector<std::uint8_t> jpeg;
    if (!comic_art::jpegFromJxl(reinterpret_cast<const std::uint8_t*>(jxl.constData()), std::size_t(jxl.size()),
                                64u * 1024 * 1024, jpeg))
        return {};
    QByteArray result(reinterpret_cast<const char*>(jpeg.data()), qsizetype(jpeg.size()));
    if (!cacheName.isEmpty()) {
        const QMutexLocker locked(&lock);
        rebuilt.insert(cacheName, new QByteArray(result), qsizetype(result.size() / 1024) + 1);
    }
    return result;
}

QByteArray rawResourceBytes(const QString& name, const QByteArray& customBlob) {
    // Imported planes are named by the hash of their bytes, so the name keys the cache too.
    if (!customBlob.isEmpty()) return isJxlBytes(customBlob) ? jpegFromJxlBytes(name, customBlob) : customBlob;
    const QResource res(QStringLiteral(":/classic/") + name);
    if (!res.isValid()) return {};
    QByteArray bytes = res.uncompressedData();
    return isJxlBytes(bytes) ? jpegFromJxlBytes(name, bytes) : bytes;
}

// JPEG, or JPEG XL that rawResourceBytes rebuilds into JPEG.
bool isJpegBytes(const QByteArray& data) {
    if (isJxlBytes(data)) return true;
    if (data.size() < 3) return false;
    const auto* b = reinterpret_cast<const uchar*>(data.constData());
    return b[0] == 0xff && b[1] == 0xd8 && b[2] == 0xff;
}

// Single source of truth for JPEG DCT scale selection: choose the largest
// power-of-two denominator in {8, 4, 2, 1} whose DCT-decoded size (floor
// division, matching Qt's QJpegHandler scale_denom selection) is still at
// least `needed` in both width and height. Empty `needed` requests full size.
int jpegDecodeDenom(QSize fullSize, QSize needed) {
    if (fullSize.isEmpty() || needed.isEmpty()) return 1;
    for (const int denom : {8, 4, 2}) {
        if (fullSize.width() / denom >= needed.width() &&
            fullSize.height() / denom >= needed.height())
            return denom;
    }
    return 1;
}

QSize jpegDecodedSize(QSize fullSize, int denom) {
    if (fullSize.isEmpty() || denom <= 1) return fullSize;
    return QSize(std::max(1, fullSize.width() / denom),
                 std::max(1, fullSize.height() / denom));
}

QSize portraitNeedSize(QSize physBounds, const QRectF& cropFrac, QSize aspectSize) {
    if (physBounds.isEmpty()) return {};
    if (cropFrac.width() <= 0.0 || cropFrac.height() <= 0.0 || aspectSize.isEmpty())
        return physBounds;
    const QSizeF cropAspect(cropFrac.width() * aspectSize.width(),
                            cropFrac.height() * aspectSize.height());
    if (cropAspect.width() <= 0.0 || cropAspect.height() <= 0.0)
        return physBounds;
    const QSizeF disp = cropAspect.scaled(QSizeF(physBounds), Qt::KeepAspectRatio);
    const double needW = std::clamp(std::ceil(disp.width() / cropFrac.width()), 1.0, 65536.0);
    const double needH = std::clamp(std::ceil(disp.height() / cropFrac.height()), 1.0, 65536.0);
    return QSize(int(needW), int(needH));
}

QString imageKeyFor(const QString& name, int denom) {
    return denom <= 1 ? name : (name + u'/' + QString::number(denom));
}

QImage decodeRawData(const QString& name, const QByteArray& data, QSize needed = {},
                     QSize* outFullSize = nullptr, int* outDenom = nullptr, bool* outIsJpeg = nullptr) {
    if (outDenom) *outDenom = 1;
    if (outIsJpeg) *outIsJpeg = false;
    if (!data.isEmpty()) {
        const auto* b = reinterpret_cast<const uchar*>(data.constData());
        if (isJpegBytes(data)) {
            if (outIsJpeg) *outIsJpeg = true;
            QBuffer buf;
            buf.setData(data);
            if (buf.open(QIODevice::ReadOnly)) {
                QImageReader reader(&buf, "JPG");
                const QSize full = reader.size();
                if (outFullSize && !full.isEmpty()) *outFullSize = full;
                const int denom = jpegDecodeDenom(full, needed);
                if (outDenom) *outDenom = denom;
                if (denom > 1) reader.setScaledSize(jpegDecodedSize(full, denom));
                if (QImage img = reader.read(); !img.isNull()) return img;
            }
            if (QImage img = QImage::fromData(data, "JPG"); !img.isNull()) {
                if (outFullSize) *outFullSize = img.size();
                if (outDenom) *outDenom = 1;
                return img;
            }
        } else if (data.size() >= 2 && b[0] == 'B' && b[1] == 'M') {
            if (QImage img = QImage::fromData(data, "BMP"); !img.isNull()) {
                if (outFullSize) *outFullSize = img.size();
                return img;
            }
        }
        QImage img = QImage::fromData(data);
        if (outFullSize && !img.isNull()) *outFullSize = img.size();
        return img;
    }
    if (name.isEmpty()) return {};
    QImage img(QStringLiteral(":/classic/") + name);
    if (outFullSize && !img.isNull()) *outFullSize = img.size();
    return img;
}

QImage decodeRgb32Bytes(const QString& name, const QByteArray& bytes, QSize needed = {},
                        QSize* outFullSize = nullptr, int* outDenom = nullptr, bool* outIsJpeg = nullptr) {
    QImage raw = decodeRawData(name, bytes, needed, outFullSize, outDenom, outIsJpeg);
    if (raw.isNull()) return {};
    return raw.format() == QImage::Format_RGB32 ? std::move(raw) : raw.convertToFormat(QImage::Format_RGB32);
}

QImage decodeRgb32(const QString& name, const QByteArray& customBlob, QSize needed = {},
                   QSize* outFullSize = nullptr, int* outDenom = nullptr, bool* outIsJpeg = nullptr) {
    return decodeRgb32Bytes(name, rawResourceBytes(name, customBlob), needed, outFullSize, outDenom, outIsJpeg);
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
qsizetype mono1KiB(qint64 w, qint64 h) {
    if (w <= 0 || h <= 0) return 1;
    const qint64 stride = ((w + 31) / 32) * 4;
    return qsizetype((stride * h) / 1024 + 1);
}
qsizetype rgb32KiB(QSize sz) {
    return rgb32KiB(sz.width(), sz.height());
}

// Inspect a BMP header's bit depth, compression, and bottom-up flag without decoding pixels.
struct BmpHeaderInfo {
    bool valid{};
    int width{}, height{};
    uint16_t bitCount{};
    uint32_t compression{};
    bool bottomUp{};
};

BmpHeaderInfo peekBmpInfo(const uchar* data, qsizetype len) {
    if (!data || len < 54 || data[0] != 'B' || data[1] != 'M') return {};
    const uint32_t biSize = readLE32(data + 14);
    const int32_t w = readLES32(data + 18);
    const int32_t h = readLES32(data + 22);
    const uint16_t planes = readLE16(data + 26);
    const uint16_t bitCount = readLE16(data + 28);
    const uint32_t compression = readLE32(data + 30);
    if (biSize < 40 || planes != 1 || w < 1 || w > maxDim || h == 0 || h < -maxDim || h > maxDim)
        return {};
    return {true, w, h < 0 ? -h : h, bitCount, compression, h > 0};
}

// Compute the tight bounding box of dark pixels (qGray < 128) in a mask/aura plane,
// normalized to [0, 1] x [0, 1]. Uses a fast direct scan for 1-bit uncompressed BMPs.
bool planeDarkBounds(const QString& name, const QByteArray& customBlob, QRectF& outNorm, QSize& outPlaneSize) {
    outNorm = {};
    outPlaneSize = {};
    if (name.isEmpty()) return false;
    const QByteArray bytes = rawResourceBytes(name, customBlob);
    if (bytes.size() >= 62 && bytes[0] == 'B' && bytes[1] == 'M') {
        const auto* b = reinterpret_cast<const uchar*>(bytes.constData());
        const uint32_t offBits = readLE32(b + 10);
        const uint32_t biSize = readLE32(b + 14);
        const int32_t w = readLES32(b + 18);
        const int32_t rawH = readLES32(b + 22);
        const uint16_t planes = readLE16(b + 26);
        const uint16_t bitCount = readLE16(b + 28);
        const uint32_t compression = readLE32(b + 30);
        if (biSize == 40 && planes == 1 && bitCount == 1 && compression == 0 &&
            w > 0 && rawH != 0 && rawH != std::numeric_limits<int32_t>::min()) {
            const bool bottomUp = rawH > 0;
            const int h = bottomUp ? rawH : -rawH;
            const qint64 stride = ((qint64(w) + 31) / 32) * 4;
            if (qint64(offBits) <= bytes.size() && stride <= (bytes.size() - qint64(offBits)) / h) {
                outPlaneSize = QSize(w, h);
                const bool bit0Dark = qGray(b[56], b[55], b[54]) < 128;
                const bool bit1Dark = qGray(b[60], b[59], b[58]) < 128;
                if (bit0Dark == bit1Dark) {
                    if (bit0Dark) outNorm = QRectF(0.0, 0.0, 1.0, 1.0);
                    return true;
                }
                const uchar xorMask = bit0Dark ? 0xffu : 0x00u;
                const int fullBytes = w >> 3;
                const int tailBits = w & 7;
                const uchar tailMask = tailBits ? uchar(0xffu << (8 - tailBits)) : 0u;
                const uchar* px = b + offBits;
                int minX = w, minY = h, maxX = -1, maxY = -1;
                for (int r = 0; r < h; ++r) {
                    const uchar* row = px + qsizetype(r) * stride;
                    int rowFirst = -1, rowLast = -1;
                    for (int i = 0; i < fullBytes; ++i) {
                        const uchar v = uchar(row[i] ^ xorMask);
                        if (!v) continue;
                        if (rowFirst < 0) rowFirst = (i << 3) + std::countl_zero(v);
                        rowLast = (i << 3) + 7 - std::countr_zero(v);
                    }
                    if (tailBits) {
                        const uchar v = uchar((row[fullBytes] ^ xorMask) & tailMask);
                        if (v) {
                            if (rowFirst < 0) rowFirst = (fullBytes << 3) + std::countl_zero(v);
                            rowLast = (fullBytes << 3) + 7 - std::countr_zero(v);
                        }
                    }
                    if (rowFirst >= 0) {
                        const int y = bottomUp ? (h - 1 - r) : r;
                        if (rowFirst < minX) minX = rowFirst;
                        if (rowLast > maxX) maxX = rowLast;
                        if (y < minY) minY = y;
                        if (y > maxY) maxY = y;
                    }
                }
                if (maxX >= minX && maxY >= minY) {
                    outNorm = QRectF(double(minX) / w, double(minY) / h,
                                     double(maxX - minX + 1) / w, double(maxY - minY + 1) / h);
                }
                return true;
            }
        }
    }
    const QImage raw = decodeRawData(name, bytes);
    if (raw.isNull()) return false;
    const int w = raw.width(), h = raw.height();
    outPlaneSize = QSize(w, h);
    int minX = w, minY = h, maxX = -1, maxY = -1;
    if (raw.format() == QImage::Format_Mono) {
        const bool bit0Dark = qGray(raw.color(0)) < 128;
        const bool bit1Dark = qGray(raw.color(1)) < 128;
        if (bit0Dark == bit1Dark) {
            if (bit0Dark) outNorm = QRectF(0.0, 0.0, 1.0, 1.0);
            return true;
        }
        const uchar xorMask = bit0Dark ? 0xffu : 0x00u;
        const int fullBytes = w >> 3;
        const int tailBits = w & 7;
        const uchar tailMask = tailBits ? uchar(0xffu << (8 - tailBits)) : 0u;
        for (int y = 0; y < h; ++y) {
            const uchar* row = raw.constScanLine(y);
            int rowFirst = -1, rowLast = -1;
            for (int i = 0; i < fullBytes; ++i) {
                const uchar v = uchar(row[i] ^ xorMask);
                if (!v) continue;
                if (rowFirst < 0) rowFirst = (i << 3) + std::countl_zero(v);
                rowLast = (i << 3) + 7 - std::countr_zero(v);
            }
            if (tailBits) {
                const uchar v = uchar((row[fullBytes] ^ xorMask) & tailMask);
                if (v) {
                    if (rowFirst < 0) rowFirst = (fullBytes << 3) + std::countl_zero(v);
                    rowLast = (fullBytes << 3) + 7 - std::countr_zero(v);
                }
            }
            if (rowFirst >= 0) {
                if (rowFirst < minX) minX = rowFirst;
                if (rowLast > maxX) maxX = rowLast;
                if (y < minY) minY = y;
                if (y > maxY) maxY = y;
            }
        }
    } else {
        const QImage rgb = raw.format() == QImage::Format_RGB32 ? raw : raw.convertToFormat(QImage::Format_RGB32);
        if (rgb.isNull()) return false;
        for (int y = 0; y < h; ++y) {
            const auto* row = reinterpret_cast<const QRgb*>(rgb.constScanLine(y));
            for (int x = 0; x < w; ++x) {
                if (qGray(row[x]) < 128) {
                    if (x < minX) minX = x;
                    if (x > maxX) maxX = x;
                    if (y < minY) minY = y;
                    if (y > maxY) maxY = y;
                }
            }
        }
    }
    if (maxX >= minX && maxY >= minY) {
        outNorm = QRectF(double(minX) / w, double(minY) / h,
                         double(maxX - minX + 1) / w, double(maxY - minY + 1) / h);
    }
    return true;
}

std::pair<QRectF, QSize> unionDarkBounds(const QString& maskName, const QByteArray& maskBlob,
                                         const QString& auraName, const QByteArray& auraBlob,
                                         classic_panel::Dimensions baseSize) {
    QRectF norm;
    QSize aspect(baseSize.width, baseSize.height);
    auto merge = [&](const QString& name, const QByteArray& blob) {
        QRectF r;
        QSize sz;
        if (!planeDarkBounds(name, blob, r, sz)) return;
        if (!sz.isEmpty()) aspect = sz;
        if (!r.isEmpty()) norm = norm.isEmpty() ? r : norm.united(r);
    };
    if (!maskName.isEmpty()) merge(maskName, maskBlob);
    if (!auraName.isEmpty()) merge(auraName, auraBlob);
    return {norm, aspect};
}

// Separable 1-channel Grayscale8 resampler: exact integer-weighted area average on
// every downscaled axis (so no source column or row can ever be skipped) and
// bilinear interpolation on any upscaled axis, streaming row-by-row with O(tw + sw)
// scratch memory and zero intermediate full-size allocations.
template <class ReadRowFn>
QImage resampleGraySeparable(int sw, int sh, QSize dstSize, bool keepTinyPositive, ReadRowFn&& readRow) {
    const int tw = dstSize.width(), th = dstSize.height();
    if (sw <= 0 || sh <= 0 || tw <= 0 || th <= 0) return {};
    QImage out(tw, th, QImage::Format_Grayscale8);
    if (out.isNull()) return {};

    struct AreaSpan { int i0, i1, w0, w1; };
    struct BilinCoord { int i0, i1, frac; };
    std::vector<AreaSpan> xSpans;
    std::vector<BilinCoord> xBilin;
    const bool downX = sw > tw;
    const float invSw = 1.0f / float(sw);
    if (downX) {
        xSpans.resize(size_t(tw));
        for (int tx = 0; tx < tw; ++tx) {
            const qint64 startNum = qint64(tx) * sw;
            const qint64 endNum = qint64(tx + 1) * sw;
            xSpans[size_t(tx)] = {int(startNum / tw), int(endNum / tw),
                                  tw - int(startNum % tw), int(endNum % tw)};
        }
    } else if (sw < tw) {
        xBilin.resize(size_t(tw));
        for (int tx = 0; tx < tw; ++tx) {
            const double fx = std::clamp((tx + 0.5) * double(sw) / tw - 0.5, 0.0, double(sw - 1));
            const int i0 = int(fx);
            const int i1 = std::min(i0 + 1, sw - 1);
            xBilin[size_t(tx)] = {i0, i1, int((fx - i0) * 256.0 + 0.5)};
        }
    }

    std::vector<uchar> srcRow(static_cast<size_t>(sw));
    auto evalRow = [&](int sy, float* dst) {
        const uchar* src = readRow(sy, srcRow.data());
        if (downX) {
            for (int tx = 0; tx < tw; ++tx) {
                const auto& sp = xSpans[size_t(tx)];
                qint64 sum = qint64(src[sp.i0]) * sp.w0;
                int mid = 0;
                for (int sx = sp.i0 + 1; sx < sp.i1; ++sx) mid += src[sx];
                sum += qint64(mid) * tw;
                if (sp.w1 > 0) sum += qint64(src[sp.i1]) * sp.w1;
                dst[tx] = float(sum) * invSw;
            }
        } else if (sw == tw) {
            for (int tx = 0; tx < tw; ++tx) dst[tx] = float(src[tx]);
        } else {
            constexpr float inv256 = 1.0f / 256.0f;
            for (int tx = 0; tx < tw; ++tx) {
                const auto& c = xBilin[size_t(tx)];
                dst[tx] = float(src[c.i0] * (256 - c.frac) + src[c.i1] * c.frac) * inv256;
            }
        }
    };

    auto quantize = [keepTinyPositive](float v) -> uchar {
        int iv = int(v + 0.5f);
        if (keepTinyPositive && iv == 0 && v > 0.0f) iv = 1;
        return uchar(std::clamp(iv, 0, 255));
    };

    if (sh > th) {
        std::vector<float> rowBuf(static_cast<size_t>(tw)), cachedRow(static_cast<size_t>(tw)), acc(static_cast<size_t>(tw));
        int cachedY = -1;
        auto getRow = [&](int sy) -> const float* {
            if (sy == cachedY) return cachedRow.data();
            evalRow(sy, rowBuf.data());
            return rowBuf.data();
        };
        const float invSh = 1.0f / float(sh);
        const float fth = float(th);
        for (int ty = 0; ty < th; ++ty) {
            const qint64 startNum = qint64(ty) * sh;
            const qint64 endNum = qint64(ty + 1) * sh;
            const int y0 = int(startNum / th);
            const int w0 = th - int(startNum % th);
            const int y1 = int(endNum / th);
            const int w1 = int(endNum % th);
            const float* r0 = getRow(y0);
            const float fw0 = float(w0);
            for (int tx = 0; tx < tw; ++tx) acc[size_t(tx)] = r0[tx] * fw0;
            for (int sy = y0 + 1; sy < y1; ++sy) {
                const float* r = getRow(sy);
                for (int tx = 0; tx < tw; ++tx) acc[size_t(tx)] += r[tx] * fth;
            }
            if (w1 > 0) {
                evalRow(y1, cachedRow.data());
                cachedY = y1;
                const float fw1 = float(w1);
                for (int tx = 0; tx < tw; ++tx) acc[size_t(tx)] += cachedRow[size_t(tx)] * fw1;
            }
            uchar* dst = out.scanLine(ty);
            for (int tx = 0; tx < tw; ++tx) dst[tx] = quantize(acc[size_t(tx)] * invSh);
        }
    } else if (sh == th) {
        std::vector<float> rowBuf(static_cast<size_t>(tw));
        for (int ty = 0; ty < th; ++ty) {
            evalRow(ty, rowBuf.data());
            uchar* dst = out.scanLine(ty);
            for (int tx = 0; tx < tw; ++tx) dst[tx] = quantize(rowBuf[size_t(tx)]);
        }
    } else {
        std::vector<float> buf0(static_cast<size_t>(tw)), buf1(static_cast<size_t>(tw));
        int curY0 = -1, curY1 = -1;
        auto loadRow = [&](int sy, std::vector<float>& dst, int& curY, const std::vector<float>& other, int otherY) {
            if (curY == sy) return;
            if (otherY == sy) { dst = other; curY = sy; return; }
            evalRow(sy, dst.data());
            curY = sy;
        };
        for (int ty = 0; ty < th; ++ty) {
            const double fy = std::clamp((ty + 0.5) * double(sh) / th - 0.5, 0.0, double(sh - 1));
            const int y0 = int(fy);
            const int y1 = std::min(y0 + 1, sh - 1);
            const float f = float(fy - y0);
            const float inf = 1.0f - f;
            loadRow(y0, buf0, curY0, buf1, curY1);
            if (y1 != y0) loadRow(y1, buf1, curY1, buf0, curY0);
            uchar* dst = out.scanLine(ty);
            if (y1 == y0) {
                for (int tx = 0; tx < tw; ++tx) dst[tx] = quantize(buf0[size_t(tx)]);
            } else {
                for (int tx = 0; tx < tw; ++tx)
                    dst[tx] = quantize(buf0[size_t(tx)] * inf + buf1[size_t(tx)] * f);
            }
        }
    }
    return out;
}

QSize peekImageSize(const uchar* data, qsizetype len) {
    if (data && comic_art::isJxl(data, std::size_t(std::max<qsizetype>(len, 0)))) {
        std::uint32_t w = 0, h = 0;
        if (comic_art::jxlSize(data, std::size_t(len), w, h) && w <= std::uint32_t(maxDim) && h <= std::uint32_t(maxDim))
            return QSize(int(w), int(h));
        return {};
    }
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
    const int blocks = upscale > 1 ? 5 : 4;
    auto shrunkSize = [&](qint64 w, qint64 h) -> QSize {
        if (w <= 0 || h <= 0) return {};
        const qint64 bw = w * upscale, bh = h * upscale;
        if (bw <= 0 || bh <= 0 || bw > std::numeric_limits<int>::max() || bh > std::numeric_limits<int>::max())
            return {};
        const qint64 sw = bw / blocks, sh = bh / blocks;
        if (sw <= 0 || sh <= 0 || sw > std::numeric_limits<int>::max() || sh > std::numeric_limits<int>::max())
            return {};
        return QSize(int(sw), int(sh));
    };
    auto exceedsLimit = [&](qint64 w, qint64 h, qsizetype decodeKiB) {
        const QSize shrunk = shrunkSize(w, h);
        if (shrunk.isEmpty()) return true;
        return maxResultKiB > 0 && gray8KiB(shrunk.width(), shrunk.height()) + decodeKiB > maxResultKiB;
    };
    if (!existingRgb32.isNull()) {
        const int w = existingRgb32.width(), h = existingRgb32.height();
        const QSize shrunk = shrunkSize(w, h);
        if (shrunk.isEmpty() || exceedsLimit(w, h, 0)) return {};
        return resampleGraySeparable(w, h, shrunk, false, [&](int sy, uchar* dst) -> const uchar* {
            const auto* src = reinterpret_cast<const QRgb*>(existingRgb32.constScanLine(sy));
            for (int x = 0; x < w; ++x) dst[x] = uchar(255 - qGray(src[x]));
            return dst;
        });
    }
    const QByteArray bytes = rawResourceBytes(plane, customBlob);
    if (maxResultKiB > 0 && !bytes.isEmpty()) {
        const auto* b = reinterpret_cast<const uchar*>(bytes.constData());
        const BmpHeaderInfo bmp = peekBmpInfo(b, bytes.size());
        if (bmp.valid) {
            const bool direct4x4 = upscale == 1 && bmp.bitCount == 1 && bmp.compression == 0 &&
                                   bmp.bottomUp && (bmp.width % 4 == 0) && (bmp.height % 4 == 0);
            const qsizetype decodeKiB = direct4x4 ? 0
                                      : (bmp.bitCount == 1 ? mono1KiB(bmp.width, bmp.height)
                                                           : rgb32KiB(bmp.width, bmp.height));
            if (exceedsLimit(bmp.width, bmp.height, decodeKiB)) return {};
        } else {
            const QSize peeked = peekImageSize(b, bytes.size());
            if (!peeked.isEmpty() && exceedsLimit(peeked.width(), peeked.height(), rgb32KiB(peeked)))
                return {};
        }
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
            if (exceedsLimit(w, h, 0)) return {};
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
                    QImage cover(sw, sh, QImage::Format_Grayscale8);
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
                    return cover;
                }
            }
        }
    }
    // Stream directly from the decoded source into the compact soft mask without
    // allocating an upscaled (e.g. 8192x8192) or 4-channel intermediate.
    QImage raw = decodeRawData(plane, bytes);
    if (raw.isNull()) return {};
    const int w = raw.width(), h = raw.height();
    const QSize shrunk = shrunkSize(w, h);
    const qsizetype rawKiB = qsizetype(raw.sizeInBytes() / 1024) + 1;
    if (shrunk.isEmpty() || exceedsLimit(w, h, rawKiB)) return {};
    if (raw.format() == QImage::Format_Mono) {
        const uchar g0 = uchar(255 - qGray(raw.color(0)));
        const uchar g1 = uchar(255 - qGray(raw.color(1)));
        const int fullBytes = w >> 3;
        return resampleGraySeparable(w, h, shrunk, false, [&](int sy, uchar* dst) -> const uchar* {
            const uchar* src = raw.constScanLine(sy);
            uchar* out = dst;
            for (int i = 0; i < fullBytes; ++i) {
                const uchar bv = src[i];
                out[0] = (bv & 0x80) ? g1 : g0;
                out[1] = (bv & 0x40) ? g1 : g0;
                out[2] = (bv & 0x20) ? g1 : g0;
                out[3] = (bv & 0x10) ? g1 : g0;
                out[4] = (bv & 0x08) ? g1 : g0;
                out[5] = (bv & 0x04) ? g1 : g0;
                out[6] = (bv & 0x02) ? g1 : g0;
                out[7] = (bv & 0x01) ? g1 : g0;
                out += 8;
            }
            for (int x = fullBytes << 3; x < w; ++x)
                *out++ = (src[x >> 3] & (0x80 >> (x & 7))) ? g1 : g0;
            return dst;
        });
    }
    if (raw.format() == QImage::Format_Grayscale8) {
        return resampleGraySeparable(w, h, shrunk, false, [&](int sy, uchar* dst) -> const uchar* {
            const uchar* src = raw.constScanLine(sy);
            for (int x = 0; x < w; ++x) dst[x] = uchar(255 - src[x]);
            return dst;
        });
    }
    if (raw.format() == QImage::Format_Indexed8) {
        std::array<uchar, 256> lut;
        lut.fill(255);
        const auto colors = raw.colorTable();
        for (qsizetype i = 0; i < colors.size() && i < 256; ++i)
            lut[size_t(i)] = uchar(255 - qGray(colors[i]));
        return resampleGraySeparable(w, h, shrunk, false, [&](int sy, uchar* dst) -> const uchar* {
            const uchar* src = raw.constScanLine(sy);
            for (int x = 0; x < w; ++x) dst[x] = lut[src[x]];
            return dst;
        });
    }
    const bool directRgb = raw.format() == QImage::Format_RGB32 || raw.format() == QImage::Format_ARGB32;
    return resampleGraySeparable(w, h, shrunk, false, [&](int sy, uchar* dst) -> const uchar* {
        QImage rowRgb;
        const QRgb* src = nullptr;
        if (directRgb) {
            src = reinterpret_cast<const QRgb*>(raw.constScanLine(sy));
        } else {
            QImage row(raw.constScanLine(sy), w, 1, raw.bytesPerLine(), raw.format());
            if (raw.colorCount() > 0) row.setColorTable(raw.colorTable());
            rowRgb = row.convertToFormat(QImage::Format_RGB32);
            if (rowRgb.isNull()) { std::memset(dst, 0, size_t(w)); return dst; }
            src = reinterpret_cast<const QRgb*>(rowRgb.constScanLine(0));
        }
        for (int x = 0; x < w; ++x) dst[x] = uchar(255 - qGray(src[x]));
        return dst;
    });
}

// Evaluate contrast-sharpened smooth coverage directly from the downscaled
// soft mask into `size` in 1-channel Grayscale8, avoiding any full-8x
// intermediate buffer or 4-channel ARGB32 conversion.
QImage scaleCoverage(const QImage& soft, QSize size) {
    if (soft.isNull() || size.isEmpty()) return {};
    const QImage gray = soft.format() == QImage::Format_Grayscale8 ? soft : soft.convertToFormat(QImage::Format_Grayscale8);
    if (gray.isNull()) return {};
    const int sw = gray.width(), sh = gray.height();
    const int tw = size.width(), th = size.height();

    static constexpr auto contrastLut = [] {
        std::array<uchar, 256> lut{};
        for (int i = 0; i < 256; ++i)
            lut[i] = uchar(std::clamp((i - 128) * 3 + 128, 0, 255));
        return lut;
    }();

    // When downscaling either axis, integrate exact area coverage over every source
    // pixel in each destination footprint so thin strokes can never be skipped.
    if (sw > tw || sh > th) {
        const uchar* base = gray.constBits();
        const qsizetype stride = gray.bytesPerLine();
        return resampleGraySeparable(sw, sh, size, true, [&](int sy, uchar* dst) -> const uchar* {
            const uchar* src = base + qsizetype(sy) * stride;
            for (int sx = 0; sx < sw; ++sx) dst[sx] = contrastLut[src[sx]];
            return dst;
        });
    }

    // Upscaling or 1:1 on both axes (sw <= tw && sh <= th): 2x2 bilinear + contrast
    // supersampling has step <= 0.5 source pixels so every source pixel contributes
    // while keeping high-DPI silhouette curves sharp.
    QImage out(tw, th, QImage::Format_Grayscale8);
    if (out.isNull()) return {};
    constexpr int sxSamples = 2, sySamples = 2;
    constexpr int totalSamples = sxSamples * sySamples;
    constexpr int halfSamples = totalSamples / 2;

    struct Coord { int i0, i1, frac; };
    std::vector<Coord> xCoords(size_t(tw) * sxSamples);
    for (int tx = 0; tx < tw; ++tx) {
        for (int k = 0; k < sxSamples; ++k) {
            const double fx = std::clamp((tx + (k + 0.5) / sxSamples) * double(sw) / tw - 0.5, 0.0, double(sw - 1));
            const int i0 = int(fx);
            const int i1 = std::min(i0 + 1, sw - 1);
            xCoords[size_t(tx) * sxSamples + k] = {i0, i1, int((fx - i0) * 256.0 + 0.5)};
        }
    }
    std::vector<Coord> yCoords(size_t(th) * sySamples);
    for (int ty = 0; ty < th; ++ty) {
        for (int k = 0; k < sySamples; ++k) {
            const double fy = std::clamp((ty + (k + 0.5) / sySamples) * double(sh) / th - 0.5, 0.0, double(sh - 1));
            const int i0 = int(fy);
            const int i1 = std::min(i0 + 1, sh - 1);
            yCoords[size_t(ty) * sySamples + k] = {i0, i1, int((fy - i0) * 256.0 + 0.5)};
        }
    }

    const uchar* base = gray.constBits();
    const qsizetype stride = gray.bytesPerLine();
    for (int ty = 0; ty < th; ++ty) {
        uchar* dst = out.scanLine(ty);
        const uchar* r0[2];
        const uchar* r1[2];
        int yf[2];
        for (int ky = 0; ky < sySamples; ++ky) {
            const auto& yc = yCoords[size_t(ty) * sySamples + ky];
            r0[ky] = base + qsizetype(yc.i0) * stride;
            r1[ky] = base + qsizetype(yc.i1) * stride;
            yf[ky] = yc.frac;
        }
        const int yMin = yCoords[size_t(ty) * sySamples].i0;
        const int yMax = yCoords[size_t(ty) * sySamples + sySamples - 1].i1;
        for (int tx = 0; tx < tw; ++tx) {
            const auto* xc = &xCoords[size_t(tx) * sxSamples];
            const int xMin = xc[0].i0, xMax = xc[sxSamples - 1].i1;
            const uchar c0 = r0[0][xMin];
            if (c0 == 0 || c0 == 255) {
                bool flat = true;
                for (int yy = yMin; yy <= yMax && flat; ++yy) {
                    const uchar* row = base + qsizetype(yy) * stride;
                    for (int xx = xMin; xx <= xMax; ++xx) {
                        if (row[xx] != c0) { flat = false; break; }
                    }
                }
                if (flat) { dst[tx] = c0; continue; }
            }
            int acc = 0;
            for (int ky = 0; ky < sySamples; ++ky) {
                const uchar* a0 = r0[ky];
                const uchar* a1 = r1[ky];
                const int fy = yf[ky], ify = 256 - fy;
                for (int kx = 0; kx < sxSamples; ++kx) {
                    const int i0 = xc[kx].i0, i1 = xc[kx].i1, fx = xc[kx].frac, ifx = 256 - fx;
                    const int top = a0[i0] * ifx + a0[i1] * fx;
                    const int bot = a1[i0] * ifx + a1[i1] * fx;
                    acc += contrastLut[(top * ify + bot * fy + 32768) >> 16];
                }
            }
            dst[tx] = uchar((acc + halfSamples) / totalSamples);
        }
    }
    return out;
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

struct U128 {
    uint64_t hi{}, lo{};
    static U128 mul64(uint64_t a, uint64_t b) {
        const uint64_t a0 = a & 0xffffffffu, a1 = a >> 32;
        const uint64_t b0 = b & 0xffffffffu, b1 = b >> 32;
        const uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
        const uint64_t mid = (p00 >> 32) + (p01 & 0xffffffffu) + (p10 & 0xffffffffu);
        return {p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32), (p00 & 0xffffffffu) | (mid << 32)};
    }
    void add(U128 v) { lo += v.lo; hi += v.hi + (lo < v.lo ? 1u : 0u); }
    void sub(U128 v) { hi -= v.hi + (lo < v.lo ? 1u : 0u); lo -= v.lo; }
    bool ge(U128 v) const { return hi > v.hi || (hi == v.hi && lo >= v.lo); }
    bool isZero() const { return hi == 0 && lo == 0; }
};

uchar roundCoverageByte(U128 acc, U128 denom) {
    if (acc.isZero()) return 0;
    if (acc.ge(denom)) return 255;
    // Exact half-up rounding of acc * 255 / denom; denom < 2^124 so 2*rem + acc < 3*denom < 2^126.
    int q = 0;
    U128 rem{};
    for (int bit = 0; bit < 8; ++bit) {
        rem.add(rem);
        rem.add(acc);
        q <<= 1;
        while (rem.ge(denom)) { rem.sub(denom); ++q; }
    }
    rem.add(rem);
    if (rem.ge(denom)) ++q;
    return uchar(q == 0 ? 1 : q);
}

struct PortraitResult {
    QImage image;
    bool definitive{};
};

PortraitResult buildPortraitImage(const QImage& drawing, QImage mask, QImage aura,
                                  bool wholeBody, bool expectMask = false, bool expectAura = false) {
    if (drawing.isNull()) return {};
    const int w = drawing.width(), h = drawing.height();
    if (wholeBody) {
        std::vector<uint8_t> clear((size_t(w) * size_t(h) + 7) / 8, 0);
        auto isClear = [&](int x, int y) {
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            return (clear[i >> 3] & (1u << (i & 7))) != 0;
        };
        std::vector<QPoint> todo;
        auto tryPush = [&](int x, int y) {
            if (x < 0 || y < 0 || x >= w || y >= h || isClear(x, y)) return;
            const QRgb px = reinterpret_cast<const QRgb*>(drawing.constScanLine(y))[x];
            if (qMin(qRed(px), qMin(qGreen(px), qBlue(px))) < 235) return;
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            clear[i >> 3] |= uint8_t(1u << (i & 7));
            todo.emplace_back(x, y);
        };
        for (int x = 0; x < w; ++x) { tryPush(x, 0); tryPush(x, h - 1); }
        for (int y = 0; y < h; ++y) { tryPush(0, y); tryPush(w - 1, y); }
        while (!todo.empty()) {
            const QPoint p = todo.back();
            todo.pop_back();
            tryPush(p.x() + 1, p.y());
            tryPush(p.x() - 1, p.y());
            tryPush(p.x(), p.y() + 1);
            tryPush(p.x(), p.y() - 1);
        }
        int minX = w, minY = h, maxX = -1, maxY = -1;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (!isClear(x, y)) {
                    if (x < minX) minX = x;
                    if (x > maxX) maxX = x;
                    if (y < minY) minY = y;
                    if (y > maxY) maxY = y;
                }
        if (maxX < minX || maxY < minY) return {{}, true};
        QImage cropped(maxX - minX + 1, maxY - minY + 1, QImage::Format_ARGB32);
        if (cropped.isNull()) return {};
        for (int y = minY; y <= maxY; ++y) {
            const auto* src = reinterpret_cast<const QRgb*>(drawing.constScanLine(y));
            auto* dst = reinterpret_cast<QRgb*>(cropped.scanLine(y - minY));
            for (int x = minX; x <= maxX; ++x)
                dst[x - minX] = isClear(x, y) ? 0 : (0xff000000u | (src[x] & 0x00ffffffu));
        }
        return {std::move(cropped), true};
    }
    if ((expectMask && mask.isNull()) || (expectAura && aura.isNull())) return {};
    if (mask.isNull() && aura.isNull()) {
        // Scan colour and tight non-white crop bounds in one pass so we allocate
        // only the final cropped cutout (never three full-size images at once).
        bool colour = false;
        int minX = w, minY = h, maxX = -1, maxY = -1;
        for (int y = 0; y < h; ++y) {
            const auto* line = reinterpret_cast<const QRgb*>(drawing.constScanLine(y));
            for (int x = 0; x < w; ++x) {
                const QRgb px = line[x];
                if (!colour && (qRed(px) != qGreen(px) || qGreen(px) != qBlue(px))) colour = true;
                if (qGray(px) < 250) {
                    if (x < minX) minX = x;
                    if (x > maxX) maxX = x;
                    if (y < minY) minY = y;
                    if (y > maxY) maxY = y;
                }
            }
        }
        if (!colour || maxX < minX || maxY < minY) return {{}, true};
        QImage cropped(maxX - minX + 1, maxY - minY + 1, QImage::Format_ARGB32);
        if (cropped.isNull()) return {};
        for (int y = minY; y <= maxY; ++y) {
            const auto* src = reinterpret_cast<const QRgb*>(drawing.constScanLine(y));
            auto* dst = reinterpret_cast<QRgb*>(cropped.scanLine(y - minY));
            for (int x = minX; x <= maxX; ++x)
                dst[x - minX] = qGray(src[x]) < 250 ? (0xff000000u | (src[x] & 0x00ffffffu)) : 0;
        }
        return {std::move(cropped), true};
    }
    bool colour = false;
    for (int y = 0; y < h && !colour; ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(drawing.constScanLine(y));
        for (int x = 0; x < w; ++x)
            if (qRed(line[x]) != qGreen(line[x]) || qGreen(line[x]) != qBlue(line[x])) { colour = true; break; }
    }
    if (!colour) return {{}, true};
    auto prepPlane = [](QImage& img) {
        if (!img.isNull() && img.format() != QImage::Format_Mono && img.format() != QImage::Format_RGB32)
            img = img.convertToFormat(QImage::Format_RGB32);
    };
    prepPlane(mask);
    prepPlane(aura);
    if ((expectMask && mask.isNull()) || (expectAura && aura.isNull())) return {};

    const bool hasM = !mask.isNull(), hasA = !aura.isNull();
    const bool mMono = hasM && mask.format() == QImage::Format_Mono;
    const bool aMono = hasA && aura.format() == QImage::Format_Mono;
    const bool mBit0 = mMono && qGray(mask.color(0)) < 128;
    const bool mBit1 = mMono && qGray(mask.color(1)) < 128;
    const bool aBit0 = aMono && qGray(aura.color(0)) < 128;
    const bool aBit1 = aMono && qGray(aura.color(1)) < 128;
    const bool sameMonoSize = (!hasM || mMono) && (!hasA || aMono) &&
                              (!hasM || !hasA || mask.size() == aura.size());
    const QSize monoSz = hasM ? mask.size() : aura.size();
    const int kx = sameMonoSize && w > 0 && monoSz.width() % w == 0 ? monoSz.width() / w : 0;
    const int ky = sameMonoSize && h > 0 && monoSz.height() % h == 0 ? monoSz.height() / h : 0;
    const bool fastMonoBox = sameMonoSize && kx == ky && (kx == 1 || kx == 2 || kx == 4 || kx == 8);

    QImage cov;
    if (fastMonoBox) {
        cov = QImage(w, h, QImage::Format_Grayscale8);
        if (cov.isNull()) return {};
        const bool allDark = (hasM && mBit0 && mBit1) || (hasA && aBit0 && aBit1);
        const bool useM = hasM && (mBit0 != mBit1);
        const bool useA = hasA && (aBit0 != aBit1);
        const uchar mXor = mBit0 ? 0xffu : 0x00u;
        const uchar aXor = aBit0 ? 0xffu : 0x00u;
        static constexpr uchar pop4[16] = {0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4};
        static constexpr uchar pop2[4]  = {0,1,1,2};
        for (int y = 0; y < h; ++y) {
            uchar* dst = cov.scanLine(y);
            if (allDark) {
                std::memset(dst, 255, size_t(w));
                continue;
            }
            if (!useM && !useA) {
                std::memset(dst, 0, size_t(w));
                continue;
            }
            const uchar* mRows[8]{};
            const uchar* aRows[8]{};
            for (int dy = 0; dy < kx; ++dy) {
                if (useM) mRows[dy] = mask.constScanLine(y * kx + dy);
                if (useA) aRows[dy] = aura.constScanLine(y * kx + dy);
            }
            if (kx == 1) {
                for (int x = 0; x < w; ++x) {
                    const uchar bit = uchar(0x80u >> (x & 7));
                    const bool hit = (useM && ((mRows[0][x >> 3] ^ mXor) & bit)) ||
                                     (useA && ((aRows[0][x >> 3] ^ aXor) & bit));
                    dst[x] = hit ? 255 : 0;
                }
            } else if (kx == 8) {
                for (int x = 0; x < w; ++x) {
                    int count = 0;
                    for (int dy = 0; dy < 8; ++dy) {
                        uchar bits = 0;
                        if (useM) bits |= uchar(mRows[dy][x] ^ mXor);
                        if (useA) bits |= uchar(aRows[dy][x] ^ aXor);
                        count += std::popcount(bits);
                    }
                    dst[x] = count ? uchar(std::max(1, (count * 255 + 32) / 64)) : 0;
                }
            } else if (kx == 4) {
                for (int x = 0; x < w; ++x) {
                    const int byteIdx = x >> 1;
                    const int shift = (x & 1) ? 0 : 4;
                    int count = 0;
                    for (int dy = 0; dy < 4; ++dy) {
                        uchar bits = 0;
                        if (useM) bits |= uchar(mRows[dy][byteIdx] ^ mXor);
                        if (useA) bits |= uchar(aRows[dy][byteIdx] ^ aXor);
                        count += pop4[(bits >> shift) & 15];
                    }
                    dst[x] = count ? uchar(std::max(1, (count * 255 + 8) / 16)) : 0;
                }
            } else { // kx == 2
                for (int x = 0; x < w; ++x) {
                    const int byteIdx = x >> 2;
                    const int shift = 6 - 2 * (x & 3);
                    int count = 0;
                    for (int dy = 0; dy < 2; ++dy) {
                        uchar bits = 0;
                        if (useM) bits |= uchar(mRows[dy][byteIdx] ^ mXor);
                        if (useA) bits |= uchar(aRows[dy][byteIdx] ^ aXor);
                        count += pop2[(bits >> shift) & 3];
                    }
                    dst[x] = count ? uchar((count * 255 + 2) / 4) : 0;
                }
            }
        }
    } else if (hasM && hasA && mask.size() != aura.size()) {
        // Exact 2D area-integrated coverage of (mask || aura) across arbitrary unequal
        // plane dimensions using overflow-free integer boundary walks (no LCM, no float).
        cov = QImage(w, h, QImage::Format_Grayscale8);
        if (cov.isNull()) return {};
        const int mw = mask.width(), mh = mask.height();
        const int aw = aura.width(), ah = aura.height();
        const uint64_t pixEndX = uint64_t(mw) * uint64_t(aw);
        const uint64_t stepXM  = uint64_t(w)  * uint64_t(aw);
        const uint64_t stepXA  = uint64_t(w)  * uint64_t(mw);
        const uint64_t pixEndY = uint64_t(mh) * uint64_t(ah);
        const uint64_t stepYM  = uint64_t(h)  * uint64_t(ah);
        const uint64_t stepYA  = uint64_t(h)  * uint64_t(mh);
        const U128 denom = U128::mul64(pixEndX, pixEndY);

        std::vector<uint64_t> stripX(static_cast<size_t>(w));
        std::vector<U128> rowAcc(static_cast<size_t>(w));
        int lastMy = -1, lastAy = -1;
        auto rowEqual = [](const QImage& img, bool mono, int y0, int y1) {
            if (y0 == y1) return true;
            if (y0 < 0) return false;
            const uchar* a = img.constScanLine(y0);
            const uchar* b = img.constScanLine(y1);
            const int pw = img.width();
            if (mono) {
                const int full = pw >> 3, tail = pw & 7;
                if (full && std::memcmp(a, b, size_t(full)) != 0) return false;
                return !tail || (((a[full] ^ b[full]) & uchar(0xffu << (8 - tail))) == 0);
            }
            return std::memcmp(a, b, size_t(pw) * sizeof(QRgb)) == 0;
        };
        auto computeStrip = [&](int my, int ay) {
            if (rowEqual(mask, mMono, lastMy, my) && rowEqual(aura, aMono, lastAy, ay)) {
                lastMy = my;
                lastAy = ay;
                return;
            }
            lastMy = my;
            lastAy = ay;
            const uchar* mb = mMono ? mask.constScanLine(my) : nullptr;
            const uchar* ab = aMono ? aura.constScanLine(ay) : nullptr;
            const auto* mr = !mMono ? reinterpret_cast<const QRgb*>(mask.constScanLine(my)) : nullptr;
            const auto* ar = !aMono ? reinterpret_cast<const QRgb*>(aura.constScanLine(ay)) : nullptr;
            auto mAt = [&](int x) { return mMono ? ((mb[x >> 3] & (0x80 >> (x & 7))) ? mBit1 : mBit0) : (qGray(mr[x]) < 128); };
            auto aAt = [&](int x) { return aMono ? ((ab[x >> 3] & (0x80 >> (x & 7))) ? aBit1 : aBit0) : (qGray(ar[x]) < 128); };
            int mx = 0, ax = 0;
            uint64_t nextXM = stepXM, nextXA = stepXA;
            bool inM = mAt(0), inA = aAt(0);
            for (int tx = 0; tx < w; ++tx) {
                uint64_t xCur = 0, accX = 0;
                while (xCur < pixEndX) {
                    const uint64_t xNext = std::min({pixEndX, nextXM, nextXA});
                    if (inM || inA) accX += xNext - xCur;
                    xCur = xNext;
                    if (xCur < pixEndX) {
                        if (xCur == nextXM) { if (++mx < mw) inM = mAt(mx); nextXM += stepXM; }
                        if (xCur == nextXA) { if (++ax < aw) inA = aAt(ax); nextXA += stepXA; }
                    }
                }
                stripX[size_t(tx)] = accX;
                if (nextXM == pixEndX) { if (++mx < mw) inM = mAt(mx); nextXM = stepXM; }
                else nextXM -= pixEndX;
                if (nextXA == pixEndX) { if (++ax < aw) inA = aAt(ax); nextXA = stepXA; }
                else nextXA -= pixEndX;
            }
        };
        int my = 0, ay = 0;
        uint64_t nextYM = stepYM, nextYA = stepYA;
        for (int ty = 0; ty < h; ++ty) {
            std::fill(rowAcc.begin(), rowAcc.end(), U128{});
            uint64_t yCur = 0;
            while (yCur < pixEndY) {
                const uint64_t yNext = std::min({pixEndY, nextYM, nextYA});
                const uint64_t dy = yNext - yCur;
                computeStrip(my, ay);
                for (int x = 0; x < w; ++x)
                    if (const uint64_t sx = stripX[size_t(x)]) rowAcc[size_t(x)].add(U128::mul64(sx, dy));
                yCur = yNext;
                if (yCur < pixEndY) {
                    if (yCur == nextYM) { ++my; nextYM += stepYM; }
                    if (yCur == nextYA) { ++ay; nextYA += stepYA; }
                }
            }
            if (nextYM == pixEndY) { ++my; nextYM = stepYM; }
            else nextYM -= pixEndY;
            if (nextYA == pixEndY) { ++ay; nextYA = stepYA; }
            else nextYA -= pixEndY;
            uchar* dst = cov.scanLine(ty);
            for (int x = 0; x < w; ++x) dst[x] = roundCoverageByte(rowAcc[size_t(x)], denom);
        }
    } else {
        const QSize sz = hasM ? mask.size() : aura.size();
        const int pw = sz.width(), ph = sz.height();
        cov = resampleGraySeparable(pw, ph, QSize(w, h), true, [&](int sy, uchar* dst) -> const uchar* {
            const uchar* mb = (hasM && mMono) ? mask.constScanLine(sy) : nullptr;
            const uchar* ab = (hasA && aMono) ? aura.constScanLine(sy) : nullptr;
            const auto* mr = (hasM && !mMono) ? reinterpret_cast<const QRgb*>(mask.constScanLine(sy)) : nullptr;
            const auto* ar = (hasA && !aMono) ? reinterpret_cast<const QRgb*>(aura.constScanLine(sy)) : nullptr;
            for (int x = 0; x < pw; ++x) {
                const bool inM = hasM && (mMono ? ((mb[x >> 3] & (0x80 >> (x & 7))) ? mBit1 : mBit0) : (qGray(mr[x]) < 128));
                const bool inA = hasA && (aMono ? ((ab[x >> 3] & (0x80 >> (x & 7))) ? aBit1 : aBit0) : (qGray(ar[x]) < 128));
                dst[x] = (inM || inA) ? 255 : 0;
            }
            return dst;
        });
        if (cov.isNull()) return {};
    }
    mask = {};
    aura = {};

    int minX = w, minY = h, maxX = -1, maxY = -1;
    for (int y = 0; y < h; ++y) {
        const uchar* c = cov.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            if (!c[x]) continue;
            if (x < minX) minX = x;
            if (x > maxX) maxX = x;
            if (y < minY) minY = y;
            if (y > maxY) maxY = y;
        }
    }
    if (maxX < minX || maxY < minY) return {{}, true};
    QImage cropped(maxX - minX + 1, maxY - minY + 1, QImage::Format_ARGB32);
    if (cropped.isNull()) return {};
    for (int y = minY; y <= maxY; ++y) {
        const auto* src = reinterpret_cast<const QRgb*>(drawing.constScanLine(y));
        const uchar* c = cov.constScanLine(y);
        auto* dst = reinterpret_cast<QRgb*>(cropped.scanLine(y - minY));
        for (int x = minX; x <= maxX; ++x) {
            const uchar a = c[x];
            dst[x - minX] = a ? ((QRgb(a) << 24) | (src[x] & 0x00ffffffu)) : 0;
        }
    }
    return {std::move(cropped), true};
}

QSize backdropNeedSize(QSize physSize, QRect crop, classic_panel::Dimensions baseSize) {
    if (physSize.isEmpty() || crop.isEmpty() || baseSize.width <= 0 || baseSize.height <= 0)
        return physSize;
    const double needW = std::clamp(std::ceil(double(physSize.width()) * baseSize.width / crop.width()), 1.0, double(maxDim));
    const double needH = std::clamp(std::ceil(double(physSize.height()) * baseSize.height / crop.height()), 1.0, double(maxDim));
    return QSize(int(needW), int(needH));
}

QRectF backdropSourceRect(QSize detailSize, QRect crop, classic_panel::Dimensions baseSize) {
    if (detailSize.isEmpty() || crop.isEmpty() || baseSize.width <= 0 || baseSize.height <= 0)
        return {};
    const qreal sx = qreal(detailSize.width()) / baseSize.width;
    const qreal sy = qreal(detailSize.height()) / baseSize.height;
    return QRectF(crop.x() * sx, crop.y() * sy, crop.width() * sx, crop.height() * sy);
}

QImage buildBackdropTile(const QImage& detail, const QRectF& srcRect, QSize physSize) {
    if (detail.isNull() || srcRect.isEmpty() || physSize.isEmpty()) return {};
    QImage tile(physSize, QImage::Format_RGB32);
    if (tile.isNull()) return {};
    QPainter p(&tile);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(QRectF(QPointF(0, 0), QSizeF(physSize)), detail, srcRect);
    p.end();
    return tile;
}

// Estimate decoded plane working-set KiB (RGB32 for images, Grayscale8 result
// plus any transient decoded source plane for soft masks) without decompressing
// a bundled .rcc resource.
qsizetype estimatePlaneKiB(const QString& name, const QByteArray& customBlob,
                           const QImage* cached, classic_panel::Dimensions baseSize,
                           int upscale, bool isMask, int hintScale = 0, QSize needed = {}) {
    if (cached && !cached->isNull()) return qsizetype(cached->sizeInBytes() / 1024) + 1;
    const bool maybeJpeg = !isMask && (!customBlob.isEmpty() ? isJpegBytes(customBlob)
                                                             : name.endsWith(QStringLiteral(".jpg"), Qt::CaseInsensitive));
    const int blocks = upscale > 1 ? 5 : 4;
    auto maskWorkKiB = [&](qint64 srcW, qint64 srcH, const BmpHeaderInfo* bmp) {
        const qsizetype outKiB = gray8KiB((srcW * upscale) / blocks, (srcH * upscale) / blocks);
        if (bmp && bmp->valid) {
            const bool direct4x4 = upscale == 1 && bmp->bitCount == 1 && bmp->compression == 0 &&
                                   bmp->bottomUp && (bmp->width % 4 == 0) && (bmp->height % 4 == 0);
            if (direct4x4) return outKiB;
            return outKiB + (bmp->bitCount == 1 ? mono1KiB(srcW, srcH) : rgb32KiB(srcW, srcH));
        }
        return outKiB + (upscale == 1 ? 0 : mono1KiB(srcW, srcH));
    };
    auto sizeKiB = [&](qint64 w, qint64 h) {
        if (isMask) return gray8KiB(w / blocks, h / blocks);
        if (maybeJpeg && !needed.isEmpty() && w > 0 && h > 0 && w <= maxDim && h <= maxDim) {
            const QSize full{int(w), int(h)};
            const QSize dec = jpegDecodedSize(full, jpegDecodeDenom(full, needed));
            return rgb32KiB(dec);
        }
        return rgb32KiB(w, h);
    };
    if (!customBlob.isEmpty()) {
        const auto* data = reinterpret_cast<const uchar*>(customBlob.constData());
        if (isMask) {
            const BmpHeaderInfo bmp = peekBmpInfo(data, customBlob.size());
            if (bmp.valid) return maskWorkKiB(bmp.width, bmp.height, &bmp);
            const QSize sz = peekImageSize(data, customBlob.size());
            if (!sz.isEmpty()) return gray8KiB((qint64(sz.width()) * upscale) / blocks,
                                               (qint64(sz.height()) * upscale) / blocks) + rgb32KiB(sz);
        } else {
            const QSize sz = peekImageSize(data, customBlob.size());
            if (!sz.isEmpty()) return sizeKiB(qint64(sz.width()) * upscale, qint64(sz.height()) * upscale);
        }
    } else if (!name.isEmpty()) {
        const QResource res(QStringLiteral(":/classic/") + name);
        if (res.isValid()) {
            if (res.compressionAlgorithm() == QResource::NoCompression) {
                if (isMask) {
                    const BmpHeaderInfo bmp = peekBmpInfo(res.data(), res.size());
                    if (bmp.valid) return maskWorkKiB(bmp.width, bmp.height, &bmp);
                }
                const QSize sz = peekImageSize(res.data(), res.size());
                if (!sz.isEmpty()) return sizeKiB(qint64(sz.width()) * upscale, qint64(sz.height()) * upscale);
            }
            const qint64 uncomp = res.uncompressedSize();
            if (isMask && uncomp > 62) {
                const qsizetype outKiB = qsizetype(((uncomp - 62) * 8 * upscale * upscale) / (qint64(blocks) * blocks * 1024) + 1);
                return upscale == 1 ? outKiB : outKiB + qsizetype(uncomp / 1024) + 1;
            }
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
QString backdropKeyFor(const QString& name, QSize detailSize, QRect crop, QSize physSize) {
    return QStringLiteral("bg|") + name + u'|' +
           QString::number(detailSize.width()) + u'x' + QString::number(detailSize.height()) + u'|' +
           QString::number(crop.x()) + u',' + QString::number(crop.y()) + u',' +
           QString::number(crop.width()) + u',' + QString::number(crop.height()) + u'@' +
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

QImage ClassicArt::image(const QString& name, QSize needed) {
    if (name.isEmpty()) return {};
    const auto custom = customBlobs().constFind(name);
    const QByteArray blob = custom != customBlobs().cend() ? *custom : QByteArray{};
    if (directRender_) return decodeRgb32(name, blob, needed);
    if (needed.isEmpty()) {
        if (const QImage* cached = images_.object(name)) return *cached;
        QSize full;
        bool jpeg = false;
        QImage bitmap = decodeRgb32(name, blob, {}, &full, nullptr, &jpeg);
        if (bitmap.isNull()) return {};
        if (!full.isEmpty()) planeInfo_.insert(name, {full, jpeg});
        const qsizetype cost = qsizetype(bitmap.sizeInBytes() / 1024) + 1;
        images_.insert(name, new QImage(bitmap), cost);
        return bitmap;
    }
    if (const auto info = planeInfo_.constFind(name); info != planeInfo_.cend()) {
        const int denom = info->jpeg ? jpegDecodeDenom(info->size, needed) : 1;
        const QString key = imageKeyFor(name, denom);
        if (const QImage* cached = images_.object(key)) return *cached;
        QImage bitmap = decodeRgb32(name, blob, info->jpeg ? needed : QSize{});
        if (bitmap.isNull()) return {};
        const qsizetype cost = qsizetype(bitmap.sizeInBytes() / 1024) + 1;
        images_.insert(key, new QImage(bitmap), cost);
        return bitmap;
    }
    QSize full;
    int denom = 1;
    bool jpeg = false;
    QImage bitmap = decodeRgb32(name, blob, needed, &full, &denom, &jpeg);
    if (bitmap.isNull()) return {};
    if (!full.isEmpty()) planeInfo_.insert(name, {full, jpeg});
    const QString key = imageKeyFor(name, denom);
    const qsizetype cost = qsizetype(bitmap.sizeInBytes() / 1024) + 1;
    images_.insert(key, new QImage(bitmap), cost);
    return bitmap;
}

QSize ClassicArt::portraitDrawNeed(const ArtPose& face, QSize physBounds) {
    if (physBounds.isEmpty()) return {};
    const bool detail = !face.drawingHD.isEmpty();
    const QString maskName = detail && !face.maskHD.isEmpty() ? face.maskHD : face.mask;
    const QString auraName = detail && !face.auraHD.isEmpty() ? face.auraHD : face.aura;
    if (maskName.isEmpty() && auraName.isEmpty()) return {};
    const QString key = maskName + u'|' + auraName;
    if (!directRender_) {
        if (const auto it = portraitBounds_.constFind(key); it != portraitBounds_.cend())
            return portraitNeedSize(physBounds, it->norm, it->planeSize);
    }
    auto blobOf = [](const QString& n) -> QByteArray {
        if (n.isEmpty()) return {};
        const auto it = customBlobs().constFind(n);
        return it != customBlobs().cend() ? *it : QByteArray{};
    };
    const auto [norm, planeSize] = unionDarkBounds(maskName, blobOf(maskName), auraName, blobOf(auraName), face.size);
    if (!directRender_) portraitBounds_.insert(key, {norm, planeSize});
    return portraitNeedSize(physBounds, norm, planeSize);
}

const QImage* ClassicArt::portrait(const QString& avatar, const ArtPack& pack, QSize needed) {
    const int index = neutral(pack.faces, -1);
    if (directRender_) {
        directPortrait_ = {};
        PortraitResult result;
        if (index < 0) {
            const QImage icon = image(pack.icon);
            if (icon.isNull()) return nullptr;
            result = buildPortraitImage(icon, {}, {}, true);
        } else {
            const ArtPose& face = pack.faces[index];
            const bool detail = !face.drawingHD.isEmpty();
            const QString drawName = detail ? face.drawingHD : face.drawing;
            const QString maskName = detail && !face.maskHD.isEmpty() ? face.maskHD : face.mask;
            const QString auraName = detail && !face.auraHD.isEmpty() ? face.auraHD : face.aura;
            const QSize drawNeed = portraitDrawNeed(face, needed);
            const QImage drawing = image(drawName, drawNeed);
            if (drawing.isNull()) return nullptr;
            result = buildPortraitImage(drawing, maskName.isEmpty() ? QImage{} : loadRaw(maskName),
                                        auraName.isEmpty() ? QImage{} : loadRaw(auraName), false,
                                        !maskName.isEmpty(), !auraName.isEmpty());
        }
        if (!result.definitive || result.image.isNull()) return nullptr;
        directPortrait_ = std::move(result.image);
        return &directPortrait_;
    }
    if (index < 0) {
        if (auto it = portraits_.find({avatar, 1}); it != portraits_.end())
            return it->second.isNull() ? nullptr : &it->second;
        const QImage icon = image(pack.icon);
        if (icon.isNull()) return nullptr;
        PortraitResult result = buildPortraitImage(icon, {}, {}, true);
        if (!result.definitive) return nullptr;
        QImage& out = portraits_[{avatar, 1}];
        out = std::move(result.image);
        return out.isNull() ? nullptr : &out;
    }
    const ArtPose& face = pack.faces[index];
    const bool detail = !face.drawingHD.isEmpty();
    const QString drawName = detail ? face.drawingHD : face.drawing;
    const QString maskName = detail && !face.maskHD.isEmpty() ? face.maskHD : face.mask;
    const QString auraName = detail && !face.auraHD.isEmpty() ? face.auraHD : face.aura;
    const QSize drawNeed = portraitDrawNeed(face, needed);
    if (const auto info = planeInfo_.constFind(drawName); info != planeInfo_.cend()) {
        const int denom = info->jpeg ? jpegDecodeDenom(info->size, drawNeed) : 1;
        if (auto it = portraits_.find({avatar, denom}); it != portraits_.end())
            return it->second.isNull() ? nullptr : &it->second;
    }
    const QImage drawing = image(drawName, drawNeed);
    if (drawing.isNull()) return nullptr;
    int denom = 1;
    if (const auto info = planeInfo_.constFind(drawName); info != planeInfo_.cend() && info->jpeg)
        denom = jpegDecodeDenom(info->size, drawNeed);
    if (auto it = portraits_.find({avatar, denom}); it != portraits_.end())
        return it->second.isNull() ? nullptr : &it->second;
    PortraitResult result = buildPortraitImage(drawing, maskName.isEmpty() ? QImage{} : loadRaw(maskName),
                                               auraName.isEmpty() ? QImage{} : loadRaw(auraName), false,
                                               !maskName.isEmpty(), !auraName.isEmpty());
    if (!result.definitive) return nullptr;
    QImage& out = portraits_[{avatar, denom}];
    out = std::move(result.image);
    return out.isNull() ? nullptr : &out;
}

QImage ClassicArt::directCoverage(const QString& plane, int upscale, QSize size) {
    if (plane.isEmpty() || size.isEmpty()) return {};
    const auto custom = customBlobs().constFind(plane);
    const QImage soft = buildSoftMask(plane, custom != customBlobs().cend() ? *custom : QByteArray{},
                                      QImage{}, upscale);
    return scaleCoverage(soft, size);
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
        const QImage source = image(name, size);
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
    const QImage source = image(name, size);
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
    struct ImgSpec { QString key, name; QSize needed; qsizetype estKiB{}; };
    struct MaskSpec { QString key, plane; int upscale{}; qsizetype estKiB{}; };
    struct PortraitSpec {
        QString avatar, drawKey, drawName, maskName, auraName;
        QSize drawNeed;
        bool wholeBody{};
        qsizetype extraKiB{};  // the mask, aura and portrait a worker builds besides the drawing
    };
    struct PaintingSpec {
        QString key, drawKey, drawName, outlineKey, maskKey, maskPlane;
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
        QString key, name;
        QRect crop;
        classic_panel::Dimensions baseSize;
        QSize physSize;
        QSize needed;
    };

    QSet<QString> seenPortrait, seenBackdrop, seenPainting;
    QHash<QString, size_t> outlineIndex;
    QHash<QString, ImgSpec> imgSpecs;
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
    auto noteImage = [&](const QString& name, classic_panel::Dimensions baseSize, QSize needed = {}, int hintScale = 0) -> QString {
        if (name.isEmpty()) return {};
        const QByteArray blob = blobOf(name);
        QSize fullSize;
        bool jpeg = false;
        if (const auto info = planeInfo_.constFind(name); info != planeInfo_.cend()) {
            fullSize = info->size;
            jpeg = info->jpeg;
        } else if (!blob.isEmpty()) {
            fullSize = peekImageSize(reinterpret_cast<const uchar*>(blob.constData()), blob.size());
            jpeg = isJpegBytes(blob);
            if (!fullSize.isEmpty()) planeInfo_.insert(name, {fullSize, jpeg});
        } else {
            jpeg = name.endsWith(QStringLiteral(".jpg"), Qt::CaseInsensitive);
            const QResource res(QStringLiteral(":/classic/") + name);
            if (res.isValid() && res.compressionAlgorithm() == QResource::NoCompression) {
                fullSize = peekImageSize(res.data(), res.size());
                if (!fullSize.isEmpty()) planeInfo_.insert(name, {fullSize, jpeg});
            }
            if (fullSize.isEmpty() && baseSize.width > 0 && baseSize.height > 0) {
                int scale = hintScale > 0 ? hintScale : 4;
                if (hintScale <= 0 && res.isValid() && res.uncompressedSize() > qint64(baseSize.width) * baseSize.height * 3)
                    scale = 8;
                fullSize = QSize(baseSize.width * scale, baseSize.height * scale);
            }
        }
        const int denom = jpeg ? jpegDecodeDenom(fullSize, needed) : 1;
        const QString key = imageKeyFor(name, denom);
        const QSize reqNeed = jpeg ? needed : QSize{};
        if (auto it = imgSpecs.find(key); it != imgSpecs.end()) {
            if (!it->needed.isEmpty())
                it->needed = reqNeed.isEmpty() ? QSize{} : it->needed.expandedTo(reqNeed);
            return key;
        }
        const QImage* cached = images_.object(key);
        const qsizetype est = estimatePlaneKiB(name, cached ? QByteArray{} : blob,
                                               cached, baseSize, 1, false, hintScale, reqNeed);
        imgSpecs.insert(key, {key, name, reqNeed, est});
        return key;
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
        if (seenPortrait.contains(avatar)) continue;
        const ArtPack* pack = avatarPack(avatar);
        if (!pack) continue;
        seenPortrait.insert(avatar);
        const int idx = neutral(pack->faces, -1);
        if (idx < 0) {
            if (portraits_.contains({avatar, 1}) || pack->icon.isEmpty()) continue;
            const QString drawKey = noteImage(pack->icon, {40, 40}, {}, 4);
            const qsizetype drawKiB = imgSpecs.value(drawKey).estKiB;
            portraitSpecs.push_back({avatar, drawKey, pack->icon, {}, {}, {}, true, drawKiB + (drawKiB + 31) / 32});
        } else {
            const ArtPose& face = pack->faces[idx];
            const bool detail = !face.drawingHD.isEmpty();
            const QString drawName = detail ? face.drawingHD : face.drawing;
            if (drawName.isEmpty()) continue;
            const QSize drawNeed = portraitDrawNeed(face, batch.portraitSize);
            if (const auto info = planeInfo_.constFind(drawName); info != planeInfo_.cend()) {
                const int d = info->jpeg ? jpegDecodeDenom(info->size, drawNeed) : 1;
                if (portraits_.contains({avatar, d})) continue;
            }
            const int hint = detail ? inferMaskScale(face.maskHD, blobOf(face.maskHD), face.size) : 1;
            const QString drawKey = noteImage(drawName, face.size, drawNeed, hint);
            const QString mName = detail && !face.maskHD.isEmpty() ? face.maskHD : face.mask;
            const QString aName = detail && !face.auraHD.isEmpty() ? face.auraHD : face.aura;
            const auto planeMeta = [&](const QString& plane) -> std::pair<qsizetype, QSize> {
                if (plane.isEmpty()) return {0, {}};
                const QByteArray b = blobOf(plane);
                if (!b.isEmpty()) {
                    const auto* d = reinterpret_cast<const uchar*>(b.constData());
                    const BmpHeaderInfo bmp = peekBmpInfo(d, b.size());
                    if (bmp.valid)
                        return {bmp.bitCount == 1 ? mono1KiB(bmp.width, bmp.height)
                                                  : (bmp.bitCount == 32 ? rgb32KiB(bmp.width, bmp.height)
                                                                        : rgb32KiB(bmp.width, bmp.height) * 2),
                                QSize(bmp.width, bmp.height)};
                    const QSize sz = peekImageSize(d, b.size());
                    return {sz.isEmpty() ? qsizetype(b.size() / 1024) + 1 : rgb32KiB(sz), sz};
                }
                const QResource res(QStringLiteral(":/classic/") + plane);
                return {res.isValid() && res.uncompressedSize() > 0 ? qsizetype(res.uncompressedSize() / 1024) + 1 : 64, {}};
            };
            const auto [mKiB, mSz] = planeMeta(mName);
            const auto [aKiB, aSz] = planeMeta(aName);
            const qsizetype drawKiB = imgSpecs.value(drawKey).estKiB;
            qint64 drawW = qint64(face.size.width) * std::max(1, hint);
            if (const auto info = planeInfo_.constFind(drawName); info != planeInfo_.cend() && !info->size.isEmpty())
                drawW = info->jpeg ? jpegDecodedSize(info->size, jpegDecodeDenom(info->size, drawNeed)).width() : info->size.width();
            else if (const QImage* cached = images_.object(drawKey))
                drawW = cached->width();
            qsizetype sweepKiB = 0;
            if (!mName.isEmpty() && !aName.isEmpty() && (mSz.isEmpty() || aSz.isEmpty() || mSz != aSz))
                sweepKiB = qsizetype((drawW * qint64(sizeof(uint64_t) + sizeof(U128))) / 1024 + 1);
            // The Grayscale8 coverage image pads each row to 4 bytes.
            const qint64 covW = std::max<qint64>(1, drawW);
            const qint64 covH = qint64(drawKiB) * 1024 / (4 * covW) + 1;
            const qsizetype covKiB = qsizetype((((covW + 3) & ~qint64(3)) * covH) / 1024 + 1);
            const qsizetype extraKiB = (mName.isEmpty() && aName.isEmpty())
                ? drawKiB
                : covKiB + std::max(mKiB + aKiB + sweepKiB, drawKiB);
            portraitSpecs.push_back({avatar, drawKey, drawName, mName, aName, drawNeed, false, extraKiB});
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
        const QSize needed = backdropNeedSize(bg.physicalSize, crop, pose.size);
        if (const auto info = planeInfo_.constFind(pose.drawingHD); info != planeInfo_.cend() && !info->size.isEmpty()) {
            const int denom = info->jpeg ? jpegDecodeDenom(info->size, needed) : 1;
            const QSize detSz = info->jpeg ? jpegDecodedSize(info->size, denom) : info->size;
            if (sprites_.contains(backdropKeyFor(pose.drawingHD, detSz, crop, bg.physicalSize))) continue;
        }
        // Backdrops have no mask plane to infer 4x vs 8x from; use 8 as the conservative
        // fallback when a compressed .rcc resource's size is not yet in planeInfo_.
        const QString drawKey = noteImage(pose.drawingHD, pose.size, needed, 8);
        backdropSpecs.push_back({drawKey, pose.drawingHD, crop, pose.size, bg.physicalSize, needed});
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
            const QString drawKey = noteImage(pose.drawingHD, pose.size, sz, hint);
            const QString okey = edge.isEmpty() ? QString{} : outlineKeyFor(edge, upscale, sz);
            const QString mkey = edge.isEmpty() ? QString{} : softMaskKey(edge, upscale);
            if (!edge.isEmpty() && !sprites_.contains(okey) && !outlineIndex.contains(okey))
                noteMask(edge, upscale, pose.size);
            paintingSpecs.push_back({pkey, drawKey, pose.drawingHD, okey, mkey, edge, upscale, sz});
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
                            const QSet<QString>& batchImgKeys,
                            const QSet<QString>& batchMaskKeys) {
        struct WaveImg {
            QString key, name;
            QSize needed;
            QByteArray blob;
            QImage out;
            QSize fullSize;
            int actualDenom{1};
            bool isJpeg{};
        };
        struct WaveMask { QString key, plane; int upscale{}; QByteArray blob; QImage existing; QImage out; };
        std::vector<WaveImg> w1Imgs;
        std::vector<WaveMask> w1Masks;
        qsizetype newImgKiB = 0, newMaskKiB = 0;
        for (const QString& key : batchImgKeys) {
            if (images_.object(key)) continue;
            const auto it = imgSpecs.constFind(key);
            if (it == imgSpecs.cend()) continue;
            w1Imgs.push_back({it->key, it->name, it->needed, blobOf(it->name), {}, {}, 1, false});
            newImgKiB += it->estKiB;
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
        qsizetype extraImgKiB = 0;
        for (const Unit& u : batchUnits)
            if (u.kind == UnitKind::Portrait) extraImgKiB += portraitSpecs[u.index].extraKiB;
        // Promote cached inputs needed by this batch to MRU before trimming older LRU entries.
        for (const QString& key : batchImgKeys) (void)images_.object(key);
        trimCache(images_, newImgKiB + extraImgKiB);
        for (const QString& key : batchMaskKeys) (void)masks_.object(key);
        trimCache(masks_, newMaskKiB);

        const size_t nImg = w1Imgs.size(), nMask = w1Masks.size();
        runParallel(nImg + nMask, [&](size_t idx) {
            if (idx < nImg) {
                auto& j = w1Imgs[idx];
                j.out = decodeRgb32(j.name, j.blob, j.needed, &j.fullSize, &j.actualDenom, &j.isJpeg);
                j.blob.clear();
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
            if (!j.fullSize.isEmpty()) planeInfo_.insert(j.name, {j.fullSize, j.isJpeg});
            if (!j.out.isNull()) {
                QImage img = std::move(j.out);
                const QString actualKey = imageKeyFor(j.name, j.actualDenom);
                const qsizetype cost = qsizetype(img.sizeInBytes() / 1024) + 1;
                if (cost <= imgBudget && !images_.insert(actualKey, new QImage(img), cost))
                    uncachedImgs.insert(actualKey, std::move(img));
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

        auto findImage = [&](const QString& name, QSize needed, int* outDenom = nullptr) -> QImage {
            int denom = 1;
            if (!needed.isEmpty()) {
                if (const auto info = planeInfo_.constFind(name); info != planeInfo_.cend() && info->jpeg)
                    denom = jpegDecodeDenom(info->size, needed);
            }
            if (outDenom) *outDenom = denom;
            const QString key = imageKeyFor(name, denom);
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
            QSize drawNeed;
            QByteArray drawBlob, maskBlob, auraBlob;
            QImage drawing;
            bool wholeBody{};
            int denom{1};
            QSize fullSize;
            bool isJpeg{};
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
            QRectF srcRect;
            classic_panel::Dimensions baseSize;
            QSize physSize;
            QSize needed;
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
                int denom = 1;
                QImage d = findImage(s.drawName, s.drawNeed, &denom);
                w2Portraits.push_back({s.avatar, s.drawName, s.maskName, s.auraName, s.drawNeed,
                                       d.isNull() ? blobOf(s.drawName) : QByteArray{},
                                       blobOf(s.maskName), blobOf(s.auraName),
                                       std::move(d), s.wholeBody, denom, {}, false, {}});
            } else if (u.kind == UnitKind::Backdrop) {
                const auto& s = backdropSpecs[u.index];
                QImage d = findImage(s.name, s.needed);
                if (!d.isNull()) {
                    const QRectF srcRect = backdropSourceRect(d.size(), s.crop, s.baseSize);
                    if (srcRect.isEmpty()) continue;
                    const QString key = backdropKeyFor(s.name, d.size(), s.crop, s.physSize);
                    if (sprites_.contains(key)) continue;
                    w2Backdrops.push_back({key, s.name, {}, s.crop, srcRect, s.baseSize, s.physSize, s.needed, std::move(d), {}, true});
                    newSpriteKiB += rgb32KiB(s.physSize);
                } else {
                    w2Backdrops.push_back({{}, s.name, blobOf(s.name), s.crop, {}, s.baseSize, s.physSize, s.needed, {}, {}, false});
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
                    QImage src = findImage(ps.drawName, ps.size);
                    outJob.dependents.push_back({ps.key, ps.drawName,
                                                 src.isNull() ? blobOf(ps.drawName) : QByteArray{},
                                                 ps.size, std::move(src), {}});
                    newSpriteKiB += rgb32KiB(ps.size);
                }
                w2Outlines.push_back(std::move(outJob));
            } else {
                const auto& ps = paintingSpecs[u.index];
                if (sprites_.contains(ps.key)) continue;
                QImage src = findImage(ps.drawName, ps.size);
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
                if (j.drawing.isNull())
                    j.drawing = decodeRgb32(j.drawName, j.drawBlob, j.drawNeed, &j.fullSize, &j.denom, &j.isJpeg);
                if (!j.drawing.isNull()) {
                    if (j.wholeBody) {
                        j.result = buildPortraitImage(j.drawing, {}, {}, true);
                    } else {
                        QImage m = j.maskName.isEmpty() ? QImage{} : decodeRawData(j.maskName, rawResourceBytes(j.maskName, j.maskBlob));
                        QImage a = j.auraName.isEmpty() ? QImage{} : decodeRawData(j.auraName, rawResourceBytes(j.auraName, j.auraBlob));
                        j.result = buildPortraitImage(j.drawing, std::move(m), std::move(a), false,
                                                      !j.maskName.isEmpty(), !j.auraName.isEmpty());
                    }
                }
                j.drawing = {};
                j.drawBlob.clear();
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
                        if (pj.source.isNull()) pj.source = decodeRgb32(pj.drawName, pj.drawBlob, pj.size);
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
                if (pj.source.isNull()) pj.source = decodeRgb32(pj.drawName, pj.drawBlob, pj.size);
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
                    j.detail = decodeRgb32(j.name, j.blob, j.needed);
                    j.blob.clear();
                    if (!j.detail.isNull()) {
                        j.srcRect = backdropSourceRect(j.detail.size(), j.crop, j.baseSize);
                        if (!j.srcRect.isEmpty()) {
                            j.key = backdropKeyFor(j.name, j.detail.size(), j.crop, j.physSize);
                            j.resolved = true;
                        }
                    }
                }
                if (j.resolved && !j.detail.isNull())
                    j.out = buildBackdropTile(j.detail, j.srcRect, j.physSize);
                j.detail = {};
                j.blob.clear();
            }
        });

        for (auto& j : w2Portraits) {
            if (!j.fullSize.isEmpty()) planeInfo_.insert(j.drawName, {j.fullSize, j.isJpeg});
            if (j.result.definitive) portraits_[{j.avatar, j.denom}] = std::move(j.result.image);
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
        auto addImg = [&](const QString& key) {
            if (key.isEmpty() || (alreadyImgs && alreadyImgs->contains(key)) || imgs.contains(key)) return;
            imgs.append(key);
            if (auto it = imgSpecs.constFind(key); it != imgSpecs.cend()) imgKiB += it->estKiB;
            else imgKiB += 4096;
        };
        auto addMask = [&](const QString& key) {
            if (key.isEmpty() || (alreadyMasks && alreadyMasks->contains(key)) || masks.contains(key)) return;
            masks.append(key);
            if (auto it = maskSpecs.constFind(key); it != maskSpecs.cend()) maskKiB += it->estKiB;
        };
        if (u.kind == UnitKind::Portrait) {
            addImg(portraitSpecs[u.index].drawKey);
            imgKiB += portraitSpecs[u.index].extraKiB;
        } else if (u.kind == UnitKind::Backdrop) {
            const auto& s = backdropSpecs[u.index];
            addImg(s.key);
            spriteKiB += rgb32KiB(s.physSize);
        } else if (u.kind == UnitKind::Outline) {
            const auto& s = outlineSpecs[u.index];
            addMask(s.maskKey);
            spriteKiB += rgb32KiB(s.size);
            for (size_t pi : s.dependents) {
                const auto& ps = paintingSpecs[pi];
                addImg(ps.drawKey);
                spriteKiB += rgb32KiB(ps.size);
            }
        } else {
            const auto& ps = paintingSpecs[u.index];
            addImg(ps.drawKey);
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
    const qreal inset=bounds.width()/20;
    const QRectF box=bounds.adjusted(inset,inset,-inset,-inset);
    const QTransform xf=painter.deviceTransform();
    const QSize physBox(std::max(1,qRound(box.width()*std::hypot(xf.m11(),xf.m12()))),
                        std::max(1,qRound(box.height()*std::hypot(xf.m21(),xf.m22()))));
    if (const auto* face=portrait(avatar,*pack,physBox)) {
        // The remastered head, centred with its proportions and a thin margin.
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
        const QImage pixels = image(useDetail ? detail : base,
                                    useDetail && op == QPainter::RasterOp_SourceAndDestination ? physical : QSize{});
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
        const QTransform xform = painter.deviceTransform();
        const QRectF physF = xform.mapRect(QRectF(target));
        const QSize physSize = physF.size().toSize();
        const QSize drawPhys(std::max(1, qRound(target.width() * std::hypot(xform.m11(), xform.m12()))),
                             std::max(1, qRound(target.height() * std::hypot(xform.m21(), xform.m22()))));
        const QSize needed = backdropNeedSize(drawPhys, crop, pose.size);
        const bool exactPhys = !directRender_ &&
                               xform.type() <= QTransform::TxScale && xform.m11() > 0 && xform.m22() > 0 &&
                               physSize.width() > 0 && physSize.height() > 0 &&
                               physSize.width() <= 4096 && physSize.height() <= 4096 &&
                               qFuzzyCompare(physF.width(), qreal(physSize.width())) &&
                               qFuzzyCompare(physF.height(), qreal(physSize.height())) &&
                               qFuzzyCompare(physF.x(), std::round(physF.x())) &&
                               qFuzzyCompare(physF.y(), std::round(physF.y()));
        if (exactPhys) {
            if (const auto info = planeInfo_.constFind(pose.drawingHD); info != planeInfo_.cend() && !info->size.isEmpty()) {
                const int denom = info->jpeg ? jpegDecodeDenom(info->size, needed) : 1;
                const QSize detSz = info->jpeg ? jpegDecodedSize(info->size, denom) : info->size;
                const QString key = backdropKeyFor(pose.drawingHD, detSz, crop, physSize);
                if (const QImage* cached = sprites_.object(key)) {
                    painter.save();
                    painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
                    painter.drawImage(target, *cached);
                    painter.restore();
                    return;
                }
            }
        }
        if (const QImage detail=image(pose.drawingHD, needed); !detail.isNull()) {
            const QRectF srcRect = backdropSourceRect(detail.size(), crop, pose.size);
            if (!srcRect.isEmpty()) {
                if (exactPhys) {
                    const QString key = backdropKeyFor(pose.drawingHD, detail.size(), crop, physSize);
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
                painter.drawImage(QRectF(target), detail, srcRect);
                painter.restore();
                return;
            }
        }
    }
    if (const QImage base=image(pose.drawing); !base.isNull()) painter.drawImage(target,base,crop);
}
