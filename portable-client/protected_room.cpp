// SPDX-License-Identifier: AGPL-3.0-or-later
#include "protected_room.h"
#include <QClipboard>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFileDialog>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPromise>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpressionValidator>
#include <QStandardPaths>
#include <QThreadPool>
#include <algorithm>
#include <utility>

namespace {
bool validTarget(const QByteArray &s) {
    return s.size() >= 2 && s.size() <= 128 && s.startsWith('#') &&
           std::none_of(s.begin(), s.end(),
                        [](unsigned char c) { return c <= 32 || c == 127 || c == ',' || c == ':'; });
}
bool validNetwork(const QByteArray &s) {
    return !s.isEmpty() && s.size() <= 128 &&
           std::none_of(s.begin(), s.end(), [](unsigned char c) { return c <= 32 || c == 127; });
}
template <class T, class Work, class Done> void worker(QObject *owner, Work work, Done done) {
    auto promise = std::make_shared<QPromise<T>>();
    auto *watch = new QFutureWatcher<T>(owner);
    QObject::connect(watch, &QFutureWatcher<T>::finished, owner, [watch, done = std::move(done)] {
        watch->deleteLater();
        done(watch->result());
    });
    promise->start();
    watch->setFuture(promise->future());
    QThreadPool::globalInstance()->start([promise, work = std::move(work)]() mutable {
        promise->addResult(work());
        promise->finish();
    });
}
void wipe(QByteArray &b) {
    volatile char *ptr = b.data();
    for (qsizetype i = 0; i < b.size(); ++i)
        ptr[i] = 0;
    b.clear();
}
} // namespace
ProtectedRoom::ProtectedRoom(QWidget *parent, Host callbacks, QString directory)
    : QDialog(parent), host(std::move(callbacks)), backupDirectory(std::move(directory)) {
    setWindowTitle(tr("Protected Onyx room"));
    setObjectName("protectedRoom");
    auto *form = new QFormLayout(this);
    auto field = [&](QString label, const char *name) {
        auto *line = new QLineEdit(this);
        line->setObjectName(name);
        form->addRow(label, line);
        return line;
    };
    auto button = [&](QString label, const char *name, auto handler) {
        auto *b = new QPushButton(label, this);
        b->setObjectName(name);
        form->addRow(b);
        connect(b, &QPushButton::clicked, this, handler);
    };
    network = field(tr("Group network ID"), "groupNetwork");
    button(tr("Use my enrolled device"), "groupActivate", [this] { activate(); });
    newRoom = field(tr("New required room"), "groupNewRoom");
    button(tr("Create required room"), "groupCreate", [this] { createRoom(); });
    button(tr("Review current room members and devices"), "groupReview", [this] { begin(Purpose::review); });
    button(tr("Refresh encrypted room history"), "groupHistory", [this] {
        if (!lease || !host.required() || !host.capable() || !host.refreshHistory())
            status(tr("History is unavailable or a request is already active."));
    });
    signers = new QComboBox(this);
    signers->setObjectName("groupAuthority");
    form->addRow(tr("Room operator device"), signers);
    connect(signers, &QComboBox::activated, this,
            [this] { hold(tr("Operator selection changed. Review the room.")); });
    password = field(tr("Backup passphrase (12 or more bytes)"), "groupBackupPass");
    password->setEchoMode(QLineEdit::Password);
    button(tr("Create or rotate room key"), "groupRotate", [this] { begin(Purpose::rotate); });
    approvalEpoch = new QLineEdit("1", this);
    approvalEpoch->setValidator(
        new QRegularExpressionValidator(QRegularExpression("[1-9][0-9]{0,9}"), approvalEpoch));
    approvalEpoch->setObjectName("groupEpoch");
    form->addRow(tr("Epoch supplied by operator"), approvalEpoch);
    approvalHash = field(tr("Commit hash supplied by operator"), "groupHash");
    approvalFingerprint = field(tr("Operator signing fingerprint"), "groupFingerprint");
    button(tr("Accept independently compared checkpoint"), "groupCheckpoint",
           [this] { begin(Purpose::checkpoint); });
    backupPath = field(tr("Past-epoch backup file"), "groupBackupFile");
    button(tr("Choose backup file"), "groupBrowseBackup", [this] {
        auto *chooser = new QFileDialog(this, tr("Choose an encrypted room backup"), backupDirectory);
        chooser->setFileMode(QFileDialog::ExistingFile);
        chooser->setAttribute(Qt::WA_DeleteOnClose);
        const auto rev = revision;
        connect(chooser, &QFileDialog::fileSelected, this, [this, rev](const QString &path) {
            if (rev == revision)
                backupPath->setText(path);
        });
        chooser->open();
    });
    recoveryPassword = field(tr("Backup passphrase for recovery"), "groupRecoveryPassword");
    recoveryPassword->setEchoMode(QLineEdit::Password);
    button(tr("Verify past-epoch backup"), "groupPreviewBackup", [this] { begin(Purpose::inspectBackup); });
    button(tr("Open verified past-epoch history"), "groupOpenBackup", [this] { begin(Purpose::openBackup); });
    recoveryTimeout.setSingleShot(true);
    recoveryTimeout.setInterval(300000);
    connect(&recoveryTimeout, &QTimer::timeout, this, [this] {
        cancelRecovery();
        status(tr("The backup preview expired."));
    });
    connect(backupPath, &QLineEdit::textChanged, this, [this] { cancelRecovery(); });
    connect(approvalEpoch, &QLineEdit::textChanged, this, [this] { cancelRecovery(); });
    button(tr("Release my device"), "groupRelease", [this] {
        ++life;
        opening = false;
        resetRoom();
        lease.reset();
        status(wireAmbiguous ? tr("Device released. Reconnect before using the device directory again.")
                             : tr("Device released for this connection."));
    });
    info = new QLabel(this);
    info->setObjectName("groupStatus");
    info->setWordWrap(true);
    info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(info);
    deadline.setSingleShot(true);
    deadline.setInterval(15000);
    connect(&deadline, &QTimer::timeout, this, [this] {
        wireAmbiguous = true;
        hold(tr("An unlabelled operation timed out. Reconnect before another protected operation."));
    });
    connect(network, &QLineEdit::textEdited, this, [this] {
        resetRoom();
        status(tr("Network ID changed. Review the room again."));
    });
}
void ProtectedRoom::status(QString s) { info->setText(std::move(s)); }
void ProtectedRoom::resetRoom() {
    cancelRecovery();
    backupPath->clear();
    recoveryPassword->clear();
    archive.clear();
    archiveSize = 0;
    if (requestingDirectory ||
        (purpose != Purpose::idle && members.state() == onyx::RoomMembership::State::reading))
        wireAmbiguous = true;

    host.clearTransient();
    ++revision;
    policyPing.clear();
    prepared.reset();
    group.reset();
    configured.clear();
    snapshot.clear();
    controls.clear();
    author = {};
    purpose = Purpose::idle;
    directory.reset();
    accounts.clear();
    pendingDigest.clear();
    ping.clear();
    sendOnce = false;
    busyBackup = false;
    requestingDirectory = false;
    deadline.stop();
    signers->clear();
    password->clear();
    approvalHash->clear();
    approvalFingerprint->clear();
    if (host.cancelProtectedQueue)
        host.cancelProtectedQueue();
}
void ProtectedRoom::reset() {
    ++life;
    resetRoom();
    lease.reset();
    members.reset();
    scope = {};
    localNick.clear();
    selected.clear();
    network->clear();
    creationTarget.clear();
    creationOid.clear();
    expectCreate = false;
    requirePolicy = false;
    ircx = false;
    opening = false;
    wireAmbiguous = false;
    hide();
}
void ProtectedRoom::bind(onyx::VaultScope s, QByteArray nick) {
    reset();
    scope = std::move(s);
    localNick = nick;
    members.bind(scope.server, nick, scope.account);
}
void ProtectedRoom::select(QByteArray target) {
    target = members.canonical(target);
    if (target == selected)
        return;
    resetRoom();
    selected = target;
    if (creationTarget == selected && !selected.isEmpty())
        host.holdPolicy();
    if (creationTarget != selected) {
        creationTarget.clear();
        creationOid.clear();
        expectCreate = false;
    }
}
void ProtectedRoom::hold(QString reason, bool forgetControls) {
    cancelRecovery();
    recoveryPassword->clear();
    if (requestingDirectory ||
        (purpose != Purpose::idle && members.state() == onyx::RoomMembership::State::reading))
        wireAmbiguous = true;

    host.clearTransient();
    ++revision;
    prepared.reset();
    sendOnce = false;
    busyBackup = false;
    purpose = Purpose::idle;
    pendingDigest.clear();
    directory.reset();
    requestingDirectory = false;
    accounts.clear();
    snapshot.clear();
    configured.clear();
    ping.clear();
    deadline.stop();
    if (forgetControls)
        controls.clear();
    if (group)
        group->revoke();
    if (host.cancelProtectedQueue)
        host.cancelProtectedQueue();
    status(std::move(reason));
}
void ProtectedRoom::policyChanged() {
    if (!lease)
        return;
    if (!host.required())
        hold(tr("Waiting for a verified required-room policy."));
    else
        status(tr("Required-room policy verified. Review current room members and devices."));
}
void ProtectedRoom::reviewedDirectory(const QByteArray &account, const QList<onyx::Peer> &enrolled,
                                      bool complete) {
    QList<onyx::Peer> expected;
    for (const auto &p : configured)
        if (p.account == account)
            expected.append(p);
    if (expected.isEmpty())
        return;
    if (!complete || enrolled.size() != expected.size() ||
        !std::all_of(expected.begin(), expected.end(), [&](const auto &p) {
            return enrolled.contains(p) && (p == lease->device()->identity() || host.trusted(p));
        }))
        hold(tr("The previously reviewed device directory changed. Review the room again."));
}
bool ProtectedRoom::listing() const { return requestingDirectory || wireAmbiguous; }
void ProtectedRoom::activate() {
    if (lease || opening || wireAmbiguous || !host.canUse())
        return;
    const auto generation = life;
    opening = true;
    status(tr("Opening the local credential store..."));
    worker<std::shared_ptr<onyx::DeviceLease>>(
        this, [s = scope] { return onyx::DeviceLease::acquire(s, onyx::VaultIntent::inspect); },
        [this, generation](auto found) {
            if (generation != life)
                return;
            opening = false;
            if (found->status() != onyx::VaultStatus::ready || !found->device() || !host.canUse()) {
                status(tr("Enroll a local device or unlock the operating system credential store first."));
                return;
            }
            if (!validNetwork(network->text().toUtf8())) {
                status(tr("Enter the same group network ID as the other devices."));
                return;
            }
            lease = found;
            if (!host.capable() && !host.requestCaps()) {
                lease.reset();
                status(tr("The server lacks the authenticated group capabilities."));
                return;
            }
            if (!ircx)
                host.sendCommand("IRCX");
            status(host.capable() && ircx
                       ? tr("Device selected. Review the current room or create a required room.")
                       : tr("Waiting for the server to enable protected-room capabilities."));
        });
}
void ProtectedRoom::createRoom() {
    const auto target = members.canonical(newRoom->text().toUtf8());
    if (!lease || !host.canUse() || !host.capable() || !ircx || wireAmbiguous || !validTarget(target) ||
        target == selected)
        return;
    if (!host.sendCommand("CREATE " + target))
        return;
    creationTarget = target;
    creationOid.clear();
    expectCreate = true;
    requirePolicy = false;
    status(tr("Waiting for server confirmation of room creation."));
}
void ProtectedRoom::begin(Purpose next) {
    if (!lease || !host.canUse() || !host.capable() || !host.required() || wireAmbiguous || !ping.isEmpty() ||
        purpose != Purpose::idle || busyBackup || (next == Purpose::inspectBackup && readingBackup) ||
        host.directoryBusy()) {
        status(tr("A verified required room, available device and completed prior operation are required."));
        return;
    }
    const auto channel = members.canonical(host.channel());
    if (!validTarget(channel) || channel != selected || !validNetwork(network->text().toUtf8()))
        return;
    purpose = next;
    accountIndex = 0;
    accounts.clear();
    snapshot.clear();
    requestingDirectory = false;
    const auto commands = members.begin(selected);
    if (commands.isEmpty()) {
        purpose = Purpose::idle;
        status(tr("Waiting for the current server's complete WHOX, prefix and room information."));
        return;
    }
    for (const auto &command : commands)
        if (!host.sendCommand(command)) {
            hold(tr("Could not request the room membership."));
            return;
        }
    deadline.start();
    status(tr("Checking room membership and operator authority."));
}
void ProtectedRoom::nextDirectory() {
    if (accountIndex == accounts.size()) {
        complete();
        return;
    }
    if (host.directoryBusy()) {
        hold(tr("Finish the device lookup and review this room again."));
        return;
    }
    requestingDirectory = true;
    if (!directory.begin(accounts[accountIndex], scope.server.toStdString()) ||
        !host.sendCommand("E2EEKEY LIST " + accounts[accountIndex])) {
        hold(tr("Could not request the complete device directory."));
        return;
    }
}
void ProtectedRoom::complete() {
    deadline.stop();
    const auto operation = purpose;
    purpose = Purpose::idle;
    if (!lease || !host.required() || !host.capable() ||
        members.state() != onyx::RoomMembership::State::complete) {
        hold(tr("Room membership or encryption policy changed."));
        return;
    }
    const auto &self = lease->device()->identity();
    if (!snapshot.contains(self)) {
        hold(tr("The enrolled device is absent from the current directory."));
        return;
    }
    std::sort(snapshot.begin(), snapshot.end(), [](const auto &a, const auto &b) {
        return a.account == b.account ? a.id < b.id : a.account < b.account;
    });
    const auto previous = signers->currentData().toByteArray();
    signers->clear();
    for (const auto &p : snapshot)
        if (members.authorized(p.account))
            signers->addItem(QString::fromUtf8(p.account + " / " + p.id), p.id);
    signers->setCurrentIndex(signers->count() == 1 ? 0 : signers->findData(previous));
    const auto selectedId = signers->currentData().toByteArray();
    const auto it =
        std::find_if(snapshot.begin(), snapshot.end(), [&](const auto &p) { return p.id == selectedId; });
    if (it == snapshot.end()) {
        hold(tr("Select an authorized operator device, then review the room."), false);
        return;
    }
    const auto net = network->text().toUtf8();
    if (!group || groupNetwork != net) {
        group = std::make_unique<onyx::Room>(*lease->device(), net, selected, members.casemapping());
        groupNetwork = net;
        configured.clear();
    }
    const bool changed = configured != snapshot || author != *it;
    if (changed) {

        host.clearTransient();
        if (!group->configure(snapshot, *it)) {
            hold(tr("The reviewed directory is inconsistent or the room requires recovery."));
            return;
        }
        configured = snapshot;
        author = *it;
    }
    if (operation == Purpose::checkpoint) {
        bool epochValid = false;
        const auto epoch = approvalEpoch->text().toUInt(&epochValid);
        if (!epochValid || !approvalEpoch->hasAcceptableInput() ||
            !group->approveCheckpoint(epoch, approvalHash->text().toLatin1().trimmed().toLower(),
                                      approvalFingerprint->text().toLatin1().trimmed().toLower())) {
            status(tr("The supplied checkpoint or operator fingerprint could not be accepted."));
            return;
        }
    }
    applyControls();
    openStored();
    if (operation == Purpose::inspectBackup) {
        inspectRecovery();
        return;
    }
    if (operation == Purpose::openBackup) {
        openRecovery();
        return;
    }
    if (operation == Purpose::rotate) {
        if (author != self) {
            status(tr("Only the selected operator device can rotate the key."));
            return;
        }
        if (!group->epoch() &&
            (creationOid.isEmpty() || creationTarget != selected || !members.isSoleFounder() ||
             configured.size() != 1 || !group->authorizeGenesis())) {
            status(tr("Starting an epoch requires this device to have just created the room alone."));
            return;
        }
        if (prepared) {
            auto backup = std::move(prepared);
            sendRotation(backup, revision);
            return;
        }
        auto pass = password->text().toUtf8();
        password->clear();
        if (pass.size() < 12 || pass.size() > 1024) {
            wipe(pass);
            status(tr("Enter a backup passphrase of 12 to 1024 bytes."));
            return;
        }
        const auto dir = backupDirectory;
        const auto rev = revision;
        busyBackup = true;
        status(tr("Preparing the encrypted room-key backup."));
        worker<std::shared_ptr<onyx::Backup>>(
            this,
            [pass = std::move(pass), dir]() mutable { return onyx::Backup::prepare(std::move(pass), dir); },
            [this, rev](auto backup) {
                if (rev != revision)
                    return;
                busyBackup = false;
                if (!backup) {
                    hold(tr("Could not prepare the encrypted backup."));
                    return;
                }
                prepared = std::move(backup);
                begin(Purpose::rotate);
                if (purpose != Purpose::rotate)
                    prepared.reset();
            });
        return;
    }
    if (operation == Purpose::send) {
        if (changed || !group->ready()) {
            status(tr("Room keys changed. Review the current epoch before sending."));
            return;
        }
        sendOnce = true;
        host.submitVerified(pendingDigest);
        sendOnce = false;
        pendingDigest.clear();
    }
    if (group->ready())
        status(tr("Verified epoch %1\nCommit %2\nOperator fingerprint %3")
                   .arg(group->epoch())
                   .arg(QString::fromLatin1(group->acceptedHashHex()),
                        QString::fromLatin1(onyx::fingerprint(author))));
    else
        status(
            tr("Members and operator verified. Waiting for an approved commit and this device's welcome."));
}
bool ProtectedRoom::sendRotation(std::shared_ptr<onyx::Backup> backup, quint64 rev) {
    if (!group || revision != rev || !host.required() || !host.capable() || !backup)
        return false;

    cancelRecovery();
    host.clearTransient();
    const auto rotation = group->rotate(*backup);
    if (!rotation) {
        hold(tr("Could not store the encrypted backup and prepare the signed rotation."));
        return false;
    }
    creationOid.clear();
    creationTarget.clear();
    ping = "cc-group-" + QByteArray::number(QRandomGenerator::system()->generate64(), 16);
    for (const auto &c : rotation->controls)
        if (!host.sendProtected(c.wire())) {
            hold(tr("The rotation was interrupted. Room sending is held."));
            return false;
        }
    if (!host.sendCommand("PING :" + ping)) {
        hold(tr("The rotation confirmation could not be requested."));
        return false;
    }
    deadline.start();
    status(tr("Waiting for the authenticated rotation echo and server confirmation."));
    return true;
}
void ProtectedRoom::applyControls() {
    if (!group || configured.isEmpty() || !host.required() || !host.capable() ||
        members.state() != onyx::RoomMembership::State::complete)
        return;
    const bool hadKey = group->ready();
    const auto previous = group->acceptedHashHex();
    for (const auto &r : controls) {
        if (members.accountForNick(r.nick) == r.account)
            group->receive(r.c, r.account);
    }
    if (hadKey && (!group->ready() || previous != group->acceptedHashHex())) {
        cancelRecovery();
        host.clearTransient();
    }
    if (group->ready())
        controls.clear();
}
void ProtectedRoom::observe(const ircv3::Message &m) {
    if (scope.server.isEmpty())
        return;
    const auto p = [&](size_t i) {
        return i < m.parameters.size() ? QByteArray::fromStdString(m.parameters[i]) : QByteArray{};
    };
    const auto from = QByteArray::fromStdString(m.prefix);
    const bool tagged = m.tags.contains("batch") || m.tags.contains("label");
    const bool direct = from == scope.server && !tagged;
    const auto source = from.split('!').first();
    const bool user = from.contains('!') && from.contains('@') && !source.isEmpty();
    const auto sameNick = [&](const QByteArray &n) {
        return members.canonical(n) == members.canonical(localNick);
    };
    if (direct && m.command == "800" && sameNick(p(0)))
        ircx = true;
    if (direct && m.command == "CREATE" && expectCreate && m.parameters.size() == 2 &&
        members.canonical(p(0)) == creationTarget) {
        const auto oid = p(1);
        expectCreate = false;
        if (oid.size() == 9 && oid[0] == '0' && std::all_of(oid.cbegin() + 1, oid.cend(), [](char c) {
                return (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || (c >= '0' && c <= '9');
            })) {
            creationOid = oid;
            requirePolicy = true;
        }
    }
    if ((expectCreate || !creationOid.isEmpty()) && members.canonical(p(0)) == creationTarget &&
        ((m.command == "JOIN" && !sameNick(source)) || m.command == "PART" || m.command == "KICK" ||
         (m.command == "MODE" && !(expectCreate && direct && m.parameters.size() == 2 && p(1) == "+nt")))) {
        expectCreate = false;
        creationOid.clear();
        requirePolicy = false;
    }
    if (user && m.command == "NICK" && sameNick(source))
        localNick = p(0);
    const bool readingMembers = members.state() == onyx::RoomMembership::State::reading;
    const bool deviceMutation =
        m.command == "PROP" && p(1).toLower().startsWith("e2ee.device.") &&
        (members.accounts().contains(p(0).toLower()) || !members.accountForNick(p(0)).isEmpty());
    const bool memberEvent = members.observe(m);
    if (!lease)
        return;
    if ((m.command == "CAP" || m.command == "800") && host.capable() && ircx && !group)
        status(tr("Device selected. Review the current room or create a required room."));
    if (m.command == "CAP" && !host.capable() && (group || purpose != Purpose::idle)) {
        hold(tr("Required capabilities changed."));
        return;
    }
    if (requirePolicy && direct && selected == creationTarget && members.receivedInitialNames(selected) &&
        (m.command == "CREATE" ||
         (m.command == "366" && sameNick(p(0)) && members.canonical(p(1)) == selected))) {
        requirePolicy = false;
        host.holdPolicy();
        policyPing = "cc-policy-" + QByteArray::number(QRandomGenerator::system()->generate64(), 16);
        if (!host.sendCommand("PROP " + selected + " encryption-policy :required") ||
            !host.sendCommand("PING :" + policyPing)) {
            creationOid.clear();
            policyPing.clear();
            wireAmbiguous = true;
            hold(tr("Room policy change failed. Reconnect to verify it."));
        }
    }
    if (direct && m.command == "PONG" && !policyPing.isEmpty() && !m.parameters.empty() &&
        p(m.parameters.size() - 1) == policyPing) {
        policyPing.clear();
        host.readPolicy();
        return;
    }
    if (deviceMutation || (memberEvent && members.state() == onyx::RoomMembership::State::invalid)) {
        if (requestingDirectory || readingMembers)
            wireAmbiguous = true;
        hold(tr("Room membership, visibility or authority changed. Review the room again."));
        return;
    }
    if (tagged)
        return; // A live mutation may revoke trust. Tagged replies cannot establish it.
    if (memberEvent && members.state() == onyx::RoomMembership::State::complete && purpose != Purpose::idle) {
        accounts = members.accounts();
        accountIndex = 0;
        if (accounts.isEmpty()) {
            hold(tr("The authenticated room roster is empty."));
            return;
        }
        nextDirectory();
        return;
    }
    if (requestingDirectory && directory.receive(m, localNick.toStdString())) {
        using S = onyx::DirectoryReview::State;
        if (directory.state() == S::collecting)
            return;
        requestingDirectory = false;
        if (directory.state() != S::complete || directory.devices().isEmpty() ||
            snapshot.size() + directory.devices().size() > 256) {
            hold(tr("Every account needs a complete device directory."));
            return;
        }
        for (const auto &peer : directory.devices()) {
            if (peer != lease->device()->identity() && !host.trusted(peer)) {
                hold(tr("Compare and approve the fingerprint of %1 / %2 in Verify Onyx devices.")
                         .arg(QString::fromLatin1(peer.account), QString::fromLatin1(peer.id)),
                     false);
                return;
            }
            snapshot.append(peer);
        }
        ++accountIndex;
        nextDirectory();
        return;
    }
    if (direct && (m.command == "FAIL" || m.command == "WARN") && p(0) == "E2EEGROUP") {
        hold(tr("The server rejected a group control. Sending is held."));
        return;
    }
    if (direct && m.command == "PONG" && !ping.isEmpty() && !m.parameters.empty() &&
        p(m.parameters.size() - 1) == ping) {
        ping.clear();
        deadline.stop();
        if (group && group->ready())
            begin(Purpose::review);
        else
            hold(tr("The server did not confirm the complete rotation."));
        return;
    }
    const bool commit = m.command == "E2EE.COMMIT";
    if (!user || (!commit && m.command != "E2EE.WELCOME") || m.parameters.size() != (commit ? 4u : 6u) ||
        !host.required() || !host.capable() || members.canonical(p(0)) != selected)
        return;
    onyx::Control control{selected,
                          commit ? "commit" : "welcome",
                          p(2),
                          commit ? QByteArray{} : p(3),
                          commit ? QByteArray{} : p(4),
                          p(commit ? 3 : 5)};
    if (control.payload.size() > 4096 ||
        (!commit && (control.targetAccount != lease->device()->identity().account ||
                     control.targetDevice != lease->device()->identity().id)))
        return;
    if (controls.size() >= 16) {
        hold(tr("Too many unverified controls. Request a new room review."));
        return;
    }
    controls.append({control, source, p(1).toLower()});
    applyControls();
    openStored();
    if (!group || !group->ready())
        status(tr("Waiting for the room operator's verified checkpoint and targeted welcome."));
}
bool ProtectedRoom::submit(QByteArrayView encoded) {
    if (!group || !group->ready() || !ping.isEmpty() || purpose != Purpose::idle || !host.required() ||
        encoded.isEmpty() || encoded.size() > 3031 || encoded.contains('\r') || encoded.contains('\n') ||
        encoded.contains('\0'))
        return false;
    pendingDigest = QCryptographicHash::hash(encoded, QCryptographicHash::Sha256);
    begin(Purpose::send);
    return purpose == Purpose::send;
}
QByteArray ProtectedRoom::sealValidated(QByteArrayView encoded) {
    if (!sendOnce || !group || !group->ready() || !host.required() || !host.capable() || !ping.isEmpty() ||
        QCryptographicHash::hash(encoded, QCryptographicHash::Sha256) != pendingDigest)
        return {};
    sendOnce = false;
    return group->seal(encoded);
}
#if defined(COMIC_CHAT_NATIVE_PAIR_BINDING) || defined(COMIC_CHAT_NATIVE_PAIR_VIEW)
quint32 ProtectedRoom::pairMemberEpoch(const QByteArray& nick,const QByteArray& account) const {
    if (!group || !group->ready() || !lease || processingArchive || purpose!=Purpose::idle ||
        !host.canUse() || !host.required() || !host.capable() || host.directoryBusy() ||
        !matches(host.channel()) || account.isEmpty() || members.accountForNick(nick)!=account) return 0;
    for (const auto& peer : configured)
        if (peer!=lease->device()->identity() && !host.trusted(peer)) return 0;
    return group->epoch();
}
#endif
QByteArray ProtectedRoom::open(const ircv3::Message &m) {
    if (!processingArchive &&
        (!group || !group->ready() || purpose != Purpose::idle || host.directoryBusy())) {
        remember(m);
        return {};
    }
    if (!group || !group->ready() || !host.required() || !host.capable() ||
        !ircv3::encrypted_room_message(m) || m.command != "PRIVMSG" || m.parameters.size() != 2 ||
        members.canonical(QByteArray::fromStdString(m.parameters[0])) != selected)
        return {};
    const auto tag = m.tags.find("account");
    const auto from = QByteArray::fromStdString(m.prefix);
    const auto encryption = m.tags.find("+onyx/e2ee");
    if (encryption == m.tags.end() || encryption->second != "mls" || !lease || host.directoryBusy() ||
        !std::all_of(configured.begin(), configured.end(), [&](const auto &peer) {
            return peer == lease->device()->identity() || host.trusted(peer);
        }))
        return {};
    if (tag == m.tags.end() || !tag->second || !from.contains('!') || !from.contains('@'))
        return {};
    const auto account = QByteArray::fromStdString(*tag->second).toLower();
    if (account.isEmpty() || members.accountForNick(from.split('!').first()) != account)
        return {};
    auto clear = group->open(QByteArray::fromStdString(m.parameters[1]));
    if (!clear.isEmpty() && !processingArchive)
        remember(m, false, true);
    return clear;
}

// Keep only bounded ciphertext and the authenticated IRC delivery fields needed
// to attribute it. This cache belongs to one physical account and selected room.
void ProtectedRoom::remember(const ircv3::Message &m, bool history, bool opened) {
    if (!host.canUse() || scope.server.isEmpty() || m.command != "PRIVMSG" || m.parameters.size() != 2 ||
        m.prefix.size() > 256 || !matches(QByteArray::fromStdString(m.parameters[0])))
        return;
    const auto mode = m.tags.find("+onyx/e2ee"), account = m.tags.find("account");
    if (mode == m.tags.end() || mode->second != "mls")
        return;
    const bool identified = account != m.tags.end() && account->second && !account->second->empty() &&
                            account->second->size() <= 64 && *account->second != "*" &&
                            m.prefix.find('!') != std::string::npos &&
                            m.prefix.find('@') != std::string::npos;
    if (!identified && (!history || account != m.tags.end()))
        return;
    const auto &envelope = m.parameters[1];
    const auto epoch = onyx::Room::envelopeEpoch({envelope.data(), qsizetype(envelope.size())});
    if (!epoch)
        return;
    for (auto it = archive.begin(); it != archive.end(); ++it) {
        if (it->message.parameters[1] != envelope)
            continue;
        if (!it->opened && identified && !it->message.tags.contains("account")) {
            history |= it->history;
            archiveSize -= it->bytes;
            archive.erase(it);
            break;
        }
        it->history |= history;
        it->opened |= opened;
        return;
    }
    ircv3::Message copy{{}, m.prefix, m.command, m.parameters};
    qsizetype bytes = qsizetype(envelope.size() + m.prefix.size() + m.parameters[0].size());
    for (const char *name : {"account", "+onyx/e2ee", "time", "msgid"}) {
        auto found = m.tags.find(name);
        if (found == m.tags.end() || !found->second || found->second->size() > 256)
            continue;
        copy.tags.emplace(*found);
        bytes += qsizetype(found->second->size());
    }
    while (!archive.isEmpty() && (archive.size() >= 128 || archiveSize + bytes > 384 * 1024)) {
        archiveSize -= archive.front().bytes;
        archive.pop_front();
    }
    archive.append({std::move(copy), epoch,
                    group && group->epoch() == epoch ? group->acceptedHashHex() : QByteArray{}, bytes,
                    history, opened});
    archiveSize += bytes;
}
void ProtectedRoom::openStored() {
    if (processingArchive || !group || !group->ready() || !ping.isEmpty() || purpose != Purpose::idle ||
        !host.required() || !host.capable() || host.directoryBusy() ||
        members.state() != onyx::RoomMembership::State::complete)
        return;
    processingArchive = true;
    const auto epoch = group->epoch();
    const auto head = group->acceptedHashHex();
    for (auto &item : archive) {
        if (item.opened || item.epoch != epoch || (!item.head.isEmpty() && item.head != head))
            continue;
        auto clear = open(item.message);
        bool identified = !clear.isEmpty();
        // Pinned Onyx history retains the seal but omits account-tag. The
        // group ciphertext alone cannot identify an individual author.
        if (!identified && item.history && !item.message.tags.contains("account") &&
            item.message.tags.contains("+onyx/e2ee") && item.message.tags.at("+onyx/e2ee") == "mls" &&
            lease && std::all_of(configured.begin(), configured.end(), [&](const auto &p) {
                return p == lease->device()->identity() || host.trusted(p);
            }))
            clear = group->open(QByteArray::fromStdString(item.message.parameters[1]));
        if (clear.isEmpty())
            continue;
        item.opened = true;
        host.showDeferred(item.message, clear, identified);
        wipe(clear);
    }
    processingArchive = false;
}

void ProtectedRoom::discardMessage(const std::string& id) {
    for (auto it=archive.begin(); it!=archive.end();) {
        const auto tag=it->message.tags.find("msgid");
        if (tag!=it->message.tags.end() && tag->second==id) {
            archiveSize-=it->bytes;
            it=archive.erase(it);
        } else ++it;
    }
}

void ProtectedRoom::cancelRecovery() {
    ++recoveryRequest;
    recovery.reset();
    recoveryTimeout.stop();
}
void ProtectedRoom::hideEvent(QHideEvent *e) {
    cancelRecovery();
    recoveryPassword->clear();
    QDialog::hideEvent(e);
}
void ProtectedRoom::inspectRecovery() {
    cancelRecovery();
    bool ok = false;
    const auto past = approvalEpoch->text().toUInt(&ok);
    const auto proof = ok && group ? group->historyProof(past) : std::nullopt;
    if (!proof) {
        status(tr("Choose a past epoch whose signed commit this device accepted in this room session."));
        return;
    }
    const auto file = backupPath->text();
    auto pass = recoveryPassword->text().toUtf8();
    recoveryPassword->clear();
    if (file.isEmpty() || pass.size() < 12 || pass.size() > 1024) {
        wipe(pass);
        status(tr("Choose a backup file and enter its passphrase."));
        return;
    }
    const auto generation = recoveryRequest, rev = revision;
    readingBackup = true;
    status(tr("Authenticating the file and its original signed key commitment."));
    worker<std::shared_ptr<onyx::RecoveredEpoch>>(
        this,
        [file, pass = std::move(pass), receipt = *proof]() mutable {
            return onyx::RecoveredEpoch::read(file, std::move(pass), receipt);
        },
        [this, generation, rev](auto candidate) {
            readingBackup = false;
            if (generation != recoveryRequest || rev != revision)
                return;
            if (!candidate || !group || !host.required() || !host.capable() ||
                group->historyProof(candidate->receipt().epoch) != candidate->receipt()) {
                status(tr("The backup could not be authenticated for the selected account, room and accepted "
                          "epoch."));
                return;
            }
            recovery = std::move(candidate);
            recoveryTimeout.start();
            approvalFingerprint->clear();
            const auto &receipt = recovery->receipt();
            status(tr("Past epoch %1, signed by %2 / %3. Commit %4. Compare the operator signing fingerprint "
                      "independently, enter it above, then open the verified history.")
                       .arg(receipt.epoch)
                       .arg(QString::fromUtf8(receipt.signer.account), QString::fromLatin1(receipt.signer.id),
                            QString::fromLatin1(receipt.head.toHex())));
        });
}
void ProtectedRoom::openRecovery() {
    if (!recovery || !group || !recoveryTimeout.isActive()) {
        status(tr("Verify the backup before opening history."));
        return;
    }
    const auto &proof = recovery->receipt();
    if (group->historyProof(proof.epoch) != proof ||
        approvalFingerprint->text().toLatin1().trimmed().toLower() != onyx::fingerprint(proof.signer)) {
        status(tr("Supply the verified original operator fingerprint for this backup."));
        return;
    }
    auto key = std::move(recovery);
    recoveryTimeout.stop();
    approvalFingerprint->clear();
    host.clearHistorical();
    int shown = 0;
    for (const auto &item : archive) {
        if (item.epoch != proof.epoch || (!item.head.isEmpty() && item.head != proof.head.toHex()))
            continue;
        const auto envelope = QByteArray::fromStdString(item.message.parameters[1]);
        auto clear = group->openHistory(*key, envelope);
        if (clear.isEmpty())
            continue;
        host.showHistorical(item.message, clear);
        wipe(clear);
        ++shown;
    }
    status(tr("Opened %1 retained message(s) from past epoch %2.").arg(shown).arg(proof.epoch));
}
