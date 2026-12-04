// SPDX-License-Identifier: MIT
#pragma once
#include "../armor_session.h"
#include <QDeadlineTimer>
#include <QTcpSocket>
#include <atomic>

// Single-use, worker-thread confined. Only requestCancel may run on another
// thread. The caller joins the worker before destroying this object.
class MediaWss final {
public:
  struct Message {
    bool binary;
    QByteArray bytes;
  };
  bool connectAuthenticated(const QString &host, quint16 port,
                            const QByteArray &nick, const QByteArray &account,
                            QByteArrayView password, QDeadlineTimer deadline);
  bool send(const Message &message, QDeadlineTimer deadline);
  bool receive(Message &message, QDeadlineTimer deadline);
  bool close(QDeadlineTimer deadline);
  void requestCancel() noexcept { cancelled.store(true); }
  QString error() const { return failure; }

private:
  QTcpSocket socket;
  ArmorSession tls;
  QByteArray input;
  QByteArray afterWelcome;
  QString failure;
  std::atomic<bool> cancelled{false};
  bool started = false, authenticated = false, peerClosed = false,
       closing = false;
  bool fail(const char *reason);
  bool active(QDeadlineTimer deadline);
  bool writeWire(QByteArrayView data, QDeadlineTimer deadline);
  bool process(ArmorSession::Result result, QDeadlineTimer deadline);
  bool pull(QDeadlineTimer deadline, bool *ready = nullptr);
  bool writePlain(QByteArrayView data, QDeadlineTimer deadline);
  bool take(qsizetype length, QByteArray &out, QDeadlineTimer deadline);
  bool frame(int opcode, QByteArrayView data, QDeadlineTimer deadline);
  bool next(Message &out, QDeadlineTimer deadline, qsizetype messageLimit,
            bool registration = false);
};
