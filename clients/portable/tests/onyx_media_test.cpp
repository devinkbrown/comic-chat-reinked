// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../onyx_media.h"
#include <cstdio>
#include <iostream>
#include <string>

using namespace onyx_media;
static QByteArray audioFixture() {
    std::array<qint16, audioSamples> samples;
    for (size_t i = 0; i < samples.size(); ++i) {
        const int tick = int(i % 96);
        samples[i] = qint16((tick < 48 ? tick : 95 - tick) * 500 - 11500);
    }
    return {reinterpret_cast<const char *>(samples.data()), qsizetype(sizeof(samples))};
}
static QImage videoFixture() {
    QImage original(width, height, QImage::Format_RGB32);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            original.setPixel(x, y, qRgb(x % 7 * 255 / 7, y % 7 * 255 / 7, (x + y) % 4 * 85));
    return original;
}
static bool matchesAudio(const QByteArray &decoded) {
    const auto original = audioFixture();
    if (decoded.size() != original.size())
        return false;
    // A frame begins at predictor zero. Check the recovered voice waveform
    // after that initial ramp using the independent 16-bit source fixture.
    for (qsizetype i = 32; i < audioSamples; ++i) {
        qint16 actual, expected;
        std::memcpy(&actual, decoded.constData() + 2 * i, 2);
        std::memcpy(&expected, original.constData() + 2 * i, 2);
        if (std::abs(int(actual) - expected) > 500)
            return false;
    }
    return true;
}
// In the daemon integration harness keys arrive on stdin, never on the command line.
static int fixture(std::string operation, std::string type) {
    std::string streamText, secret, data;
    if (!std::getline(std::cin, streamText) || !std::getline(std::cin, secret))
        return 1;
    bool ok = false;
    const auto stream = QByteArray::fromStdString(streamText).toUInt(&ok);
    auto master = QByteArray::fromBase64(QByteArray::fromStdString(secret));
    if (!ok || !stream || master.size() != 32)
        return 1;
    const Kind kind = type == "voice" ? Kind::voice : Kind::video;
    const auto payload = kind == Kind::voice ? encodeVoice(audioFixture()) : encodeVideo(videoFixture());
    const auto key = frameKey(master, stream, operation == "encode");
    if (operation == "encode") {
        std::cout << pack(stream, kind == Kind::voice ? 1 : 2, 0, kind, payload, key).toBase64().toStdString()
                  << '\n';
        return 0;
    }
    if (operation != "decode" || !std::getline(std::cin, data))
        return 1;
    auto frame = unpack(QByteArray::fromBase64(QByteArray::fromStdString(data)), key);
    if (!frame || frame->kind != kind || frame->payload != payload)
        return 1;
    return (kind == Kind::voice ? matchesAudio(decodeVoice(frame->payload))
                                : decodeVideo(frame->payload) == videoFixture())
               ? 0
               : 1;
}
#define CHECK(condition)                                                                                       \
    do {                                                                                                       \
        if (!(condition)) {                                                                                    \
            std::cerr << "Failed line " << __LINE__ << "\n";                                                   \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (false)
int main(int argc, char **argv) {
    if (argc == 3)
        return fixture(argv[1], argv[2]);
    const auto master = QByteArray(32, 42), c2s = frameKey(master, 7, true), s2c = frameKey(master, 7, false);
    CHECK(c2s.toHex() == "33557d760073aaa11cee70899af162b64ddcd1b3bbd2e76336a40b9409062299");
    CHECK(c2s != s2c && frameKey(master, 8, true) != c2s && frameKey(master, 0, true).isEmpty());
    auto audio = encodeVoice(audioFixture());
    CHECK(audio.size() == audioBytes && matchesAudio(decodeVoice(audio)));
    CHECK(!encodeVoice(audioFixture().mid(1)).size());
    auto picture = videoFixture();
    auto video = encodeVideo(picture);
    CHECK(!video.isEmpty() && decodeVideo(video) == picture);
    CHECK(encodeVideo(decodeVideo(video)) == video);
    CHECK(decodeVideo(QByteArray::fromHex("ffff00")).isNull());
    CHECK(decodeVideo(QByteArray::fromHex("000000")).isNull());
    auto packet = pack(7, 1, 17, Kind::voice, audio, s2c);
    CHECK(unpack(packet, s2c)->payload == audio);
    CHECK(!unpack(packet, c2s) && !unpack(packet + QByteArray(1, 0), s2c));
    for (qsizetype i : {qsizetype(0), qsizetype(4), qsizetype(23), packet.size() - 1}) {
        auto changed = packet;
        changed[i] ^= 1;
        CHECK(!unpack(changed, s2c));
    }
    PlayoutOrder order;
    CHECK(order.accept(1, 0xffffffff) && order.accept(1, 0) && !order.accept(1, 0) &&
          !order.accept(1, 0xffffffff));
    CHECK(order.accept(2, 0));
    return 0;
}
