#pragma once
// Decodes a Comic Chat character (.avb) or backdrop (.bgb) at run time into
// what scripts/build_art_resources.py bundles for it: one catalog entry, in
// the catalog.json shape, and its planes as BMP files named by their SHA-256.
// The files come from users, so every count, size and offset is checked
// against the file before anything is allocated.
#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QString>
#include <optional>

namespace art_import {

// Larger files are refused without being read.
inline constexpr qint64 maxFileBytes = 256 * 1024 * 1024;

struct Decoded {
    // {"kind","flags","wireName","icon"?,"records":[...]} as in catalog.json.
    QJsonObject entry;
    // "<sha256>.bmp" -> BMP file bytes, for every plane the entry names.
    QHash<QString, QByteArray> blobs;
};

// wireName is the file's base name, the name announced on IRC.
std::optional<Decoded> decode(const QByteArray& file, const QString& wireName, QString* error = nullptr);

} // namespace art_import
