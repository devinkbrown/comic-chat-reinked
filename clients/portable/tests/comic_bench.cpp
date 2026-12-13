// SPDX-License-Identifier: MIT
// 4K HiDPI comic page render benchmark: cold cache + 20 warm repaints,
// plus a SHA-256 pixel hash to confirm optimizations are pixel-identical.
#include "../comic_canvas.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QImage>
#include <QTimeZone>
#include <chrono>
#include <cstdio>

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    QWidget viewport;
    viewport.resize(1920, 1080);
    ComicCanvas canvas(&viewport);
    if (!canvas.artwork().ready()) {
        std::fprintf(stderr, "Artwork bundle could not be loaded.\n");
        return 1;
    }

    // Pick a deterministic title so the pixel hash is identical across runs.
    const QString wantedTitle = canvas.artwork().titles.front();
    do {
        canvas.beginChannel("Bolo");
    } while (canvas.documentTitle() != wantedTitle);

    const char* cast[] = {
        "Bolo", "Buck", "Anna", "Lynnea", "Armando",
        "Denise", "Cro", "Dan", "Ginger", "Susan",
        "Hugh", "Mike", "Pip", "Tiki", "Veronica",
    };
    for (int i = 1; i < 15; ++i) canvas.joinUser(cast[i]);
    canvas.setBackdrop("santorini");
    canvas.resize(1920, 1080);
    canvas.relayout();

    const char* lines[] = {
        "Hi!",
        "Look :)",
        "Really?!",
        "LOL!",
        "I will!",
        "Oh no :(",
        "Wait!!!",
        "See ya ;)",
        "You will?",
        "Whoa!",
        "Let us go.",
        "Nice!",
        "Hurry!",
        "Almost!",
        "Careful!",
    };

    const QDateTime fixedTime(QDate(2026, 12, 13), QTime(12, 0, 0), QTimeZone::utc());
    // Feed multi-character exchanges (say, whisper, think, reactions, actions)
    // to fill a busy 4K page with several characters per panel.
    int msgIndex = 0;
    for (int round = 0; round < 18; ++round) {
        const int base = (round * 5) % 15;
        for (int s = 0; s < 5; ++s) {
            const char* speaker = cast[(base + s) % 15];
            const char* line = lines[msgIndex % 15];
            if (s == 4 && round % 2 == 0) {
                canvas.addWireMessage(speaker, "(#G10:E11:M1) <Chr>", fixedTime);
            } else if (msgIndex % 13 == 4) {
                canvas.addWireMessage(speaker, std::string("(#M2) ") + line, fixedTime);
            } else if (msgIndex % 13 == 9) {
                canvas.addWireMessage(speaker, std::string("(#M3) ") + line, fixedTime);
            } else if (round % 7 == 6 && s == 0) {
                canvas.addWireMessage(speaker, "\001ACTION waves from the cliff\001", fixedTime);
            } else {
                canvas.addMessage(speaker, line, fixedTime);
            }
            ++msgIndex;
        }
    }
    canvas.resize(1920, std::max(1080, canvas.minimumHeight()));

    const QRegion area(0, 0, 1920, 1080);
    int visiblePanels = 0, visibleActors = 0;
    for (int i = 0; i < canvas.panelCount(); ++i) {
        if (canvas.panelRect(i).intersects(QRect(0, 0, 1920, 1080))) {
            ++visiblePanels;
            visibleActors += canvas.panelActorCount(i);
        }
    }

    auto hashImage = [](const QImage& im) {
        return QCryptographicHash::hash(
                   QByteArrayView(reinterpret_cast<const char*>(im.constBits()), im.sizeInBytes()),
                   QCryptographicHash::Sha256)
            .toHex();
    };

    const double benchDpr = qEnvironmentVariableIsSet("BENCH_DPR") ? qEnvironmentVariable("BENCH_DPR").toDouble() : 2.0;
    QImage page(qRound(1920 * benchDpr), qRound(1080 * benchDpr), QImage::Format_RGB32);
    page.setDevicePixelRatio(benchDpr);
    page.fill(Qt::white);

    // Phase 1: cold render (empty ClassicArt caches).
    const auto t0 = std::chrono::steady_clock::now();
    canvas.render(&page, QPoint(), area);
    const auto t1 = std::chrono::steady_clock::now();
    const double coldMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    const QByteArray coldHash = hashImage(page);

    // Phase 2: 20 warm repaints.
    constexpr int warmRuns = 20;
    const auto t2 = std::chrono::steady_clock::now();
    for (int i = 0; i < warmRuns; ++i) {
        canvas.render(&page, QPoint(), area);
    }
    const auto t3 = std::chrono::steady_clock::now();
    const double warmTotalMs = std::chrono::duration<double, std::milli>(t3 - t2).count();
    const double warmAvgMs = warmTotalMs / warmRuns;
    const QByteArray warmHash = hashImage(page);

    std::printf("page: %dx%d (dpr %.0f), panels: %d visible (%d total), actors: %d\n",
                page.width(), page.height(), page.devicePixelRatio(),
                visiblePanels, canvas.panelCount(), visibleActors);
    std::printf("cold: %.2f ms\n", coldMs);
    std::printf("warm: %.2f ms total (%d runs, %.2f ms/frame)\n", warmTotalMs, warmRuns, warmAvgMs);
    std::printf("sha256: %s\n", warmHash.constData());
    if (qEnvironmentVariableIsSet("BENCH_SAVE")) page.save(qEnvironmentVariable("BENCH_SAVE"));

    if (coldHash != warmHash) {
        std::fprintf(stderr, "ERROR: cold hash (%s) != warm hash (%s)\n",
                     coldHash.constData(), warmHash.constData());
        return 2;
    }
    return 0;
}
