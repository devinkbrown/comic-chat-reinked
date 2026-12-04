// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "onyx_group.h"
#include <QByteArray>
#include <QString>
#include <array>
#include <memory>
namespace onyx {
class Room;
// Recovering a past key cannot install or advance any live group state.
class RecoveredEpoch {
  public:
    static std::shared_ptr<RecoveredEpoch> read(QString file, QByteArray password, const HistoryProof &);
    ~RecoveredEpoch();
    RecoveredEpoch(const RecoveredEpoch &) = delete;
    RecoveredEpoch &operator=(const RecoveredEpoch &) = delete;
    const HistoryProof &receipt() const { return proof; }

  private:
    friend class Room;
    explicit RecoveredEpoch(HistoryProof p) : proof(std::move(p)) {}
    HistoryProof proof;
    QSet<QByteArray> opened;
    std::array<quint8, 32> key{};
};
// ONYXGBK1, the first-party private backup container. A prepared key is
// single-use. Derivation may take significant time and belongs on a worker.
class Backup {
  public:
    static std::shared_ptr<Backup> prepare(QByteArray password, QString directory);
    ~Backup();
    Backup(const Backup &) = delete;
    Backup &operator=(const Backup &) = delete;
    QString storedFile() const { return file; }

  private:
    friend class Room;
    Backup() = default;
    bool store(const QByteArray &network, const QByteArray &account, const QByteArray &device,
               const QByteArray &room, quint32 epoch, const QByteArray &head, const QByteArray &membership,
               QByteArrayView rawKey);
    std::array<quint8, 16> salt{};
    std::array<quint8, 32> key{};
    QString directory, file;
    bool available = false;
};
} // namespace onyx
