// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "../../armortls/ogc.h"
#include <QByteArray>
#include <QList>
#include <QSet>
#include <array>
#include <optional>

namespace onyx {
class Backup;
struct Peer {
    QByteArray account, id, record;
    bool operator==(const Peer &) const = default;
};
std::optional<Peer> directoryPeer(QByteArray account, QByteArray id, QByteArray publicRecord);
QByteArray fingerprint(const Peer &peer);
QByteArray canonicalBase64(QByteArrayView bytes);
class Device {
  public:
    explicit Device(QByteArray account);
    Device(QByteArray account, const std::array<quint8, 32> &root, const std::array<quint8, 32> &scope);
    ~Device();
    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;
    const Peer &identity() const { return self; }
    bool valid() const { return handle != nullptr; }

  private:
    friend class Room;
    Device(QByteArray account, const quint8 *root, const quint8 *scope);
    Peer self;
    cc_ogc_device *handle = nullptr;
};
struct Control {
    QByteArray room, kind, senderDevice, targetAccount, targetDevice, payload;
    QByteArray wire() const;
};
struct Rotation {
    QList<Control> controls;
};
// One verified network/account/physical connection per instance. The caller
// supplies the complete, independently pinned roster and authorized signer.
struct HistoryProof {
    QByteArray network, account, device, room, mapping, head, body, signature;
    Peer signer;
    quint32 epoch;
    bool operator==(const HistoryProof &) const = default;
};
class RecoveredEpoch;
bool matchesHistoryKey(const HistoryProof &, QByteArrayView key);
class Room {
  public:
    Room(const Device &, QByteArray network, QByteArray room, QByteArray casemapping);
    ~Room();
    Room(const Room &) = delete;
    Room &operator=(const Room &) = delete;
    bool configure(QList<Peer> verifiedRoster, const Peer &authorizedSigner);
    void revoke();
    // Call once following an authenticated fresh-create reply on this connection.
    bool authorizeGenesis();
    // Authenticated, independently compared public checkpoint. The room still
    // needs the corresponding signed commit and welcome for this local device.
    bool approveCheckpoint(quint32 epoch, const QByteArray &commitHashHex,
                           const QByteArray &operatorFingerprint);
    QByteArray acceptedHashHex() const { return headEpoch ? headHash.toHex() : QByteArray{}; }
    std::optional<Rotation> rotate(Backup &recovery);
    bool receive(const Control &, QByteArrayView authenticatedSender);
    QByteArray seal(QByteArrayView message) const;
    QByteArray open(QByteArrayView envelope);
    std::optional<HistoryProof> historyProof(quint32 pastEpoch) const;
    QByteArray openHistory(RecoveredEpoch &, QByteArrayView envelope) const;
    static quint32 envelopeEpoch(QByteArrayView envelope);
    const QByteArray &roomName() const { return room; }
    bool ready() const { return epochKey.size() == 32; }
    quint32 epoch() const { return headEpoch; }

  private:
    QByteArray digest(const QByteArray &parentHash) const;
    void quarantine();
    QByteArray sign(const Control &, quint32 epoch, QByteArrayView body) const;
    QByteArray verify(const Control &, quint32 epoch, const Peer &signer) const;
    void install(quint32 epoch, const QByteArray &body, QByteArray key);
    const Device &local;
    QByteArray network, room, scheme;
    QList<Peer> roster;
    Peer authority;
    quint32 headEpoch = 0;
    bool genesisAuthorized = false, forked = false;
    quint32 checkpointEpoch = 0;
    QByteArray checkpointHash;
    QByteArray headHash = QByteArray(32, 0);
    struct Receipt {
        quint32 epoch;
        Peer signer;
        QByteArray parent, hash, body, signature;
    };
    QList<Receipt> receipts;
    QByteArray epochKey, pending, authored, pendingSignature;
    std::optional<Control> earlyWelcome;
    QSet<QByteArray> received;
};
} // namespace onyx
