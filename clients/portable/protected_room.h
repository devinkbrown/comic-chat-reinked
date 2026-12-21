// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "onyx_backup.h"
#include "onyx_directory.h"
#include "onyx_members.h"
#include "onyx_vault.h"
#include <QDialog>
#include <QTimer>
#include <functional>
class QLabel;
class QLineEdit;
class QComboBox;
class QSpinBox;
class ProtectedRoom : public QDialog {
  public:
    struct Host {
        std::function<bool()> canUse, capable, required, directoryBusy;
        std::function<QByteArray()> channel;
        std::function<bool(const onyx::Peer &)> trusted;
        std::function<bool()> requestCaps;
        std::function<bool(const QByteArray &)> sendCommand, sendProtected;
        std::function<void()> cancelProtectedQueue, holdPolicy, readPolicy;
        std::function<void(const QByteArray &)> submitVerified;
        std::function<void()> clearTransient;
        std::function<void(const ircv3::Message &, QByteArray &, bool)> showDeferred;
        std::function<bool()> refreshHistory;
        std::function<void()> clearHistorical;
        std::function<void(const ircv3::Message &, QByteArray &)> showHistorical;
    };
    ProtectedRoom(QWidget *, Host, QString backupDirectory);
    void bind(onyx::VaultScope, QByteArray nick);
    void reset();
    void observe(const ircv3::Message &);
    void select(QByteArray target);
    void policyChanged();
    void reviewedDirectory(const QByteArray &account, const QList<onyx::Peer> &enrolled, bool complete);
    bool listing() const;
#if defined(COMIC_CHAT_NATIVE_PAIR_BINDING) || defined(COMIC_CHAT_NATIVE_PAIR_VIEW)
    quint32 pairMemberEpoch(const QByteArray& nick,const QByteArray& account) const;
#endif
    QByteArray canonicalTarget(QByteArray name) const { return members.canonical(std::move(name)); }
    bool matches(QByteArray name) const { return !selected.isEmpty() && members.canonical(name) == selected; }
    bool submit(QByteArrayView encoded);
    QByteArray sealValidated(QByteArrayView encoded);
    using QDialog::open;
    QByteArray open(const ircv3::Message &);
    void remember(const ircv3::Message &, bool matchedHistory = false, bool opened = false);
    void openStored();
    void discardMessage(const std::string& id);

  private:
    enum class Purpose { idle, review, controls, send, rotate, checkpoint, inspectBackup, openBackup };
    struct Routed {
        onyx::Control c;
        QByteArray nick, account;
    };
    void activate();
    void createRoom();
    void begin(Purpose);
    void nextDirectory();
    void complete();
    void applyControls();
    bool sendRotation(std::shared_ptr<onyx::Backup>, quint64 expectedRevision);
    void hold(QString message, bool forgetControls = true);
    void status(QString);
    void resetRoom();
    void inspectRecovery();
    void openRecovery();
    void cancelRecovery();
    void hideEvent(QHideEvent *) override;
    Host host;
    const QString backupDirectory;
    onyx::VaultScope scope{};
    onyx::RoomMembership members;
    onyx::DirectoryReview directory;
    std::shared_ptr<onyx::DeviceLease> lease;
    std::unique_ptr<onyx::Room> group;
    QList<onyx::Peer> snapshot, configured;
    onyx::Peer author;
    QList<QByteArray> accounts;
    QList<Routed> controls;
    struct Stored {
        ircv3::Message message;
        quint32 epoch;
        QByteArray head;
        qsizetype bytes;
        bool history, opened;
    };
    QList<Stored> archive;
    qsizetype archiveSize = 0;
    bool processingArchive = false;
    QByteArray localNick, selected, groupNetwork, creationTarget, creationOid, policyPing, ping,
        pendingDigest;
    qsizetype accountIndex = 0;
    quint64 life = 0, revision = 0;
    bool opening = false, ircx = false, expectCreate = false, busyBackup = false, sendOnce = false,
         requestingDirectory = false, wireAmbiguous = false;
    bool requirePolicy = false;
    std::shared_ptr<onyx::Backup> prepared;
    Purpose purpose = Purpose::idle;
    QTimer deadline, recoveryTimeout;
    quint64 recoveryRequest = 0;
    bool readingBackup = false;
    std::shared_ptr<onyx::RecoveredEpoch> recovery;
    QLineEdit *backupPath, *recoveryPassword;
    QLineEdit *network, *newRoom, *password, *approvalHash, *approvalFingerprint;
    QLineEdit *approvalEpoch;
    QComboBox *signers;
    QLabel *info;
};
