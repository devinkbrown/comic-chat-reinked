// SPDX-License-Identifier: MIT
#include "media_wss.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <chrono>
#include <cstdio>
#include <thread>

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  if (argc < 3 || argc > 4)
    return 2;
  const QByteArray mode = argc == 4 ? argv[3] : "daemon";
  MediaWss w;
  QDeadlineTimer deadline(15000);
  auto password = qgetenv("ONYX_FIXTURE_PASSWORD");
  if (!w.connectAuthenticated(QString::fromUtf8(argv[1]),
                              QByteArray(argv[2]).toUShort(), "TransportAlice",
                              "alice", password, deadline)) {
    std::fprintf(stderr, "WSS registration: %s\n", qPrintable(w.error()));
    return 1;
  }
  MediaWss::Message m;
  if (mode == "cancel" || mode == "cancel-write") {
    QElapsedTimer timer;
    timer.start();
    std::thread stop([&w] {
      std::this_thread::sleep_for(std::chrono::milliseconds(60));
      w.requestCancel();
    });
    bool delivered;
    if (mode == "cancel-write") {
      const MediaWss::Message sample{true, QByteArray(4 * 1024 * 1024, 'w')};
      delivered = w.send(sample, deadline);
    } else {
      delivered = w.receive(m, deadline);
    }
    stop.join();
    return !delivered && w.error() == "Stopped or timed out" &&
                   timer.elapsed() < 2000
               ? 0
               : 1;
  }
  if (mode == "reject")
    return !w.receive(m, deadline) && !w.error().isEmpty() && m.bytes.isEmpty()
               ? 0
               : 1;
  if (mode == "limit") {
    const bool received = w.receive(m, deadline) && m.binary &&
                          m.bytes.size() == 4 * 1024 * 1024 &&
                          m.bytes.count('x') == m.bytes.size();
    return received && w.send({false, "LIMIT OK"}, deadline) &&
                   w.close(deadline)
               ? 0
               : 1;
  }
  if (mode == "fragment") {
    if (!w.receive(m, deadline) || m.binary ||
        m.bytes != ":server NOTICE TransportAlice :batched")
      return 1;
    if (!w.receive(m, deadline) || !m.binary ||
        m.bytes != QByteArray(65537, 'x') || !w.send(m, deadline) ||
        !w.close(deadline))
      return 1;
    return 0;
  }
  if (!w.send({false, "PING :transport-proof"}, deadline))
    return 1;
  while (w.receive(m, deadline))
    if (!m.binary && m.bytes.contains(" PONG ") &&
        m.bytes.contains("transport-proof")) {
      if (!w.close(deadline)) {
        std::fprintf(stderr, "Close: %s\n", qPrintable(w.error()));
        return 1;
      }
      return 0;
    }
  std::fprintf(stderr, "WSS echo: %s\n", qPrintable(w.error()));
  return 1;
}
