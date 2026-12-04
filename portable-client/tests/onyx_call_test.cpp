// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../onyx_call_dialog.h"
#include <QBuffer>
#include <QComboBox>
#include <iostream>

#define CHECK(condition)                                                                                       \
    do {                                                                                                       \
        if (!(condition)) {                                                                                    \
            std::cerr << "Failure at line " << __LINE__ << '\n';                                               \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (false)

// The harness forwards verbatim TLS daemon replies and executes the commands
// emitted by the real dialog. Only the initial button press is authorized.
// The device boundary always rejects access, independent of incoming data.
static int signalPeer(const QString &nick) {
    bool authorized = true;
    OnyxCallDialog dialog(
        "#media", nick, "localhost", "localhost", QHostAddress::LocalHost,
        [&](QString command) {
            std::cout << command.toStdString() << '\n';
            return true;
        },
        [&] { return authorized; }, nullptr);
    dialog.findChild<QPushButton *>("joinVideo")->click();
    authorized = false;
    std::cout << "END" << std::endl;
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto msg = ircv3::parse(line);
        CHECK(msg);
        const auto &fields = msg->parameters;
        bool key = msg->command == "EVENT" && fields.size() >= 4 && fields[0] == nick.toStdString() &&
                   fields[1] == "MEDIA" && fields[2] == "NATIVE-MACKEY" && fields[3] == "#media";
        dialog.receive(*msg);
        if (key) {
            CHECK(dialog.findChild<QLabel *>("callStatus")->text() == "Call authorization changed.");
            std::cout << "PREPARED" << std::endl;
            return 0;
        }
        std::cout << "END" << std::endl;
    }
    return 1;
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    if (argc == 3 && std::string_view(argv[1]) == "--signal-peer")
        return signalPeer(QString::fromUtf8(argv[2]));
    using namespace onyx_media;
    class UnreportedInput final : public QBuffer {
    public:
        using QBuffer::QBuffer;
        qint64 bytesAvailable() const override { return 0; }
    };
    QByteArray inputBytes("ab"), block;
    UnreportedInput capture(&inputBytes);
    CHECK(capture.open(QIODevice::ReadOnly | QIODevice::Unbuffered));
    CHECK(!readCaptureBlock(capture, 4, block) && block == "ab");
    inputBytes += "cdef";
    CHECK(readCaptureBlock(capture, 4, block) && block == "abcd");
    block.clear();
    CHECK(readCaptureBlock(capture, 2, block) && block == "ef");
    block.clear();
    CHECK(!readCaptureBlock(capture, 2, block) && block.isEmpty());
    const auto inputs = QMediaDevices::audioInputs();
    const auto fallback = QMediaDevices::defaultAudioInput();
    CHECK(chooseDevice(inputs, {}, fallback) == fallback);
    CHECK(chooseDevice(inputs, "comic-chat-missing-device", fallback).isNull());
    for (const auto &device : inputs)
        CHECK(chooseDevice(inputs, device.id(), fallback) == device);
    AudioBlocks blocks;
    blocks.reset(11025);
    int samples = 0;
    for (int i = 0; i < 50; ++i) {
        samples += blocks.next();
        blocks.advance();
    }
    CHECK(samples == 11025);
    for (auto format : {QAudioFormat::Float, QAudioFormat::Int16, QAudioFormat::Int32, QAudioFormat::UInt8}) {
        QAudioFormat stereo;
        stereo.setSampleRate(44100);
        stereo.setChannelCount(2);
        stereo.setSampleFormat(format);
        std::array<qint16, audioSamples> level;
        level.fill(8192);
        const auto native = speakerBlock(level, stereo, 882);
        CHECK(native.size() == 882 * stereo.bytesPerFrame());
        auto wire = captureBlock(native, stereo);
        CHECK(wire.size() == 1920);
        qint16 last;
        std::memcpy(&last, wire.constData() + wire.size() - 2, 2);
        if (std::abs(last - 8192) >= 150)
            std::cerr << "Device format " << int(format) << " yielded " << last << char(10);
        CHECK(std::abs(last - 8192) < 150);
    }
    QStringList sent;
    bool authorized = true;
    OnyxCallDialog dialog(
        "#room", "alice", "server", "localhost", QHostAddress::LocalHost,
        [&](QString line) {
            sent.push_back(line);
            return true;
        },
        [&] { return authorized; }, nullptr);
    auto *video = dialog.findChild<QPushButton *>("joinVideo");
    auto *leave = dialog.findChild<QPushButton *>("leaveCall");
    CHECK(video && leave);
    auto *microphone = dialog.findChild<QComboBox *>("callMicrophone");
    auto *speaker = dialog.findChild<QComboBox *>("callSpeaker");
    auto *camera = dialog.findChild<QComboBox *>("callCamera");
    CHECK(microphone && speaker && camera);
    CHECK(microphone->count() == inputs.size() + 1 && microphone->itemData(0).toByteArray().isEmpty());
    CHECK(speaker->count() == QMediaDevices::audioOutputs().size() + 1);
    CHECK(camera->count() == QMediaDevices::videoInputs().size() + 1);
    for (int i = 1; i < microphone->count(); ++i)
        CHECK(microphone->itemData(i).toByteArray() == inputs[i - 1].id());
    CHECK(microphone->isEnabled() && speaker->isEnabled() && camera->isEnabled());
    auto receive = [&](QString l) {
        const auto m = ircv3::parse(l.toStdString());
        if (m)
            dialog.receive(*m);
    };
    video->click();
    CHECK(!microphone->isEnabled() && !speaker->isEnabled() && !camera->isEnabled());
    CHECK(sent.size() == 1 && sent.last().startsWith("PING :"));
    const auto token = sent.first().mid(6);
    receive(":other PONG server :" + token);
    CHECK(sent.size() == 1);
    receive(":server PONG server :" + token);
    CHECK(sent.size() == 4 && sent[1] == "MEDIA JOIN #room voice" && sent[2] == "MEDIA JOIN #room video" &&
          sent[3] == "MEDIA ANSWER #room cadencevox,cadencevis");
    receive(":server NOTICE bob :FAIL MEDIA NO_OFFER: No active call profile; send MEDIA OFFER first");
    CHECK(sent.last() == "MEDIA ANSWER #room cadencevox,cadencevis");
    receive(":server NOTICE alice :FAIL MEDIA NO_OFFER: No active call profile; send MEDIA OFFER first");
    CHECK(sent.last() == "MEDIA OFFER #room cadencevox,cadencevis");
    receive(":server EVENT alice MEDIA OFFER-ACK #room codecs=cadencevox,cadencevis fec=none");
    receive(":server EVENT other MEDIA NATIVE #room candidate=127.0.0.1:15 stream=4 mac=wrong");
    CHECK(leave->isEnabled());
    receive(":server EVENT alice MEDIA NATIVE #room candidate=127.0.0.1:15 stream=4 mac=wrong");
    CHECK(!leave->isEnabled() && sent.last() == "MEDIA LEAVE #room");
    CHECK(microphone->isEnabled() && speaker->isEnabled() && camera->isEnabled());
    video->click();
    const auto fresh = sent.last().mid(6);
    CHECK(token != fresh);
    receive(":server PONG server :" + token);
    CHECK(sent.last().startsWith("PING :"));
    authorized = false;
    dialog.reject();
    CHECK(!video->isEnabled());
    // Enumerate only. The test never opens or starts any system capture device.
    std::cout << "Media devices visible: " << QMediaDevices::audioInputs().size() << " audio inputs, "
              << QMediaDevices::audioOutputs().size() << " audio outputs, "
              << QMediaDevices::videoInputs().size() << " cameras\n";
    return 0;
}
