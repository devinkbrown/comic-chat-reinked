// The run-time .avb/.bgb decoder must give exactly what
// scripts/build_art_resources.py bundles, and installed art must appear,
// survive a restart and never crash on a damaged file.
#include "../art_import.h"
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
        if (QFile::exists(painting) ? !closeTo(it.value(), painting) : readAll(":/classic/" + it.key()) != it.value())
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
