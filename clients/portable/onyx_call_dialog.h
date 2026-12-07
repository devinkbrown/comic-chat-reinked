// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "onyx_call.h"
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QPushButton>
#include <QLabel>
#include <QVBoxLayout>

// The Qt client's window on a room call (OnyxCall does the work).
class OnyxCallDialog final : public QDialog {
    OnyxCall call;
    QLabel *status, *picture;
    QPushButton *voice, *video, *leave;
    QComboBox *microphones, *speakers, *cameras;
    QMediaDevices devices;

    // Each list starts with the system default (an empty id) followed by the
    // current devices. A refresh keeps the selected id when it still exists.
    template <class Device>
    static void fill(QComboBox *box, const QList<Device> &list, const QString &none) {
        const auto keep = box->currentData().toByteArray();
        box->clear();
        box->addItem(none, QByteArray());
        for (const auto &device : list)
            box->addItem(device.description(), device.id());
        box->setCurrentIndex(std::max(0, box->findData(keep)));
    }
    void refreshDevices() {
        fill(microphones, QMediaDevices::audioInputs(), tr("System default microphone"));
        fill(speakers, QMediaDevices::audioOutputs(), tr("System default speaker"));
        fill(cameras, QMediaDevices::videoInputs(), tr("System default camera"));
    }
    void lockDevices(bool locked) {
        for (auto *box : {microphones, speakers, cameras})
            box->setEnabled(!locked);
    }
    void start(bool useCamera) {
        call.microphoneId = microphones->currentData().toByteArray();
        call.speakerId = speakers->currentData().toByteArray();
        call.cameraId = cameras->currentData().toByteArray();
        call.start(useCamera);
    }

public:
    OnyxCallDialog(QString channel, QString nickname, QString serverName, QString host, QHostAddress peer,
                   std::function<bool(QString)> send, std::function<bool()> authorized, QWidget *parent)
        : QDialog(parent), call(channel, std::move(nickname), std::move(serverName), std::move(host), peer,
                                std::move(send), std::move(authorized)) {
        setWindowTitle(tr("Room call · %1").arg(channel));
        auto *layout = new QVBoxLayout(this);
        status = new QLabel(tr("Join the native call in %1").arg(channel), this);
        status->setObjectName("callStatus");
        status->setTextFormat(Qt::PlainText);
        layout->addWidget(status);
        auto *privacy = new QLabel(tr("Native UDP calls transmit unencrypted audio and video. Other people on "
                                      "the network can receive them."),
                                   this);
        privacy->setWordWrap(true);
        layout->addWidget(privacy);
        picture = new QLabel(this);
        layout->addWidget(picture);
        auto *choices = new QFormLayout;
        microphones = new QComboBox(this);
        speakers = new QComboBox(this);
        cameras = new QComboBox(this);
        microphones->setObjectName("callMicrophone");
        speakers->setObjectName("callSpeaker");
        cameras->setObjectName("callCamera");
        microphones->setAccessibleName(tr("Microphone"));
        microphones->setAccessibleDescription(tr("Microphone"));
        speakers->setAccessibleName(tr("Speaker"));
        speakers->setAccessibleDescription(tr("Speaker"));
        cameras->setAccessibleName(tr("Camera"));
        cameras->setAccessibleDescription(tr("Camera"));
        choices->addRow(tr("Microphone"), microphones);
        choices->addRow(tr("Speaker"), speakers);
        choices->addRow(tr("Camera"), cameras);
        layout->addLayout(choices);
        refreshDevices();
        connect(&devices, &QMediaDevices::audioInputsChanged, this, [this] { refreshDevices(); });
        connect(&devices, &QMediaDevices::audioOutputsChanged, this, [this] { refreshDevices(); });
        connect(&devices, &QMediaDevices::videoInputsChanged, this, [this] { refreshDevices(); });
        voice = new QPushButton(tr("Join with microphone"), this);
        video = new QPushButton(tr("Join with microphone and camera"), this);
        leave = new QPushButton(tr("Leave call"), this);
        for (auto *b : {voice, video, leave})
            layout->addWidget(b);
        voice->setObjectName("joinVoice");
        video->setObjectName("joinVideo");
        leave->setObjectName("leaveCall");
        leave->setEnabled(false);
        call.onStatus = [this](const QString &text) { status->setText(text); };
        call.onBusy = [this](bool busy) {
            voice->setEnabled(!busy && call.mayStart());
            video->setEnabled(!busy && call.mayStart());
            leave->setEnabled(busy);
            lockDevices(busy);
        };
        call.onPicture = [this](const QImage &image) {
            if (image.isNull())
                picture->clear();
            else
                picture->setPixmap(QPixmap::fromImage(image).scaled(320, 240));
        };
        connect(voice, &QPushButton::clicked, this, [this] { start(false); });
        connect(video, &QPushButton::clicked, this, [this] { start(true); });
        connect(leave, &QPushButton::clicked, this, &QDialog::reject);
        connect(this, &QDialog::finished, this, [this] { call.stop({}); });
    }
    ~OnyxCallDialog() override {
        call.onStatus = {};
        call.onBusy = {};
        call.onPicture = {};
    }
    void stop(const QString &reason) { call.stop(reason); }
    void receive(const ircv3::Message &m) { call.receive(m); }
};
