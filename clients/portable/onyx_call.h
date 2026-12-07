// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// A native Onyx room call (MEDIA signalling over the IRC connection, media
// over UDP), without any window of its own: the Qt dialog, the GTK window and
// the Mac panel each put their own controls on it. It is bound to one
// verified IRC connection, nickname and room; a new instance keeps no UDP or
// device state from an earlier call.
#include "ircv3.h"
#include "onyx_media_audio.h"
#include <QCoreApplication>
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0) && QT_CONFIG(permissions)
#include <QPermissions>
#endif
#include <QAudioSource>
#include <QAudioSink>
#include <QCamera>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QVideoSink>
#include <QVideoFrame>
#include <QUdpSocket>
#include <QNetworkDatagram>
#include <QHostInfo>
#include <QRegularExpression>
#include <QUrl>
#include <QElapsedTimer>
#include <QTimer>
#include <QUuid>
#include <functional>
#include <deque>
#include <memory>
#include <utility>

class OnyxCall final : public QObject {
    using Kind = onyx_media::Kind;
    enum class Phase { idle, draining, answering, offering, candidate, key, resolving, permission, live };
    Phase phase = Phase::idle;
    QString room, nick, server, hostName, barrier, candidateHost;
    int lookupId = -1;
    QHostAddress ircPeer, endpoint;
    quint16 port = 0;
    quint32 stream = 0, sequence = 0;
    QByteArray outgoing, incoming, rawAudio;
    onyx_media::PlayoutOrder playout;
    std::function<bool(QString)> signal;
    std::function<bool()> allowed;
    bool withVideo = false, joined = false, drainQueued = false;
    QUdpSocket udp;
    QTimer deadline, mixer;
    QElapsedTimer clock;
    qint64 lastVideo = -250;
    QAudioFormat inputFormat, outputFormat;
    onyx_media::AudioBlocks inputBlocks, outputBlocks;
    std::unique_ptr<QAudioSource> mic;
    std::unique_ptr<QAudioSink> speaker;
    QIODevice *output = nullptr;
    QHash<quint32, std::deque<QByteArray>> voices;
    std::unique_ptr<QCamera> camera;
    std::unique_ptr<QMediaCaptureSession> capture;
    std::unique_ptr<QVideoSink> frames;

    void report(const QString &text) {
        if (onStatus)
            onStatus(text);
    }
    void busy(bool now) {
        if (onBusy)
            onBusy(now);
    }

  public:
    // What the controls show: a line of status, whether a call is under way
    // (devices locked, Leave available) and the newest remote picture (a
    // null image clears it).
    std::function<void(const QString &)> onStatus;
    std::function<void(bool)> onBusy;
    std::function<void(const QImage &)> onPicture;
    // The devices for the next start(); empty means the system default.
    QByteArray microphoneId, speakerId, cameraId;

    OnyxCall(QString channel, QString nickname, QString serverName, QString host, QHostAddress peer,
             std::function<bool(QString)> send, std::function<bool()> authorized, QObject *parent = nullptr)
        : QObject(parent), room(std::move(channel)), nick(std::move(nickname)), server(std::move(serverName)),
          hostName(std::move(host)), ircPeer(peer), signal(std::move(send)), allowed(std::move(authorized)) {
        deadline.setSingleShot(true);
        connect(&deadline, &QTimer::timeout, this,
                [this] { stop(tr("The server did not provide a native media endpoint.")); });
        mixer.setTimerType(Qt::PreciseTimer);
        connect(&mixer, &QTimer::timeout, this, [this] { mix(); });
        connect(&udp, &QUdpSocket::readyRead, this, [this] { readPackets(); });
    }
    ~OnyxCall() override {
        onStatus = {};
        onBusy = {};
        onPicture = {};
        stop({});
    }
    bool active() const { return phase != Phase::idle; }
    bool live() const { return phase == Phase::live; }
    const QString &channel() const { return room; }
    bool mayStart() const { return phase == Phase::idle && allowed(); }

  private:
    QString codecs() const { return withVideo ? "cadencevox,cadencevis" : "cadencevox"; }
    bool command(QString verb) { return signal("MEDIA " + verb + ' ' + room); }
    void negotiate(bool offer) {
        phase = offer ? Phase::offering : Phase::answering;
        if (!signal(QString("MEDIA %1 %2 %3").arg(offer ? "OFFER" : "ANSWER", room, codecs())))
            stop(tr("Could not negotiate this call."));
    }
  public:
    void start(bool useCamera) {
        if (phase != Phase::idle || !allowed())
            return;
        withVideo = useCamera;
        busy(true);
        report(tr("Connecting to the room call…"));
        phase = Phase::draining;
        barrier = "comic-media-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        deadline.start(15000);
        if (!signal("PING :" + barrier))
            stop(tr("Could not reach the server."));
    }
  private:
    static QString token(const std::vector<std::string> &fields, std::string_view key) {
        std::string_view value;
        for (size_t i = 4; i < fields.size(); ++i) {
            std::string_view field(fields[i]);
            if (field.starts_with(key)) {
                if (!value.empty())
                    return {};
                value = field.substr(key.size());
            }
        }
        return QString::fromUtf8(value.data(), qsizetype(value.size()));
    }
    bool candidate(QString address) {
        const int split = address.lastIndexOf(':');
        if (split <= 0)
            return false;
        auto name = address.left(split);
        if (name.startsWith('[') && name.endsWith(']'))
            name = name.mid(1, name.size() - 2);
        bool ok;
        port = address.mid(split + 1).toUShort(&ok);
        if (!ok || !port)
            return false;
        candidateHost.clear();
        endpoint.clear();
        if (name.compare(hostName, Qt::CaseInsensitive) == 0)
            endpoint = ircPeer;
        else if (!endpoint.setAddress(name)) {
            static const QRegularExpression dns(QStringLiteral(
                R"(^[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?(?:\.[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?)*\.?$)"));
            const auto ascii = QString::fromLatin1(QUrl::toAce(name));
            if (ascii.isEmpty() || ascii.size() > 254 || !dns.match(ascii).hasMatch())
                return false;
            candidateHost = ascii;
            return true;
        }
        return usableEndpoint(endpoint);
    }
    bool usableEndpoint(const QHostAddress &endpoint) const {
        return !endpoint.isNull() && !endpoint.isMulticast() && endpoint != QHostAddress::Broadcast &&
               endpoint != QHostAddress::AnyIPv4 && endpoint != QHostAddress::AnyIPv6 &&
               (!endpoint.isLoopback() || ircPeer.isLoopback());
    }
    void resolveCandidate() {
        phase = Phase::resolving;
        if (candidateHost.isEmpty()) {
            phase = Phase::permission;
            requestDevices();
            return;
        }
        const auto generation = barrier;
        lookupId = QHostInfo::lookupHost(candidateHost, this, [this, generation](const QHostInfo &result) {
            if (generation != barrier || phase != Phase::resolving)
                return;
            lookupId = -1;
            for (const auto &address : result.addresses()) {
                if (!usableEndpoint(address))
                    continue;
                if (endpoint.isNull() || address.protocol() == ircPeer.protocol())
                    endpoint = address;
                if (address.protocol() == ircPeer.protocol())
                    break;
            }
            if (endpoint.isNull()) {
                stop(tr("Could not resolve the server's media address."));
                return;
            }
            phase = Phase::permission;
            requestDevices();
        });
    }
    void publish(Kind kind, const QByteArray &bytes) {
        if (phase != Phase::live || !allowed())
            return;
        const auto packet =
            onyx_media::pack(stream, ++sequence, quint64(clock.elapsed()), kind, bytes, outgoing);
        if (!packet.isEmpty() && udp.writeDatagram(packet, endpoint, port) != packet.size())
            stop(tr("Could not deliver media to the server."));
    }
    void readPackets() {
        int budget = 32;
        while (budget-- && phase == Phase::live && udp.hasPendingDatagrams()) {
            auto size = udp.pendingDatagramSize();
            if (size < 0)
                return;
            if (size > onyx_media::headerSize + onyx_media::maxVideoSize + onyx_media::tagSize) {
                udp.receiveDatagram(1);
                continue;
            }
            const auto datagram = udp.receiveDatagram();
            if (datagram.senderPort() != port || !datagram.senderAddress().isEqual(endpoint) || !allowed())
                continue;
            const auto frame = onyx_media::unpack(datagram.data(), incoming);
            if (!frame || !playout.accept(frame->stream, frame->sequence))
                continue;
            if (frame->kind == Kind::voice) {
                auto &queue = voices[frame->stream];
                if (queue.size() == 3)
                    queue.pop_front();
                queue.push_back(onyx_media::decodeVoice(frame->payload));
            } else if (withVideo) {
                const auto image = onyx_media::decodeVideo(frame->payload);
                if (!image.isNull())
                    if (onPicture)
                        onPicture(image);
            }
        }
        if (!drainQueued && phase == Phase::live && udp.hasPendingDatagrams()) {
            drainQueued = true;
            QTimer::singleShot(0, this, [this] {
                drainQueued = false;
                readPackets();
            });
        }
    }
    void mix() {
        // Qt re-arms readyRead on an unbuffered UDP socket only after a read. If a
        // notification finds hasPendingDatagrams() false (seen with Qt 6.4 on Linux),
        // no further readyRead arrives and incoming media stalls for the whole call.
        // Drain from the playout clock as well so a missed notification costs one tick.
        if (phase == Phase::live && udp.hasPendingDatagrams())
            readPackets();
        const int frames = outputBlocks.next();
        if (!output || !speaker || speaker->bytesFree() < frames * outputFormat.bytesPerFrame() ||
            voices.isEmpty())
            return;
        std::array<int, onyx_media::audioSamples> mixed{};
        for (auto it = voices.begin(); it != voices.end();) {
            const auto &bytes = it.value().front();
            for (size_t i = 0; i < mixed.size(); ++i) {
                qint16 sample;
                std::memcpy(&sample, bytes.constData() + 2 * i, sizeof sample);
                mixed[i] += sample;
            }
            it.value().pop_front();
            if (it.value().empty())
                it = voices.erase(it);
            else
                ++it;
        }
        std::array<qint16, onyx_media::audioSamples> pcm;
        for (size_t i = 0; i < mixed.size(); ++i)
            pcm[i] = qint16(std::clamp(mixed[i], -32768, 32767));
        const auto bytes = onyx_media::speakerBlock(pcm, outputFormat, frames);
        output->write(bytes);
        outputBlocks.advance();
    }
    void requestDevices() {
        if (!allowed()) {
            stop(tr("Call authorization changed."));
            return;
        }
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0) && QT_CONFIG(permissions)
        auto request = [this](const QPermission &permission) {
            auto state = qApp->checkPermission(permission);
            if (state == Qt::PermissionStatus::Granted)
                return true;
            if (state == Qt::PermissionStatus::Denied) {
                stop(
                    tr("Device permission was denied. Review microphone or camera access in system settings."));
                return false;
            }
            const auto generation = barrier;
            report(tr("Waiting for device permission..."));
            deadline.start(120000);
            qApp->requestPermission(permission, this, [this, generation](const QPermission &result) {
                if (phase != Phase::permission || barrier != generation)
                    return;
                if (result.status() == Qt::PermissionStatus::Granted)
                    requestDevices();
                else
                    stop(tr("Device permission was denied."));
            });
            return false;
        };
        if (!request(QMicrophonePermission{}) || (withVideo && !request(QCameraPermission{})))
            return;
#endif
        startDevices();
    }
    void startDevices() {
        if (!allowed() || phase != Phase::permission) {
            stop(tr("Call authorization changed."));
            return;
        }
        const auto inputDevice = onyx_media::chooseDevice(QMediaDevices::audioInputs(),
                                                          microphoneId,
                                                          QMediaDevices::defaultAudioInput());
        const auto outputDevice = onyx_media::chooseDevice(QMediaDevices::audioOutputs(),
                                                           speakerId,
                                                           QMediaDevices::defaultAudioOutput());
        if (inputDevice.isNull() || outputDevice.isNull()) {
            stop(inputDevice.isNull() ? tr("The selected microphone is not available.")
                                      : tr("The selected speaker is not available."));
            return;
        }
        inputFormat = onyx_media::deviceFormat(inputDevice);
        outputFormat = onyx_media::deviceFormat(outputDevice);
        if (!inputFormat.isValid() || !outputFormat.isValid()) {
            stop(tr("A microphone and a speaker with a supported PCM format are required."));
            return;
        }
        const auto cameraDevice =
            withVideo ? onyx_media::chooseDevice(QMediaDevices::videoInputs(), cameraId,
                                                 QMediaDevices::defaultVideoInput())
                      : QCameraDevice{};
        if (withVideo && cameraDevice.isNull()) {
            stop(!cameraId.isEmpty() ? tr("The selected camera is not available.")
                                             : tr("No camera is available."));
            return;
        }
        if (!udp.bind(endpoint.protocol() == QAbstractSocket::IPv6Protocol ? QHostAddress::AnyIPv6
                                                                           : QHostAddress::AnyIPv4,
                      0)) {
            stop(tr("Could not open the UDP media socket."));
            return;
        }
        inputBlocks.reset(inputFormat.sampleRate());
        outputBlocks.reset(outputFormat.sampleRate());
        mic = std::make_unique<QAudioSource>(inputDevice, inputFormat);
        speaker = std::make_unique<QAudioSink>(outputDevice, outputFormat);
        mic->setBufferSize(inputFormat.bytesForDuration(80000));
        speaker->setBufferSize(outputFormat.bytesForDuration(80000));
        output = speaker->start();
        auto *input = mic->start();
        const auto generation = barrier;
        auto monitor = [this, generation](QAudio::State state) {
            if (generation != barrier || phase != Phase::live || state != QAudio::StoppedState)
                return;
            stop(tr("Audio input or output stopped. Check the system devices and rejoin the call."));
        };
        connect(mic.get(), &QAudioSource::stateChanged, this, monitor, Qt::QueuedConnection);
        connect(speaker.get(), &QAudioSink::stateChanged, this, monitor, Qt::QueuedConnection);
        if (!input || !output) {
            stop(tr("Microphone or speaker access failed. Check system device permissions."));
            return;
        }
        phase = Phase::live;
        clock.start();
        deadline.stop();
        mixer.start(20);
        report(withVideo ? tr("Microphone and camera live in %1").arg(room)
                         : tr("Microphone live in %1").arg(room));
        connect(input, &QIODevice::readyRead, this, [this, input, generation] {
            if (generation != barrier)
                return;
            while (phase == Phase::live) {
                const auto target = inputBlocks.next() * inputFormat.bytesPerFrame();
                if (!onyx_media::readCaptureBlock(*input, target, rawAudio))
                    break;
                const auto encoded = onyx_media::encodeVoice(onyx_media::captureBlock(rawAudio, inputFormat));
                inputBlocks.advance();
                rawAudio.clear();
                publish(Kind::voice, encoded);
            }
        });
        // Independently decodable silence lets the SFU learn our receive address immediately.
        publish(Kind::voice, QByteArray(onyx_media::audioBytes, 0));
        if (phase != Phase::live || !withVideo)
            return;
        camera = std::make_unique<QCamera>(cameraDevice);
        frames = std::make_unique<QVideoSink>();
        capture = std::make_unique<QMediaCaptureSession>();
        capture->setCamera(camera.get());
        capture->setVideoSink(frames.get());
        connect(frames.get(), &QVideoSink::videoFrameChanged, this,
                [this, generation](const QVideoFrame &frame) {
                    if (generation != barrier || phase != Phase::live || clock.elapsed() - lastVideo < 125)
                        return;
                    lastVideo = clock.elapsed();
                    publish(Kind::video, onyx_media::encodeVideo(frame.toImage()));
                });
        connect(
            camera.get(), &QCamera::errorOccurred, this,
            [this, generation](QCamera::Error, const QString &) {
                if (phase == Phase::live && barrier == generation)
                    stop(tr("Camera access failed. Check system camera permissions."));
            },
            Qt::QueuedConnection);
        camera->start();
    }

  public:
    void stop(const QString &reason) {
        phase = Phase::idle;
        const bool notify = std::exchange(joined, false);
        deadline.stop();
        mixer.stop();
        if (lookupId >= 0) {
            QHostInfo::abortHostLookup(lookupId);
            lookupId = -1;
        }
        if (mic)
            mic->stop();
        if (camera)
            camera->stop();
        if (speaker)
            speaker->reset();
        if (capture) {
            capture->setCamera(nullptr);
            capture->setVideoSink(nullptr);
        }
        // Qt can deliver read/error signals from inside a backend callback.
        // Stop synchronously, then destroy each backend after event dispatch.
        if (capture)
            capture.release()->deleteLater();
        if (frames)
            frames.release()->deleteLater();
        if (camera)
            camera.release()->deleteLater();
        if (mic)
            mic.release()->deleteLater();
        if (speaker)
            speaker.release()->deleteLater();
        output = nullptr;
        udp.close();
        onyx_media::wipe(outgoing);
        onyx_media::wipe(incoming);
        onyx_media::wipe(rawAudio);
        voices.clear();
        playout = {};
        sequence = 0;
        stream = 0;
        lastVideo = -250;
        if (onPicture)
            onPicture({});
        if (notify)
            command("LEAVE");
        if (!reason.isEmpty())
            report(reason);
        busy(false);
    }
    void receive(const ircv3::Message &m) {
        if (phase == Phase::idle || m.prefix != server.toStdString())
            return;
        const auto &p = m.parameters;
        if (phase == Phase::draining && m.command == "PONG" && !p.empty() &&
            p.back() == barrier.toStdString()) {
            joined = true;
            if (!signal("MEDIA JOIN " + room + " voice") ||
                (withVideo && !signal("MEDIA JOIN " + room + " video"))) {
                stop(tr("Could not join the call."));
                return;
            }
            negotiate(false);
            return;
        }
        std::string_view failure;
        if (m.command == "FAIL" && p.size() >= 2 && p[0] == "MEDIA") {
            failure = p[1];
        } else if (m.command == "NOTICE" && p.size() == 2 &&
                   QString::fromStdString(p[0]).compare(nick, Qt::CaseInsensitive) == 0) {
            // Onyx uses a targeted NOTICE when standard-replies is not negotiated.
            std::string_view notice = p[1];
            if (notice.starts_with("FAIL MEDIA ")) {
                notice.remove_prefix(11);
                const auto end = notice.find(": ");
                if (end != notice.npos)
                    failure = notice.substr(0, end);
            }
        }
        if (phase != Phase::draining && !failure.empty() && failure.size() <= 48 &&
            std::all_of(failure.begin(), failure.end(),
                        [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; })) {
            if (phase == Phase::answering && failure == "NO_OFFER")
                negotiate(true);
            else
                stop(tr("The server declined the call (%1).")
                         .arg(QString::fromLatin1(failure.data(), qsizetype(failure.size()))));
            return;
        }
        if (m.command != "EVENT" || p.size() < 4 ||
            QString::fromStdString(p[0]).compare(nick, Qt::CaseInsensitive) != 0 || p[1] != "MEDIA" ||
            QString::fromStdString(p[3]).compare(room, Qt::CaseInsensitive) != 0)
            return;
        const auto &action = p[2];
        if ((phase == Phase::offering && action == "OFFER-ACK") ||
            (phase == Phase::answering && action == "ANSWER-ACK")) {
            const auto agreed = token(p, "codecs=").split(',');
            if (!agreed.contains("cadencevox") || (withVideo && !agreed.contains("cadencevis"))) {
                stop(tr("The room profile does not support the requested call."));
                return;
            }
            phase = Phase::candidate;
        } else if (phase == Phase::candidate && action == "NATIVE") {
            bool ok;
            stream = token(p, "stream=").toUInt(&ok);
            if (!ok || !stream || token(p, "mac=") != "hmac-sha256-128" || !candidate(token(p, "candidate="))) {
                stop(tr("The server supplied an invalid native endpoint."));
                return;
            }
            phase = Phase::key;
        } else if (phase == Phase::key && action == "NATIVE-MACKEY") {
            auto master =
                QByteArray::fromBase64(token(p, "key=").toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
            if (token(p, "stream=").toUInt() != stream || master.size() != 32) {
                onyx_media::wipe(master);
                stop(tr("The server supplied invalid stream credentials."));
                return;
            }
            outgoing = onyx_media::frameKey(master, stream, true);
            incoming = onyx_media::frameKey(master, stream, false);
            onyx_media::wipe(master);
            resolveCandidate();
        }
    }
};
