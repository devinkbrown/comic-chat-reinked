// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QMessageAuthenticationCode>
#include <QtEndian>
#include <array>
#include <algorithm>
#include <optional>
#include <cstring>

// Cadence frame authentication and codecs for Onyx native UDP.
namespace onyx_media {
constexpr qsizetype headerSize = 23, tagSize = 16, maxVideoSize = 14400;
constexpr qsizetype audioSamples = 960, audioBytes = 480;
constexpr int width = 80, height = 60;
enum class Kind : quint8 { voice = 1, video = 2 };
extern "C" {
void cc_vox_encode(const qint16 *, char *);
void cc_vox_decode(const char *, qint16 *);
size_t cc_vis_encode(const char *, char *);
bool cc_vis_decode(const char *, size_t, char *);
}

inline void wipe(QByteArray &data) {
    volatile char *bytes = data.data();
    for (qsizetype i = 0; i < data.size(); ++i)
        bytes[i] = 0;
    data.clear();
}
inline QByteArray auth(QByteArrayView bytes, const QByteArray &key) {
    return QMessageAuthenticationCode::hash(bytes.toByteArray(), key, QCryptographicHash::Sha256);
}
inline QByteArray frameKey(const QByteArray &master, quint32 stream, bool outbound) {
    if (master.size() != 32 || !stream)
        return {};
    QByteArray label = outbound ? "onyx native endpoint capability v1 c2s frame"
                                : "onyx native endpoint capability v1 s2c frame";
    label.append('\0');
    quint32 id = qToBigEndian(stream);
    label.append(reinterpret_cast<const char *>(&id), sizeof(id));
    return auth(label, master);
}
struct Frame {
    quint32 stream, sequence;
    Kind kind;
    QByteArray payload;
};
inline bool validSize(Kind kind, qsizetype n) {
    return (kind == Kind::voice && n == audioBytes) ||
           (kind == Kind::video && n > 0 && n <= maxVideoSize && n % 3 == 0);
}
inline QByteArray pack(quint32 stream, quint32 sequence, quint64 timestamp, Kind kind,
                       const QByteArray &payload, const QByteArray &key) {
    if (!stream || key.size() != 32 || !validSize(kind, payload.size()))
        return {};
    QByteArray frame(headerSize, Qt::Uninitialized);
    qToLittleEndian<quint32>(quint32(payload.size()), frame.data());
    frame[4] = 64;
    qToLittleEndian(stream, frame.data() + 5);
    qToLittleEndian(sequence, frame.data() + 9);
    qToLittleEndian(timestamp, frame.data() + 13);
    frame[21] = 1;
    frame[22] = char(kind);
    frame += payload;
    return frame + auth(frame, key).left(tagSize);
}
inline std::optional<Frame> unpack(const QByteArray &packet, const QByteArray &key) {
    const auto size = packet.size() - headerSize - tagSize;
    if (size <= 0 || size > maxVideoSize || key.size() != 32 || packet[4] != 64 || packet[21] != 1 ||
        qFromLittleEndian<quint32>(packet.constData()) != size)
        return {};
    const auto kind = Kind(quint8(packet[22]));
    const auto stream = qFromLittleEndian<quint32>(packet.constData() + 5);
    if (!stream || !validSize(kind, size))
        return {};
    const auto signedBytes = packet.size() - tagSize;
    const auto expected = auth(QByteArrayView(packet).first(signedBytes), key);
    unsigned diff = 0;
    for (qsizetype i = 0; i < tagSize; ++i)
        diff |= quint8(expected[i]) ^ quint8(packet[signedBytes + i]);
    if (diff)
        return {};
    return Frame{stream, qFromLittleEndian<quint32>(packet.constData() + 9), kind,
                 packet.mid(headerSize, size)};
}
// Playout is immediate. Drop old, duplicate, and excess streams in this call.
class PlayoutOrder {
    QHash<quint32, quint32> last;

public:
    bool accept(quint32 stream, quint32 seq) {
        auto it = last.find(stream);
        if (it == last.end()) {
            if (last.size() >= 128)
                return false;
            last.insert(stream, seq);
        } else {
            quint32 distance = seq - it.value();
            if (!distance || distance >= 0x80000000u)
                return false;
            it.value() = seq;
        }
        return true;
    }
};
inline QByteArray encodeVoice(QByteArrayView pcm) {
    if (pcm.size() != audioSamples * qsizetype(sizeof(qint16)))
        return {};
    std::array<qint16, audioSamples> samples;
    std::memcpy(samples.data(), pcm.data(), pcm.size());
    QByteArray bytes(audioBytes, Qt::Uninitialized);
    cc_vox_encode(samples.data(), bytes.data());
    return bytes;
}
inline QByteArray decodeVoice(const QByteArray &payload) {
    if (payload.size() != audioBytes)
        return {};
    std::array<qint16, audioSamples> samples;
    cc_vox_decode(payload.constData(), samples.data());
    return {reinterpret_cast<const char *>(samples.data()), qsizetype(sizeof(samples))};
}
inline QByteArray encodeVideo(const QImage &image) {
    if (image.isNull())
        return {};
    const auto rgb = image.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                         .convertToFormat(QImage::Format_RGB32);
    if (rgb.isNull())
        return {};
    std::array<char, width * height> plane;
    for (int y = 0; y < height; ++y) {
        auto *row = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        for (int x = 0; x < width; ++x)
            plane[y * width + x] =
                char((qRed(row[x]) & 224) | ((qGreen(row[x]) & 224) >> 3) | (qBlue(row[x]) >> 6));
    }
    QByteArray coded(maxVideoSize, Qt::Uninitialized);
    coded.resize(qsizetype(cc_vis_encode(plane.data(), coded.data())));
    return coded;
}
inline QImage decodeVideo(const QByteArray &coded) {
    if (!validSize(Kind::video, coded.size()))
        return {};
    std::array<char, width * height> plane;
    if (!cc_vis_decode(coded.constData(), size_t(coded.size()), plane.data()))
        return {};
    QImage image(width, height, QImage::Format_RGB32);
    for (int y = 0; y < height; ++y) {
        auto *row = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < width; ++x) {
            const auto p = quint8(plane[y * width + x]);
            row[x] = qRgb((p >> 5) * 255 / 7, ((p >> 2) & 7) * 255 / 7, (p & 3) * 85);
        }
    }
    return image;
}
} // namespace onyx_media
