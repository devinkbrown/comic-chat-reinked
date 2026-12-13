// The run-time .avb/.bgb decoder must give exactly what
// scripts/build_art_resources.py bundles, and installed art must appear,
// survive a restart and never crash on a damaged file.
#include "../art_import.h"
#include "../jxl_jpeg.h"
#include "../classic_art.h"
#include <QApplication>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <cstdio>

namespace {
QString source(const QString& relative) { return QStringLiteral(COMIC_CHAT_SOURCE) + u'/' + relative; }
QByteArray readAll(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
bool write(const QString& path, const QByteArray& data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}
QString json(const QJsonValue& value) {
    return QString::fromUtf8(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact));
}
int failures = 0;
void failed(const QString& what) {
    std::fprintf(stderr, "FAIL: %s\n", qUtf8Printable(what));
    ++failures;
}

// The bundle keeps 4x paintings as JPEG under the hash of their bitmap;
// name them as the bitmaps they were made from, as the importer does.
QJsonObject asBitmaps(QJsonObject entry) {
    QJsonArray records;
    for (const auto value : entry.value("records").toArray()) {
        QJsonObject record = value.toObject();
        if (const QString name = record.value("drawingHD").toString(); name.endsWith(".jpg"))
            record["drawingHD"] = name.chopped(4) + ".bmp";
        records.append(record);
    }
    entry["records"] = records;
    return entry;
}
// A JPEG painting matches its bitmap: same size, colour within a few levels.
bool closeTo(const QByteArray& bitmap, const QString& jpeg) {
    const QImage a = QImage::fromData(bitmap).convertToFormat(QImage::Format_RGB32);
    const QImage b = QImage(jpeg).convertToFormat(QImage::Format_RGB32);
    if (a.isNull() || a.size() != b.size()) return false;
    long long total = 0;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x) {
            const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
            total += std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) + std::abs(qBlue(p) - qBlue(q));
        }
    return total <= 3LL * 3 * a.width() * a.height();
}

// One file against its catalog.json entry and the planes in the bundle.
void compare(const QJsonObject& catalog, const QString& file, const QString& key, const QDateTime& bundled) {
    const QFileInfo info(source(file));
    const QByteArray data = readAll(info.filePath());
    if (data.isEmpty()) return failed(file + " is missing");
    QString error;
    const auto decoded = art_import::decode(data, info.completeBaseName(), &error);
    if (!decoded) return failed(file + ": " + error);
    if (info.lastModified() > bundled) {
        // The art is being regenerated; the bundle is from an older copy.
        std::printf("note: %s is newer than the bundle; decoded (%lld records) but not compared\n", qUtf8Printable(file),
                    qlonglong(decoded->entry.value("records").toArray().size()));
        return;
    }
    const QJsonObject expected = asBitmaps(catalog.value(key).toObject());
    if (expected.isEmpty()) return failed(key + " is not in the bundled catalog");
    const auto mine = decoded->entry.value("records").toArray(), theirs = expected.value("records").toArray();
    if (mine.size() != theirs.size())
        return failed(QStringLiteral("%1: %2 records, bundle has %3").arg(file).arg(mine.size()).arg(theirs.size()));
    for (qsizetype i = 0; i < mine.size(); ++i)
        if (mine[i] != theirs[i])
            return failed(QStringLiteral("%1 record %2:\n  decoded %3\n  bundled %4").arg(file).arg(i).arg(json(mine[i]), json(theirs[i])));
    for (const char* field : {"kind", "flags", "wireName", "icon"})
        if (decoded->entry.value(field) != expected.value(field))
            return failed(QStringLiteral("%1 %2: decoded %3, bundled %4").arg(file, field, json(decoded->entry.value(field)),
                                                                         json(expected.value(field))));
    if (decoded->entry != expected) return failed(file + ": the entries differ");
    // Every plane named, by its own SHA-256, and byte for byte the bundle's.
    QSet<QString> named;
    if (expected.contains("icon")) named << expected.value("icon").toString();
    for (const auto record : theirs)
        for (const char* plane : {"drawing", "mask", "aura", "drawingHD", "maskHD", "auraHD"})
            if (record.toObject().contains(plane)) named << record.toObject().value(plane).toString();
    if (named.size() != decoded->blobs.size())
        return failed(QStringLiteral("%1: %2 planes decoded, %3 named").arg(file).arg(decoded->blobs.size()).arg(named.size()));
    for (auto it = decoded->blobs.cbegin(); it != decoded->blobs.cend(); ++it) {
        if (!named.contains(it.key())) return failed(file + ": unnamed plane " + it.key());
        const QString hash = QString::fromLatin1(QCryptographicHash::hash(it.value(), QCryptographicHash::Sha256).toHex()) + ".bmp";
        if (hash != it.key()) return failed(file + ": plane " + it.key() + " hashes to " + hash);
        const QString painting = ":/classic/" + it.key().chopped(4) + ".jpg";
        // An 8x painting (JPEG or JPEG XL) is the bundle's byte for byte; a 4x one
        // the bundle made JPEG from its bitmap only matches it closely.
        if (QFile::exists(painting) ? readAll(painting) != it.value() && !closeTo(it.value(), painting)
                                    : readAll(":/classic/" + it.key()) != it.value())
            return failed(file + ": plane " + it.key() + " differs from the bundle");
    }
    std::printf("ok: %s matches %s (%lld records, %lld planes)\n", qUtf8Printable(file), qUtf8Printable(key),
                qlonglong(mine.size()), qlonglong(decoded->blobs.size()));
}

bool inks(ClassicArt& art, const QString& avatar) {
    QImage image(64, 64, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    art.drawOriginalIcon(painter, avatar, QRectF(0, 0, 64, 64));
    painter.end();
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (image.pixel(x, y) != qRgb(255, 255, 255)) return true;
    return false;
}

quint32 readLE32(const QByteArray& b, qsizetype at) {
    const auto* p = reinterpret_cast<const uchar*>(b.constData()) + at;
    return quint32(p[0]) | (quint32(p[1]) << 8) | (quint32(p[2]) << 16) | (quint32(p[3]) << 24);
}
qint16 readLE16S(const QByteArray& b, qsizetype at) {
    const auto* p = reinterpret_cast<const uchar*>(b.constData()) + at;
    return qint16(quint16(p[0]) | (quint16(p[1]) << 8));
}
void writeLE32(QByteArray& b, qsizetype at, quint32 v) {
    for (int i = 0; i < 4; ++i) b[at + i] = char((v >> (8 * i)) & 0xff);
}
void appendLE32(QByteArray& b, quint32 v) {
    for (int i = 0; i < 4; ++i) b.append(char((v >> (8 * i)) & 0xff));
}

// Rewrites an AVB's CCHAT-Z3 detail paintings (using the bundled JPEGs) and its
// CCHAT-X3 ones (rebuilding the JPEG each recompresses) into CCHAT-J3 raw JPEG
// planes, so the imported character stores JPEG bytes under a .bmp plane name
// and must draw identically to the bundled character.
QByteArray convertZ3ToJ3(QByteArray copy, const ArtPack& bundled, int& replaced) {
    replaced = 0;
    qsizetype pos = 6;
    qint64 adj = 0;
    int faceIdx = 0, bodyIdx = 0;
    while (pos + 2 <= copy.size()) {
        const qint16 tag = readLE16S(copy, pos);
        pos += 2;
        qsizetype payloadEnd = -1;
        if (tag >= 256) {
            const qint16 size = readLE16S(copy, pos);
            pos += 2;
            payloadEnd = pos + size;
        }
        if (tag == 6) break;
        if (tag == 1 || tag == 260 || tag == 261 || tag == 259) {
            const qsizetype end = copy.indexOf('\0', pos);
            if (end < 0) break;
            pos = end + 1;
        } else if (tag == 2 || tag == 8 || tag == 262) {
            pos += (tag == 262 ? 1 : 2);
        } else if (tag == 3 || tag == 256) {
            pos += 4;
        } else if (tag == 263) {
            adj += qint32(readLE32(copy, pos));
        } else if (tag == 4 || tag == 5 || tag == 9 || tag == 10 || tag == 11 || tag == 12) {
            const qint16 count = readLE16S(copy, pos);
            pos += 2;
            const int baseTag = tag == 10 ? 4 : tag == 11 ? 5 : tag == 12 ? 9 : tag;
            const bool legacy = tag == baseTag;
            const qsizetype recSize = baseTag == 4 ? (legacy ? 43 : 33) : (legacy ? 35 : 25);
            const bool isFace = baseTag == 4;
            for (int i = 0; i < count; ++i) {
                const qsizetype recAt = pos + i * recSize;
                const qint32 rawOff = qint32(readLE32(copy, recAt));
                const int idx = isFace ? faceIdx++ : bodyIdx++;
                if (rawOff != 0) {
                    const qsizetype off = qsizetype(rawOff + adj);
                    if (off + 6 <= copy.size() && copy.mid(off, 2) == "BM") {
                        const quint32 legacySize = readLE32(copy, off + 2);
                        const qsizetype detailAt = off + legacySize;
                        const QByteArray marker = detailAt + 20 <= copy.size() ? copy.mid(detailAt, 8) : QByteArray{};
                        if (marker == "CCHAT-Z3" || marker == "CCHAT-X3") {
                            const auto& poses = isFace ? bundled.faces : bundled.bodies;
                            if (marker == "CCHAT-X3" || (idx < poses.size() && !poses[idx].drawingHD.isEmpty())) {
                                QByteArray jpeg;
                                if (marker == "CCHAT-X3") {
                                    const QByteArray jxl = copy.mid(detailAt + 20, readLE32(copy, detailAt + 16));
                                    std::vector<std::uint8_t> rebuilt;
                                    if (comic_art::jpegFromJxl(reinterpret_cast<const std::uint8_t*>(jxl.constData()),
                                                               std::size_t(jxl.size()), 64u << 20, rebuilt))
                                        jpeg = QByteArray(reinterpret_cast<const char*>(rebuilt.data()), qsizetype(rebuilt.size()));
                                } else {
                                    jpeg = readAll(":/classic/" + poses[idx].drawingHD);
                                }
                                if (jpeg.startsWith("\xff\xd8\xff")) {
                                    const qsizetype newOff = copy.size();
                                    copy.append(copy.mid(off, legacySize));
                                    copy.append("CCHAT-J3", 8);
                                    copy.append(copy.mid(detailAt + 8, 8)); // scale + uncompressed size
                                    appendLE32(copy, quint32(jpeg.size()));
                                    copy.append(jpeg);
                                    writeLE32(copy, recAt, quint32(qint32(newOff - adj)));
                                    ++replaced;
                                }
                            }
                        }
                    }
                }
            }
            pos += count * recSize;
        }
        if (payloadEnd >= 0) pos = payloadEnd;
    }
    return copy;
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QCoreApplication::setApplicationName("art_import_test");
    QStandardPaths::setTestModeEnabled(true);
    const QString folder = ClassicArt::customArtFolder();
    if (!folder.contains("art_import_test")) return 2;  // never touch a real art folder
    QDir(folder).removeRecursively();

    ClassicArt art;
    if (!art.ready()) { std::fprintf(stderr, "the art bundle did not load\n"); return 1; }
    const auto bundledAvatars = art.avatars.size(), bundledBackdrops = art.backdrops.size();
    const QJsonObject catalog = QJsonDocument::fromJson(readAll(":/classic/catalog.json")).object();
    const QDateTime bundled = QFileInfo(QCoreApplication::applicationDirPath() + "/comic-chat-art.rcc").lastModified();
    compare(catalog, "clients/windows/comicart/room.bgb", "room", bundled);
    compare(catalog, "clients/windows/comicart/anna.avb", "anna", bundled);
    compare(catalog, "clients/windows/comicart/jordan.avb", "jordan", bundled);
    compare(catalog, "clients/windows/comicart/tux.avb", "tux", bundled);
    compare(catalog, "clients/windows/artpack1/denise.avb", "artpack1/denise", bundled);
    compare(catalog, "clients/windows/artpack1/volcano.bgb", "volcano", bundled);

    // Installing: a copy of Anna under a new name.
    QTemporaryDir temp;
    if (!temp.isValid()) return 3;
    const QByteArray anna = readAll(source("clients/windows/comicart/anna.avb"));
    const QString custom = temp.filePath("CustomAnna.avb");
    if (!write(custom, anna)) return 4;
    QString error;
    const QString name = art.installArt(custom, &error);
    if (name != "customanna") failed("installArt gave '" + name + "': " + error);
    if (!art.avatars.contains("customanna") || !art.avatarPack("customanna")) failed("the installed character is not listed");
    if (!QFile::exists(folder + "/customanna.avb")) failed("the installed file is not in " + folder);
    if (art.avatars.size() != bundledAvatars + 1 || art.backdrops.size() != bundledBackdrops) failed("the lists grew wrongly");
    if (!inks(art, "customanna")) failed("the installed character's icon draws nothing");
    if (art.select("customanna", {}).body < 0) failed("the installed character has no pose");

    // Finding 1 / Test (a): imported characters with 8x JPEG paintings, stored
    // as CCHAT-J3 (raw JPEG) or as shipped in CCHAT-X3 (JPEG XL rebuilding the
    // JPEG), must decode to JPEG bytes under .bmp plane names and draw identically
    // to the bundled character (both synchronously and via prepare()).
    {
        const ArtPack* bundledAnna = art.avatarPack("anna");
        int replaced = 0;
        const QByteArray j3Bytes = bundledAnna ? convertZ3ToJ3(anna, *bundledAnna, replaced) : QByteArray{};
        if (!bundledAnna || replaced < 2) failed("could not construct CCHAT-J3 test copy of anna.avb");
        if (anna.count("CCHAT-X3") < 2) failed("anna.avb has no CCHAT-X3 paintings to import as shipped");
        if (j3Bytes.count("CCHAT-X3") != 0 && j3Bytes.count("CCHAT-J3") < 2) failed("the CCHAT-J3 copy kept JPEG XL planes");
        const std::pair<QString, QByteArray> variants[] = {{QStringLiteral("j3anna"), j3Bytes}, {QStringLiteral("x3anna"), anna}};
        for (const auto& [variant, variantBytes] : variants) {
            if (variantBytes.isEmpty()) continue;
            const QString label = variant == "j3anna" ? QStringLiteral("CCHAT-J3") : QStringLiteral("CCHAT-X3");
            QString decodeErr;
            const auto decoded = art_import::decode(variantBytes, variant, &decodeErr);
            if (!decoded) {
                failed("art_import::decode failed on " + label + " copy: " + decodeErr);
            } else {
                // As shipped, the painting stays JPEG XL until it is drawn.
                const auto painting = [&](const QByteArray& b) {
                    return variant == "j3anna" ? b.startsWith("\xff\xd8\xff")
                                               : comic_art::isJxl(reinterpret_cast<const std::uint8_t*>(b.constData()), std::size_t(b.size()));
                };
                bool foundJpegUnderBmp = false;
                for (auto it = decoded->blobs.cbegin(); it != decoded->blobs.cend(); ++it) {
                    if (it.key().endsWith(".bmp") && painting(it.value())) {
                        foundJpegUnderBmp = true;
                        break;
                    }
                }
                if (!foundJpegUnderBmp) failed(label + " copy did not store its painting under a .bmp plane name");
            }
            const QString path = temp.filePath(variant + ".avb");
            if (!write(path, variantBytes)) failed("could not write " + variant + ".avb");
            const QString installed = art.installArt(path, &error);
            if (installed != variant) {
                failed("installArt(" + variant + ".avb) failed: " + error);
                continue;
            }
            auto renderActor = [&](ClassicArt& a, const QString& who, const char* expr, bool usePrepare) {
                const ArtActor actor = a.select(who, classicExpressions(expr));
                QImage img(520, 440, QImage::Format_RGB32);
                img.setDevicePixelRatio(2.0);
                img.fill(QColor(91, 137, 183));
                if (usePrepare) {
                    ClassicArt::Prefetch pf;
                    pf.portraits << who;
                    pf.actors.push_back({actor, {0, 0, 260, 220}, 2.0});
                    a.prepare(pf);
                }
                QPainter p(&img);
                a.drawActor(p, actor, {0, 0, 260, 220});
                p.end();
                return img;
            };
            for (const bool usePrepare : {false, true}) {
                ClassicArt fresh;
                for (const char* expr : {"", ":-)", ":(", "!!!"}) {
                    const QImage bundledImg = renderActor(fresh, "anna", expr, usePrepare);
                    const QImage importedImg = renderActor(fresh, variant, expr, usePrepare);
                    if (bundledImg != importedImg)
                        failed(QStringLiteral("%1 imported character differs from bundled anna (expr='%2', prepare=%3)")
                                   .arg(label, expr).arg(usePrepare ? 1 : 0));
                }
                QImage bIcon(128, 128, QImage::Format_RGB32), jIcon(128, 128, QImage::Format_RGB32);
                bIcon.fill(Qt::black); jIcon.fill(Qt::black);
                { QPainter p(&bIcon); fresh.drawIcon(p, "anna", QRectF(0, 0, 128, 128)); }
                { QPainter p(&jIcon); fresh.drawIcon(p, variant, QRectF(0, 0, 128, 128)); }
                if (bIcon != jIcon)
                    failed(QStringLiteral("%1 imported portrait differs from bundled anna (prepare=%2)")
                               .arg(label).arg(usePrepare ? 1 : 0));
            }
        }
    }

    // A new ClassicArt (another window, the next launch) reads the folder.
    {
        ClassicArt next;
        if (!next.avatars.contains("customanna") || !inks(next, "customanna")) failed("the folder's art is not loaded at start");
        if (next.refreshCustomArt()) failed("refresh found changes where there were none");
    }
    // Installing it again replaces the copy; actors from the old one stay valid.
    const ArtActor before = art.select("customanna", {});
    if (art.installArt(custom, &error) != "customanna") failed("reinstalling failed: " + error);
    if (art.avatars.count("customanna") != 1) failed("reinstalling listed the character twice");
    if (!before.pack || before.pack->bodies.isEmpty()) failed("an actor lost its pack");
    // A backdrop installed into one ClassicArt shows up in another on refresh.
    {
        ClassicArt other;
        const QString scene = temp.filePath("myroom.bgb");
        write(scene, readAll(source("clients/windows/comicart/room.bgb")));
        if (art.installArt(scene, &error) != "myroom" || !art.backdrops.contains("myroom")) failed("backdrop install: " + error);
        if (!other.refreshCustomArt() || !other.backdrops.contains("myroom")) failed("refresh missed the new backdrop");
    }

    // Refusals: a bundled name, the wrong kind of file, damage and junk.
    auto refused = [&](const QString& file, const QByteArray& data, const char* why) {
        const QString path = temp.filePath(file);
        write(path, data);
        QString message;
        const auto lists = art.avatars.size() + art.backdrops.size();
        if (!art.installArt(path, &message).isEmpty()) failed(QStringLiteral("%1 (%2) was installed").arg(file, why));
        else if (message.isEmpty()) failed(QStringLiteral("%1 (%2) was refused without a reason").arg(file, why));
        if (art.avatars.size() + art.backdrops.size() != lists) failed(QStringLiteral("%1 changed the lists").arg(file));
        if (file.endsWith(".avb") && QFile::exists(folder + u'/' + QFileInfo(file).fileName().toLower()))
            failed(QStringLiteral("%1 was copied into the art folder").arg(file));
    };
    refused("anna.avb", anna, "bundled name");
    refused("notes.txt", anna, "not art");
    refused("half.avb", anna.left(anna.size() / 2), "truncated");
    refused("header.avb", anna.left(64), "header only");
    refused("empty.avb", {}, "empty");
    QByteArray junk(4096, '\0');
    for (auto& c : junk) c = char(QRandomGenerator::global()->bounded(256));
    refused("junk.avb", junk, "random bytes");
    junk[0] = char(0x81); junk[1] = 0; junk[2] = 2; junk[3] = 0;
    refused("magic.avb", junk, "random bytes after a real header");

    // The decoder on damaged copies: refused or decoded, never a crash.
    const QByteArray room = readAll(source("clients/windows/comicart/room.bgb"));
    auto* random = QRandomGenerator::global();
    int decoded = 0;
    for (int i = 0; i < 60; ++i) {
        QByteArray copy = room;
        const int flips = 1 + int(random->bounded(4));
        for (int f = 0; f < flips; ++f) {
            // Mostly in the tags and tables, sometimes anywhere.
            const qsizetype at = i % 3 ? random->bounded(qMin<qsizetype>(copy.size(), 512)) : random->bounded(copy.size());
            copy[at] = char(random->bounded(256));
        }
        if (art_import::decode(copy, "fuzz")) ++decoded;
    }
    for (const qsizetype cut : {qsizetype(6), qsizetype(7), qsizetype(40), qsizetype(200)})
        if (art_import::decode(room.left(cut), "cut")) failed(QStringLiteral("a %1-byte prefix decoded").arg(cut));
    // Cut inside the optional detail plane, the base drawing still reads.
    for (const qsizetype cut : {room.size() - 1, room.size() / 3, room.size() / 10}) art_import::decode(room.left(cut), "cut");
    std::printf("damaged copies: %d of 60 still decoded\n", decoded);

    QDir(folder).removeRecursively();
    if (failures) std::fprintf(stderr, "%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
