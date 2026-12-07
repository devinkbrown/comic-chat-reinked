// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "onyx_directory.h"
#include "onyx_local_device.h"
#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>
#include <functional>

class DeviceReviewDialog : public QDialog {
  public:
    explicit DeviceReviewDialog(QWidget *parent) : QDialog(parent) {
        setObjectName("onyxDeviceReview");
        setWindowTitle(tr("Verify Onyx devices"));
        auto *form = new QFormLayout(this);
        local = new OnyxLocalDevice(this, form);
        local->ambiguousReply = [this] { fenced = true; };
        account = new QLineEdit(this);
        account->setObjectName("deviceAccount");
        form->addRow(tr("Onyx account"), account);
        auto *fetch = new QPushButton(tr("Look up devices"), this);
        fetch->setObjectName("lookupDevices");
        form->addRow(fetch);
        devices = new QComboBox(this);
        form->addRow(tr("Registered device"), devices);
        proof = new QLineEdit(this);
        proof->setObjectName("deviceFingerprint");
        proof->setMaxLength(64);
        form->addRow(tr("Fingerprint from the device owner"), proof);
        approve = new QPushButton(tr("Verify fingerprint"), this);
        approve->setObjectName("verifyDevice");
        form->addRow(approve);
        status = new QLabel(this);
        status->setObjectName("deviceReviewStatus");
        status->setWordWrap(true);
        form->addRow(status);
        timeout.setSingleShot(true);
        timeout.setInterval(10000);
        connect(&timeout, &QTimer::timeout, this, [this] {
            fenced = true;
            directory.timeout();
            if(directoryReviewed)directoryReviewed(directory.account(),{},false);
            refresh();
            status->setText(tr("Device lookup timed out. Reconnect before another lookup."));
        });
        connect(fetch, &QPushButton::clicked, this, [this] {
            const auto who = account->text().trimmed().toLatin1().toLower();
            if (local->busy() || directory.state() == onyx::DirectoryReview::State::collecting)
                return;
            if (!directory.begin(who, server) || !send || !send("E2EEKEY LIST " + who)) {
                directory.timeout();
                refresh();
                status->setText(
                    tr("Device lookup requires an authenticated Onyx TLS connection and a valid account."));
                return;
            }
            refresh();
            timeout.start();
        });
        connect(approve, &QPushButton::clicked, this, [this] {
            const auto i = devices->currentIndex();
            if (i < 0 || i >= directory.devices().size())
                return;
            const bool matched = directory.pin(directory.devices()[i], proof->text().trimmed().toLatin1());
            status->setText(
                matched
                    ? tr("Device fingerprint verified for this connection.")
                    : tr("Fingerprint mismatch. Compare it with the owner over a separate trusted channel."));
            proof->clear();
        });
        reset();
    }
    std::function<void(const QByteArray&,const QList<onyx::Peer>&,bool)> directoryReviewed;
    bool usingDirectory() const {return local->busy() || fenced || directory.state()==onyx::DirectoryReview::State::collecting;}
    bool trusts(const onyx::Peer& peer) const {return directory.trusted(peer);}
    // How the local device's enroll and retire questions are asked (see OnyxLocalDevice::ask).
    void setAsk(std::function<void(const QString&, const QString&, std::function<void()>)> ask) {local->ask=std::move(ask);}
    void reset() {
        timeout.stop();
        fenced = false;
        local->reset();
        directory.reset();
        server.clear();
        send = {};
        account->clear();
        refresh();
        hide();
    }
    void present(const onyx::VaultScope &scope, std::function<bool(QByteArray)> transmit) {
        const auto source = scope.server.toStdString();
        if (server != source)
            reset();
        server = source;
        send = [this, transmit = std::move(transmit)](QByteArray line) {
            return !fenced && transmit(std::move(line));
        };
        local->bind(scope, send,
                    [this] { return directory.state() == onyx::DirectoryReview::State::collecting; });
        show();
        raise();
        activateWindow();
    }
    void receive(const ircv3::Message &m, std::string_view target) {
        if (local->receive(m, target) || !directory.receive(m, target))
            return;
        if (directory.state() != onyx::DirectoryReview::State::collecting) {
            timeout.stop();
            if(directoryReviewed)directoryReviewed(directory.account(),directory.devices(),directory.state()==onyx::DirectoryReview::State::complete);
            refresh();
        }
    }

  private:
    void refresh() {
        devices->clear();
        proof->clear();
        for (const auto &peer : directory.devices())
            devices->addItem(QString::fromLatin1(peer.id));
        approve->setEnabled(directory.state() == onyx::DirectoryReview::State::complete &&
                            devices->count() > 0);
        switch (directory.state()) {
        case onyx::DirectoryReview::State::idle:
            status->setText(
                tr("Enter the SHA-256 signing fingerprint supplied independently by the device owner."));
            break;
        case onyx::DirectoryReview::State::collecting:
            status->setText(tr("Waiting for the complete device directory."));
            break;
        case onyx::DirectoryReview::State::complete:
            status->setText(devices->count()
                                ? tr("Select a device and enter its independently obtained fingerprint.")
                                : tr("This account has no registered devices."));
            break;
        case onyx::DirectoryReview::State::failed:
            status->setText(tr("Could not verify a complete device directory."));
            break;
        }
    }
    bool fenced = false;
    OnyxLocalDevice *local;
    onyx::DirectoryReview directory;
    std::string server;
    std::function<bool(QByteArray)> send;
    QLineEdit *account, *proof;
    QPushButton *approve;
    QLabel *status;
    QComboBox *devices;
    QTimer timeout;
};
