// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "onyx_media.h"
#include <QAudioDevice>
#include <QAudioFormat>
#include <QIODevice>
#include <QList>
#include <algorithm>
#include <cmath>
#include <vector>

namespace onyx_media {
// Keep the wire profile fixed even when devices provide stereo, floating point,
// or a different rate. Preserve the remainder for non-integral 20-ms blocks.
class AudioBlocks {
    int rate = 0, remainder = 0;

public:
    void reset(int hz) {
        rate = hz;
        remainder = 0;
    }
    int next() const { return (rate + remainder) / 50; }
    void advance() { remainder = (rate + remainder) % 50; }
};

// PulseAudio can signal readyRead while the returned QIODevice reports zero
// bytesAvailable. Read until the block is full or the device has no more data.
inline bool readCaptureBlock(QIODevice &input, qsizetype target, QByteArray &block) {
    if (target <= 0 || block.size() > target)
        return false;
    while (block.size() < target) {
        const auto piece = input.read(target - block.size());
        if (piece.isEmpty())
            return false;
        block += piece;
    }
    return true;
}

// An empty id selects the system default. A non-empty id that is no longer
// present yields a null device, so the caller can refuse instead of silently
// opening a different microphone, speaker or camera.
template <class Device>
Device chooseDevice(const QList<Device> &available, const QByteArray &id, const Device &fallback) {
    if (id.isEmpty())
        return fallback;
    for (const auto &device : available)
        if (device.id() == id)
            return device;
    return {};
}

inline QAudioFormat deviceFormat(const QAudioDevice &device) {
    if (device.isNull())
        return {};
    QAudioFormat wire;
    wire.setChannelCount(1);
    wire.setSampleRate(48000);
    wire.setSampleFormat(QAudioFormat::Int16);
    if (device.isFormatSupported(wire))
        return wire;
    auto f = device.preferredFormat();
    if (!f.isValid() || f.sampleRate() < 8000 || f.sampleRate() > 192000 || f.channelCount() > 32 ||
        f.bytesPerSample() == 0)
        return {};
    return f;
}
inline QByteArray captureBlock(const QByteArray &deviceBytes, const QAudioFormat &f) {
    const int frames = int(deviceBytes.size() / f.bytesPerFrame());
    if (!frames)
        return {};
    std::vector<double> mono(frames);
    for (int i = 0; i < frames; ++i) {
        auto *p = deviceBytes.constData() + qsizetype(i) * f.bytesPerFrame();
        for (int ch = 0; ch < f.channelCount(); ++ch) {
            const auto *value = p + ch * f.bytesPerSample();
            const float sample = f.sampleFormat() == QAudioFormat::UInt8
                                     ? float(int(quint8(*value)) - 128) / 128.f
                                     : f.normalizedSampleValue(value);
            if (std::isfinite(sample))
                mono[i] += std::clamp(sample, -1.f, 1.f);
        }
        mono[i] /= f.channelCount();
    }
    std::array<qint16, audioSamples> result;
    for (qsizetype i = 0; i < audioSamples; ++i) {
        const double t = double(i) * frames / audioSamples;
        const int j = int(t);
        result[i] = qint16(std::lround(32767 * std::lerp(mono[j], mono[std::min(j + 1, frames - 1)], t - j)));
    }
    return {reinterpret_cast<const char *>(result.data()), qsizetype(sizeof(result))};
}
inline QByteArray speakerBlock(const std::array<qint16, audioSamples> &mono, const QAudioFormat &f,
                               int frames) {
    QByteArray result(qsizetype(frames) * f.bytesPerFrame(), Qt::Uninitialized);
    for (int i = 0; i < frames; ++i) {
        const double t = double(i) * audioSamples / frames;
        const size_t j = size_t(t);
        const auto sample = std::lerp(double(mono[j]), double(mono[std::min(j + 1, mono.size() - 1)]), t - j);
        auto *p = result.data() + qsizetype(i) * f.bytesPerFrame();
        auto write = [&](auto value) {
            for (int ch = 0; ch < f.channelCount(); ++ch)
                std::memcpy(p + ch * sizeof(value), &value, sizeof(value));
        };
        switch (f.sampleFormat()) {
        case QAudioFormat::Int16:
            write(qint16(std::lround(sample)));
            break;
        case QAudioFormat::Float:
            write(float(sample / 32768));
            break;
        case QAudioFormat::Int32:
            write(qint32(std::llround(sample * 65536)));
            break;
        case QAudioFormat::UInt8:
            write(quint8(std::clamp(int(std::lround(sample / 256)) + 128, 0, 255)));
            break;
        default:
            return {};
        }
    }
    return result;
}
} // namespace onyx_media
