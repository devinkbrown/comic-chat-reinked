// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "onyx_vault.h"
#include "onyx_directory.h"
#include <QDialog>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPromise>
#include <QPushButton>
#include <QThreadPool>
#include <QTimer>
#include <functional>

class OnyxLocalDevice : public QObject {
  public:
    OnyxLocalDevice(QDialog *owner, QFormLayout *form) : QObject(owner), window(owner) {
        auto *row = new QWidget(owner);
        auto *buttons = new QHBoxLayout(row);
        buttons->setContentsMargins(0, 0, 0, 0);
        auto *inspect = new QPushButton(tr("Show local device"), row);
        auto *enroll = new QPushButton(tr("Enroll this device"), row);
        retire = new QPushButton(tr("Retire this device"), row);
        for (auto *b : {inspect, enroll, retire})
            buttons->addWidget(b);
        inspect->setObjectName("inspectLocalDevice");
        enroll->setObjectName("enrollLocalDevice");
        retire->setObjectName("retireLocalDevice");
        form->addRow(tr("My device"), row);
        detail = new QLabel(owner);
        detail->setObjectName("localDeviceStatus");
        detail->setWordWrap(true);
        detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form->addRow(detail);
        timeout.setSingleShot(true);
        timeout.setInterval(15000);
        connect(&timeout, &QTimer::timeout, this, [this] {
            if (ambiguousReply)
                ambiguousReply();
            finish(tr("The server did not confirm the change. Your local key is retained. Retry on a "
                      "verified connection."));
        });
        connect(inspect, &QPushButton::clicked, this, [this] { begin(onyx::VaultIntent::inspect); });
        connect(enroll, &QPushButton::clicked, this, [this] {
            const auto owner = generation;
            if (!busy())
                confirm(tr("Enroll Onyx device"),
                        tr("Store this device's private keys in your operating system credential store and "
                           "publish its public record to %1 for %2?")
                            .arg(QString::fromUtf8(scope.host), QString::fromUtf8(scope.account)),
                        [this, owner] {
                            if (owner == generation && !busy())
                                begin(onyx::VaultIntent::enroll);
                        });
        });
        connect(retire, &QPushButton::clicked, this, [this] {
            const auto owner = generation;
            const auto id = displayed.id;
            if (!busy() && !id.isEmpty())
                confirm(tr("Retire Onyx device"),
                        tr("Remove %1 from %2's directory, then erase this device's private keys from your "
                           "credential store?")
                            .arg(QString::fromLatin1(id), QString::fromUtf8(scope.account)),
                        [this, owner, id] {
                            if (owner == generation && !busy() && displayed.id == id)
                                begin(onyx::VaultIntent::retire);
                        });
        });
        reset();
    }
    std::function<void()> ambiguousReply;
    // Asks before enrolling or retiring: yes runs only on Yes. Unset, a Qt
    // message box asks (an interface without Qt windows sets it).
    std::function<void(const QString &title, const QString &text, std::function<void()> yes)> ask;
    bool busy() const { return phase != Phase::idle; }
    void reset() {
        ++generation;
        timeout.stop();
        phase = Phase::idle;
        lease.reset();
        scope = {};
        send = {};
        otherBusy = {};
        displayed = {};
        snapshot.reset();
        detail->clear();
        retire->setEnabled(false);
    }
    void bind(const onyx::VaultScope &binding, std::function<bool(QByteArray)> transmit,
              std::function<bool()> occupied) {
        if (scope != binding)
            reset();
        scope = binding;
        send = std::move(transmit);
        otherBusy = std::move(occupied);
    }
    bool receive(const ircv3::Message &m, std::string_view nick) {
        if (!lease || (phase != Phase::ack && phase != Phase::directory && phase != Phase::retireCheck) ||
            m.prefix != scope.server.toStdString() || (m.tags.contains("batch") || m.tags.contains("label")))
            return false;
        if ((m.command == "FAIL" || m.command == "WARN") && !m.parameters.empty() &&
            m.parameters[0] == "E2EEKEY") {
            finish(tr("The server declined the device change. Your local key is retained."));
            return true;
        }
        if (phase == Phase::ack) {
            if (m.command != "NOTICE" || m.parameters.size() != 2 || m.parameters[0] != nick)
                return false;
            const auto &peer = lease->device()->identity();
            const auto expected = intent == onyx::VaultIntent::retire
                                      ? "E2EEKEY DELETED id=" + peer.id
                                      : "E2EEKEY ADDED id=" + peer.id + " alg=onyx-ogc1-v1";
            if (QByteArray::fromStdString(m.parameters[1]) != expected)
                return false;
            phase = Phase::directory;
            if (!snapshot.begin(scope.account, scope.server.toStdString()) ||
                !send("E2EEKEY LIST " + scope.account)) {
                finish(tr("Directory confirmation failed. Your local key is retained."));
            }
            return true;
        }
        if (!snapshot.receive(m, nick))
            return false;
        using State = onyx::DirectoryReview::State;
        if (snapshot.state() == State::collecting)
            return true;
        if (snapshot.state() != State::complete) {
            finish(tr("The server returned an incomplete directory. Your local key is retained."));
            return true;
        }
        const auto peer = lease->device()->identity();
        if (intent != onyx::VaultIntent::retire) {
            if (snapshot.devices().contains(peer))
                showDevice(peer, tr("Enrolled."));
            else
                finish(tr("The server has not confirmed this exact public key."));
            return true;
        }
        if (phase == Phase::retireCheck && snapshot.devices().contains(peer)) {
            phase = Phase::ack;
            snapshot.reset();
            if (!send("E2EEKEY DEL " + peer.id))
                finish(tr("Could not send the removal request. Your local key is retained."));
            else
                timeout.start();
            return true;
        }
        if (std::any_of(snapshot.devices().begin(), snapshot.devices().end(),
                        [&](const auto &p) { return p.id == peer.id; })) {
            finish(tr("The device is still listed. Its private keys are retained."));
            return true;
        }
        phase = Phase::store;
        timeout.stop();
        const auto current = lease;
        run<bool>([current, id = peer.id] { return current->finishRetirement(id); },
                  [this](bool ok) {
                      if (ok) {
                          displayed = {};
                          retire->setEnabled(false);
                      }
                      finish(ok ? tr("Device removed from the server and local credential store.")
                                : tr("Server removal confirmed. Retry retirement to erase the local key."));
                  });
        return true;
    }

  private:
    enum class Phase { idle, store, ack, directory, retireCheck };
    template <class T, class Work, class Done> void run(Work work, Done done) {
        auto promise = std::make_shared<QPromise<T>>();
        auto *watcher = new QFutureWatcher<T>(this);
        const auto token = generation;
        connect(watcher, &QFutureWatcher<T>::finished, this, [this, watcher, token, done = std::move(done)] {
            watcher->deleteLater();
            if (generation == token)
                done(watcher->result());
        });
        promise->start();
        watcher->setFuture(promise->future());
        QThreadPool::globalInstance()->start([promise, work = std::move(work)] {
            promise->addResult(work());
            promise->finish();
        });
    }
    void begin(onyx::VaultIntent newIntent) {
        if (busy() || !send || (otherBusy && otherBusy()))
            return;
        phase = Phase::store;
        intent = newIntent;
        const auto id = displayed.id;
        detail->setText(tr("Opening the operating system credential store..."));
        run<std::shared_ptr<onyx::DeviceLease>>(
            [s = scope, newIntent, id] { return onyx::DeviceLease::acquire(s, newIntent, id); },
            [this](auto result) {
                using Status = onyx::VaultStatus;
                if (result->status() != Status::ready) {
                    if (result->status() == Status::retiring && result->device()) {
                        showDevice(result->device()->identity(), tr("Retirement pending."));
                        return;
                    }
                    switch (result->status()) {
                    case Status::locked:
                        finish(tr("Another Comic Chat window is managing this device."));
                        return;
                    case Status::missing:
                        displayed = {};
                        retire->setEnabled(false);
                        finish(tr("This account has no device in the local credential store."));
                        return;
                    case Status::damaged:
                        finish(tr("The local credential record did not match this account and device. The "
                                  "record was preserved."));
                        return;
                    case Status::retiring:
                        finish(tr("Finish retiring the existing device before enrolling another."));
                        return;
                    default:
                        finish(tr("The operating system credential store is unavailable or locked."));
                        return;
                    }
                }
                lease = std::move(result);
                const auto peer = lease->device()->identity();
                if (intent == onyx::VaultIntent::inspect) {
                    showDevice(peer, tr("Stored locally."));
                    return;
                }
                const bool removing = intent == onyx::VaultIntent::retire;
                phase = removing ? Phase::retireCheck : Phase::ack;
                const auto cmd = removing ? "E2EEKEY LIST " + scope.account
                                          : "E2EEKEY ADD " + peer.id + " onyx-ogc1-v1 " +
                                                onyx::canonicalBase64(peer.record);
                if ((removing && !snapshot.begin(scope.account, scope.server.toStdString())) || !send(cmd)) {
                    finish(tr("Could not send the device change. Your local key is retained."));
                    return;
                }
                timeout.start();
                detail->setText(tr("Waiting for the server to confirm this device change."));
            });
    }
    void confirm(const QString &title, const QString &text, std::function<void()> yes) {
        if (ask) {
            ask(title, text, std::move(yes));
            return;
        }
        if (QMessageBox::question(window, title, text, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) ==
            QMessageBox::Yes)
            yes();
    }
    void showDevice(const onyx::Peer &p, const QString &state) {
        displayed = p;
        retire->setEnabled(true);
        finish(tr("%1 Device %2\nSigning fingerprint %3")
                   .arg(state, QString::fromLatin1(p.id), QString::fromLatin1(onyx::fingerprint(p))));
    }
    void finish(const QString &message) {
        timeout.stop();
        lease.reset();
        snapshot.reset();
        phase = Phase::idle;
        detail->setText(message);
    }
    QDialog *window;
    QTimer timeout;
    QLabel *detail;
    QPushButton *retire;
    onyx::VaultScope scope{};
    onyx::Peer displayed;
    std::shared_ptr<onyx::DeviceLease> lease;
    onyx::DirectoryReview snapshot;
    quint64 generation = 0;
    Phase phase = Phase::idle;
    onyx::VaultIntent intent = onyx::VaultIntent::inspect;
    std::function<bool(QByteArray)> send;
    std::function<bool()> otherBusy;
};
