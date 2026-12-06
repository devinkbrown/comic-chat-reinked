// SPDX-License-Identifier: AGPL-3.0-or-later
#include "onyx_backup.h"
#include "../../armortls/ogc.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QtEndian>
#include <algorithm>
namespace onyx {
namespace {
void scrub(quint8 *p, qsizetype n) {
    volatile quint8 *target = p;
    for (qsizetype i = 0; i < n; ++i)
        target[i] = 0;
}
QByteArray jsonString(const QByteArray &value) {
    const auto array = QJsonDocument(QJsonArray{QString::fromUtf8(value)}).toJson(QJsonDocument::Compact);
    return array.mid(1, array.size() - 2);
}
template <class T> QByteArray big(T value) {
    const auto n = qToBigEndian(value);
    return QByteArray(reinterpret_cast<const char *>(&n), sizeof(n));
}
QByteArray backupMetadata(const QByteArray &network, const QByteArray &account, const QByteArray &device,
                          const QByteArray &room, quint32 epoch, const QByteArray &head,
                          const QByteArray &membership) {
    return QByteArray("{\"domain\":\"onyx-group-key-backup-v1\",\"kind\":\"room-epoch-key\",\"networkId\":") +
           jsonString(network) + ",\"accountId\":" + jsonString(account) +
           ",\"deviceId\":" + jsonString(device) + ",\"room\":" + jsonString(room) +
           ",\"epoch\":" + QByteArray::number(epoch) + ",\"commitHash\":\"" + head.toHex() +
           "\",\"membershipDigest\":\"" + membership.toHex() + "\"}";
}
} // namespace
std::shared_ptr<Backup> Backup::prepare(QByteArray password, QString directory) {
    auto b = std::shared_ptr<Backup>(new Backup);
    b->directory = std::move(directory);
    b->available = !password.isEmpty() && !b->directory.isEmpty() && cc_ogc_random(b->salt.data(), 16) &&
                   cc_ogc_backup_key(reinterpret_cast<const quint8 *>(password.constData()), password.size(),
                                     b->salt.data(), b->key.data());
    scrub(reinterpret_cast<quint8 *>(password.data()), password.size());
    password.clear();
    return b->available ? b : nullptr;
}
Backup::~Backup() { scrub(key.data(), key.size()); }
bool Backup::store(const QByteArray &network, const QByteArray &account, const QByteArray &device,
                   const QByteArray &room, quint32 epoch, const QByteArray &head,
                   const QByteArray &membership, QByteArrayView rawKey) {
    if (!available || rawKey.size() != 32 || epoch == 0 || head.size() != 32 || membership.size() != 32)
        return false;
    available = false;
    const auto metadata = backupMetadata(network, account, device, room, epoch, head, membership);
    std::array<quint8, 12> nonce;
    std::array<quint8, 32> cipher;
    std::array<quint8, 16> tag;
    const auto ok = cc_ogc_seal(key.data(), reinterpret_cast<const quint8 *>(metadata.constData()),
                                metadata.size(), reinterpret_cast<const quint8 *>(rawKey.data()), 32,
                                nonce.data(), cipher.data(), tag.data());
    scrub(key.data(), key.size());
    if (!ok)
        return false;
    QByteArray data = "ONYXGBK1" + big(quint32(600000)) + big(quint16(16));
    data.append(reinterpret_cast<const char *>(salt.data()), 16)
        .append(char(12))
        .append(reinterpret_cast<const char *>(nonce.data()), 12);
    data += big(quint32(metadata.size())) + metadata;
    data.append(reinterpret_cast<const char *>(cipher.data()), 32)
        .append(reinterpret_cast<const char *>(tag.data()), 16);
    QDir dir(directory);
    if (!dir.mkpath("."))
        return false;
    const auto destination = dir.filePath(QString::fromLatin1(head.toHex()) + ".ogbk");
    if (QFile::exists(destination))
        return false;
    QSaveFile out(destination);
    if (!out.open(QIODevice::WriteOnly) ||
        !out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) ||
        out.write(data) != data.size() || !out.commit())
        return false;
    file = destination;
    return true;
}
namespace {
struct Secret {
    QByteArray bytes;
    ~Secret() { scrub(reinterpret_cast<quint8 *>(bytes.data()), bytes.size()); }
};
bool portableKey(Secret &clear, const HistoryProof &p, std::array<quint8, 32> &key) {
    // Mask the secret before handing JSON to Qt. QString and QJsonDocument do
    // not support secure erasure of their internal allocations.
    const QByteArray prefix = "\"epochKeyB64url\":\"";
    const auto start = clear.bytes.indexOf(prefix);
    if (start < 0 || clear.bytes.indexOf(prefix, start + 1) >= 0)
        return false;
    const auto at = start + prefix.size();
    if (at + 43 >= clear.bytes.size() || clear.bytes[at + 43] != '"')
        return false;
    Secret encoded{clear.bytes.mid(at, 43)};
    Secret decoded{QByteArray::fromBase64(encoded.bytes, QByteArray::Base64UrlEncoding |
                                                             QByteArray::AbortOnBase64DecodingErrors)};
    Secret canonical{canonicalBase64(decoded.bytes)};
    if (decoded.bytes.size() != 32 || canonical.bytes != encoded.bytes)
        return false;
    std::fill_n(clear.bytes.data() + at, 43, 'x');
    const auto object = QJsonDocument::fromJson(clear.bytes).object();
    const auto r = object.value("receipt").toObject();
    const auto revision = r.value("acceptedMembershipRevision").toString();
    const auto trust = r.value("acceptanceTrust").toString().toUtf8();
    const auto origin = r.value("provenance").toString().toUtf8();
    if (revision.isEmpty() || revision.size() > 512 || revision.toUcs4().size() > 256 ||
        std::any_of(revision.cbegin(), revision.cend(),
                    [](QChar ch) { return ch.unicode() < 32 || ch.unicode() == 127; }) ||
        (trust != "pinned" && trust != "first-use") ||
        (origin != "source-observed-acceptance" && origin != "user-approved-history-checkpoint"))
        return false;
    const auto exporter = object.value("exportingDeviceId").toString().toUtf8();
    if (exporter.isEmpty() || exporter.size() > 32 ||
        !std::all_of(exporter.begin(), exporter.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                   c == '_' || c == '.';
        }))
        return false;
    // Expected values come from the already accepted signed commit. The
    // operator signature, signing key and fingerprint must all match exactly.
    const auto expected =
        QByteArray("{\"version\":2,\"kind\":\"room-epoch-history\",\"networkId\":") + jsonString(p.network) +
        ",\"accountId\":" + jsonString(p.account) + ",\"exportingDeviceId\":" + jsonString(exporter) +
        ",\"room\":" + jsonString(p.room) + ",\"epoch\":" + QByteArray::number(p.epoch) +
        ",\"commitHashHex\":\"" + p.head.toHex() + "\",\"membershipDigestHex\":\"" +
        p.body.mid(87, 32).toHex() + "\",\"epochKeyB64url\":\"" + QByteArray(43, 'x') +
        "\",\"receipt\":{\"signedCommitPayload\":" + jsonString(p.signature) +
        ",\"fromAccount\":" + jsonString(p.signer.account) + ",\"fromDevice\":" + jsonString(p.signer.id) +
        ",\"signerPublicKeyB64url\":" + jsonString(canonicalBase64(p.signer.record.mid(5, 32))) +
        ",\"signerFingerprintHex\":" + jsonString(fingerprint(p.signer)) +
        ",\"acceptanceTrust\":" + jsonString(trust) +
        ",\"acceptedMembershipRevision\":" + jsonString(revision.toUtf8()) +
        ",\"acceptedMappingScheme\":" + jsonString(p.mapping) + ",\"provenance\":" + jsonString(origin) +
        "}}";
    if (expected != clear.bytes)
        return false;
    std::copy_n(reinterpret_cast<const quint8 *>(decoded.bytes.constData()), 32, key.begin());
    return true;
}
} // namespace
RecoveredEpoch::~RecoveredEpoch() { scrub(key.data(), key.size()); }
std::shared_ptr<RecoveredEpoch> RecoveredEpoch::read(QString path, QByteArray input,
                                                     const HistoryProof &proof) {
    Secret password{std::move(input)};
    if (password.bytes.size() < 12 || password.bytes.size() > 1024 || proof.body.size() != 151 ||
        proof.head.size() != 32 || proof.epoch == 0)
        return {};
    if (!QFileInfo(path).isFile())
        return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.isSequential() || file.size() < 64 ||
        file.size() > 128 * 1024)
        return {};
    const auto data = file.read(128 * 1024 + 1);
    if (!file.atEnd() || data.size() != file.size() || data.size() < 64 || data.size() > 128 * 1024)
        return {};
    const bool portable = data.startsWith("ONYXGBK2");
    if (!portable && !data.startsWith("ONYXGBK1"))
        return {};
    const auto *raw = reinterpret_cast<const quint8 *>(data.constData());
    const auto iterations = qFromBigEndian<quint32>(raw + 8);
    const auto saltSize = qFromBigEndian<quint16>(raw + 12);
    if (iterations < 600000 || iterations > 2000000 || saltSize < 16 || saltSize > 64 ||
        (portable && saltSize != 16))
        return {};
    const auto ivAt = 15 + saltSize, header = ivAt + 16;
    if (header > data.size() || raw[ivAt - 1] != 12)
        return {};
    const auto field = qFromBigEndian<quint32>(raw + ivAt + 12);
    QByteArray aad;
    qsizetype cipherAt = header, cipherSize = 0;
    if (portable) {
        if (field <= 16 || field > 65552 || header + qsizetype(field) != data.size())
            return {};
        aad = QByteArray("onyx-group-portable-backup-v2") + char(0) + data.first(header);
        cipherSize = field - 16;
    } else {
        if (field < 2 || field > 2048 || header + qsizetype(field) + 48 != data.size())
            return {};
        aad = data.mid(header, field);
        cipherAt += field;
        cipherSize = 32;
        if (aad != backupMetadata(proof.network, proof.account, proof.device, proof.room, proof.epoch,
                                  proof.head, proof.body.mid(87, 32)))
            return {};
    }
    Secret derived{QByteArray(32, 0)}, clear{QByteArray(cipherSize, 0)};
    auto *k = reinterpret_cast<quint8 *>(derived.bytes.data());
    if (!cc_ogc_backup_derive(reinterpret_cast<const quint8 *>(password.bytes.constData()),
                              password.bytes.size(), raw + 14, saltSize, iterations, k) ||
        !cc_ogc_backup_open(k, reinterpret_cast<const quint8 *>(aad.constData()), aad.size(), raw + cipherAt,
                            cipherSize, raw + ivAt, raw + cipherAt + cipherSize,
                            reinterpret_cast<quint8 *>(clear.bytes.data())))
        return {};
    auto result = std::shared_ptr<RecoveredEpoch>(new RecoveredEpoch(proof));
    if (portable) {
        if (!portableKey(clear, proof, result->key))
            return {};
    } else
        std::copy_n(reinterpret_cast<const quint8 *>(clear.bytes.constData()), 32, result->key.begin());
    const QByteArrayView recovered(reinterpret_cast<const char *>(result->key.data()), 32);
    return matchesHistoryKey(proof, recovered) ? result : nullptr;
}
} // namespace onyx
