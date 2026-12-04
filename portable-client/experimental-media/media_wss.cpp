// SPDX-License-Identifier: MIT
#include "media_wss.h"
#include "../ircv3.h"
#include <QCryptographicHash>
#include <QEventLoop>
#include <QHash>
#include <QHostAddress>
#include <QRandomGenerator>
#include <QTimer>
#include <QUrl>
#include <QtEndian>
#include <algorithm>
#include <cstring>

namespace {
constexpr qsizetype maxMessage = 4 * 1024 * 1024;
constexpr qsizetype chunk = 16384;
constexpr char protocol[] = "onyx.irc-media.v1";
QByteArray randomBytes(int count) {
  QByteArray bytes(count, Qt::Uninitialized);
  for (int i = 0; i < count; i += 4) {
    auto word = QRandomGenerator::system()->generate();
    std::memcpy(bytes.data() + i, &word, std::min(4, count - i));
  }
  return bytes;
}
bool token(QByteArrayView s) {
  if (s.empty() || s.size() > 32)
    return false;
  for (char c : s)
    if (!(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z') &&
        !(c >= '0' && c <= '9') && c != '_' && c != '-')
      return false;
  return true;
}
bool serverPrefix(const QByteArray &prefix) {
  if (prefix.isEmpty() || prefix.size() > 253)
    return false;
  for (const auto c : prefix)
    if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
        !(c >= '0' && c <= '9') && c != '.' && c != '-')
      return false;
  return true;
}
QByteArray param(const ircv3::Message &message, size_t i) {
  return i < message.parameters.size()
             ? QByteArray::fromStdString(message.parameters[i])
             : QByteArray{};
}
bool selfPrefix(const QByteArray &prefix, const QByteArray &nick) {
  const auto bang = prefix.indexOf('!'), at = prefix.indexOf('@');
  return bang == nick.size() &&
         prefix.first(bang).compare(nick, Qt::CaseInsensitive) == 0 &&
         at > bang + 1 && at + 1 < prefix.size() &&
         prefix.lastIndexOf('!') == bang && prefix.lastIndexOf('@') == at;
}
bool boundLogin(const ircv3::Message &m, const QByteArray &nick,
                const QByteArray &account) {
  const auto identity = param(m, 1);
  return param(m, 0) == nick && param(m, 2) == account &&
         (identity == nick || selfPrefix(identity, nick));
}
bool revoked(const ircv3::Message &m, const QByteArray &server,
             const QByteArray &nick, const QByteArray &account) {
  const auto prefix = QByteArray::fromStdString(m.prefix);
  const auto cmd = QByteArray::fromStdString(m.command).toUpper();
  if (selfPrefix(prefix, nick) &&
      (cmd == "NICK" || cmd == "QUIT" ||
       (cmd == "ACCOUNT" && param(m, 0) != account)))
    return true;
  if (server.isEmpty() || prefix != server)
    return false;
  const auto target = param(m, 0);
  if (target == nick) {
    if (cmd == "901" || cmd == "902" ||
        (cmd == "900" && !boundLogin(m, nick, account)))
      return true;
    if (cmd == "NOTICE" && param(m, 1).startsWith("You are now identified as "))
      return true;
  }
  if (cmd != "CAP" || (target != "*" && target != nick) ||
      m.parameters.size() < 3)
    return false;
  const auto op = param(m, 1).toUpper();
  for (const auto &cap : param(m, m.parameters.size() - 1).split(' ')) {
    if (op == "DEL" && (cap == "sasl" || cap == "account-notify"))
      return true;
    if (op == "ACK" && (cap == "-sasl" || cap == "-account-notify"))
      return true;
  }
  return false;
}
bool upgrade(const QByteArray &header, const QByteArray &key) {
  const auto lines = header.split('\n');
  for (const auto &line : lines) {
    if (!line.endsWith('\r'))
      return false;
    for (char c : QByteArrayView(line).chopped(1)) {
      const auto byte = static_cast<unsigned char>(c);
      if ((byte < 0x20 && c != '\t') || byte == 0x7f)
        return false;
    }
  }
  const auto status = lines.first();
  if (!status.startsWith("HTTP/1.1 101 ") || !status.endsWith('\r'))
    return false;
  QHash<QByteArray, QByteArray> fields;
  for (const auto &line : lines.sliced(1)) {
    const auto colon = line.indexOf(':');
    if (!line.endsWith('\r') || colon < 1)
      return false;
    const auto name = line.left(colon).toLower();
    for (char c : name)
      if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
        return false;
    if (fields.contains(name))
      return false;
    fields.insert(name, line.mid(colon + 1).trimmed());
  }
  auto connection = fields.value("connection").toLower().split(',');
  bool hasUpgrade = false;
  for (const auto &part : connection)
    hasUpgrade |= part.trimmed() == "upgrade";
  const auto accept =
      QCryptographicHash::hash(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11",
                               QCryptographicHash::Sha1)
          .toBase64();
  return hasUpgrade && fields.value("upgrade").toLower() == "websocket" &&
         fields.value("sec-websocket-accept") == accept &&
         fields.value("sec-websocket-protocol") == protocol &&
         !fields.contains("sec-websocket-extensions") &&
         !fields.contains("transfer-encoding") &&
         !fields.contains("content-length");
}
void wipe(QByteArray &v) {
  volatile char *p = v.data();
  for (qsizetype i = 0; i < v.size(); ++i)
    p[i] = 0;
  v.clear();
}
} // namespace
bool MediaWss::fail(const char *reason) {
  if (failure.isEmpty())
    failure = QString::fromLatin1(reason);
  authenticated = false;
  socket.abort();
  tls.reset();
  wipe(input);
  wipe(afterWelcome);
  return false;
}
bool MediaWss::active(QDeadlineTimer d) {
  return (!cancelled.load() && !d.hasExpired() && failure.isEmpty()) ||
         fail("Stopped or timed out");
}
bool MediaWss::writeWire(QByteArrayView bytes, QDeadlineTimer d) {
  while (!bytes.empty() || socket.bytesToWrite()) {
    if (!active(d))
      return false;
    if (!bytes.empty()) {
      const auto n = socket.write(bytes.data(), std::min(bytes.size(), chunk));
      if (n <= 0)
        return fail("TCP write failed");
      bytes = bytes.sliced(n);
    }
    while (socket.bytesToWrite()) {
      if (!active(d))
        return false;
      if (!socket.waitForBytesWritten(25) &&
          socket.error() != QAbstractSocket::SocketTimeoutError)
        return fail("TCP flush failed");
    }
  }
  return true;
}
bool MediaWss::process(ArmorSession::Result r, QDeadlineTimer d) {
  if (!r.error.isEmpty())
    return fail("ArmorTLS verification or record processing failed");
  if (!writeWire(r.wire, d))
    return false;
  if (r.peerClosed)
    peerClosed = true;
  input.append(r.plain);
  return true;
}
bool MediaWss::pull(QDeadlineTimer d, bool *ready) {
  while (!socket.bytesAvailable()) {
    if (!active(d) || peerClosed ||
        socket.state() != QAbstractSocket::ConnectedState)
      return fail("Transport closed");
    if (!socket.waitForReadyRead(25) &&
        socket.error() != QAbstractSocket::SocketTimeoutError)
      return fail("TCP read failed");
  }
  if (!active(d))
    return false;
  auto r = tls.receive(socket.read(chunk));
  if (ready)
    *ready = r.ready;
  return process(std::move(r), d);
}
bool MediaWss::writePlain(QByteArrayView bytes, QDeadlineTimer d) {
  while (!bytes.empty()) {
    if (!active(d))
      return false;
    auto part = bytes.first(std::min(bytes.size(), chunk));
    if (!process(tls.send(part), d))
      return false;
    bytes = bytes.sliced(part.size());
  }
  return true;
}
bool MediaWss::take(qsizetype length, QByteArray &out, QDeadlineTimer d) {
  while (length) {
    if (!active(d))
      return false;
    if (input.isEmpty()) {
      if (!pull(d))
        return false;
      continue;
    }
    auto n = std::min(length, input.size());
    out.append(input.constData(), n);
    input.remove(0, n);
    length -= n;
  }
  return true;
}
bool MediaWss::frame(int opcode, QByteArrayView data, QDeadlineTimer d) {
  QByteArray prefix(1, char(0x80 | opcode));
  if (data.size() < 126)
    prefix.append(char(128 + data.size()));
  else if (data.size() <= 65535) {
    prefix.append(char(254));
    auto n = qToBigEndian(quint16(data.size()));
    prefix.append(reinterpret_cast<char *>(&n), 2);
  } else {
    prefix.append(char(255));
    auto n = qToBigEndian(quint64(data.size()));
    prefix.append(reinterpret_cast<char *>(&n), 8);
  }
  auto mask = randomBytes(4);
  prefix += mask;
  if (!writePlain(prefix, d))
    return false;
  for (qsizetype pos = 0; pos < data.size();) {
    auto part =
        data.sliced(pos, std::min(chunk, data.size() - pos)).toByteArray();
    for (qsizetype i = 0; i < part.size(); ++i)
      part[i] ^= mask[(pos + i) % 4];
    const bool ok = writePlain(part, d);
    pos += part.size();
    wipe(part);
    if (!ok)
      return false;
  }
  return active(d);
}
bool MediaWss::next(Message &out, QDeadlineTimer d, qsizetype messageLimit,
                    bool registration) {
  QByteArray message;
  int kind = 0;
  for (;;) {
    QByteArray h;
    if (!take(2, h, d))
      return false;
    const auto a = quint8(h[0]), b = quint8(h[1]);
    const int op = a & 15;
    const bool fin = (a & 128) != 0;
    quint64 length = b & 127;
    if ((a & 112) || (b & 128) ||
        (op != 0 && op != 1 && op != 2 && op != 8 && op != 9 && op != 10) ||
        (op >= 8 && (!fin || length > 125)) ||
        (op < 8 && ((kind == 0) == (op == 0))))
      return fail("Invalid WebSocket frame");
    if (length >= 126) {
      const bool wide = length == 127;
      QByteArray size;
      if (!take(wide ? 8 : 2, size, d))
        return false;
      length = wide ? qFromBigEndian<quint64>(size.constData())
                    : qFromBigEndian<quint16>(size.constData());
      if (length < (wide ? 65536u : 126u))
        return fail("Noncanonical frame length");
    }
    if (op >= 8) {
      QByteArray control;
      if (!take(qsizetype(length), control, d))
        return false;
      if (op == 9 && !closing && !frame(10, control, d))
        return false;
      if (op == 8) {
        if (control.size() == 1)
          return fail("Invalid close frame");
        if (control.size() >= 2) {
          auto code = qFromBigEndian<quint16>(control.constData());
          if (code < 1000 || (code >= 1016 && code < 3000) || code >= 5000 ||
              code == 1004 || code == 1005 || code == 1006 || code == 1015 ||
              !QByteArrayView(control).sliced(2).isValidUtf8())
            return fail("Invalid close payload");
        }
        if (!closing && !frame(8, control, d))
          return false;
        closing = true;
        // The authenticated peer Close completes the WebSocket exchange.
        // Onyx can close TCP immediately after sending it.
        authenticated = false;
        const auto shutdown = tls.close();
        if (socket.state() == QAbstractSocket::ConnectedState &&
            shutdown.error.isEmpty())
          socket.write(shutdown.wire);
        socket.disconnectFromHost();
        return false;
      }
      continue;
    }
    if (op)
      kind = op;
    if (registration && kind==2)
      return fail("Unexpected binary registration message");
    if (length > quint64(messageLimit - message.size()))
      return fail("Message exceeds limit");
    if (!take(qsizetype(length), message, d))
      return false;
    if (fin) {
      if (kind == 1 && !message.isValidUtf8())
        return fail("Invalid UTF-8");
      if (!active(d))
        return false;
      out = {kind == 2, std::move(message)};
      return true;
    }
  }
}
bool MediaWss::receive(Message &out, QDeadlineTimer d) {
  out = {};
  if (!authenticated || !active(d))
    return false;
  if (!afterWelcome.isEmpty()) {
    out.bytes.swap(afterWelcome);
    return true;
  }
  return next(out, d, maxMessage);
}
bool MediaWss::send(const Message &m, QDeadlineTimer d) {
  return authenticated && m.bytes.size() <= maxMessage &&
         (m.binary || m.bytes.isValidUtf8()) &&
         frame(m.binary ? 2 : 1, m.bytes, d);
}
bool MediaWss::close(QDeadlineTimer d) {
  if (!authenticated || !frame(8, QByteArray::fromHex("03e8"), d))
    return false;
  closing = true;
  Message discard;
  while (next(discard, d, maxMessage)) {
  }
  return !authenticated && failure.isEmpty();
}
bool MediaWss::connectAuthenticated(const QString &host, quint16 port,
                                    const QByteArray &nick,
                                    const QByteArray &account,
                                    QByteArrayView password, QDeadlineTimer d) {
  if (started || !active(d))
    return false;
  started = true;
  if (!port || !token(nick) || !token(account) || password.empty() ||
      password.size() > 250 || password.contains('\0'))
    return fail("Invalid authentication parameters");
  QHostAddress ip;
  QByteArray authority = QUrl::toAce(host);
  if (ip.setAddress(host)) {
    if (!ip.scopeId().isEmpty())
      return fail("Scoped address unsupported");
    authority = ip.toString().toLatin1();
    if (ip.protocol() == QAbstractSocket::IPv6Protocol)
      authority = '[' + authority + ']';
  } else {
    if (authority.isEmpty() || authority.size() > 253)
      return fail("Invalid hostname");
    for (char c : authority)
      if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '-'))
        return fail("Invalid hostname");
  }
  socket.setReadBufferSize(64 * 1024);
  socket.connectToHost(host, port);
  // A timed waitForConnected may abort an in-progress lookup. Drive the Qt
  // event dispatcher in this dedicated worker thread until connected or
  // cancelled.
  while (socket.state() != QAbstractSocket::ConnectedState) {
    if (!active(d) || socket.state() == QAbstractSocket::UnconnectedState)
      return fail("TCP connection failed");
    QEventLoop loop;
    QTimer::singleShot(20, &loop, &QEventLoop::quit);
    QObject::connect(&socket, &QTcpSocket::connected, &loop, &QEventLoop::quit);
    loop.exec();
  }
  auto first = tls.start(host);
  bool ready = first.ready;
  if (!process(std::move(first), d))
    return false;
  while (!ready)
    if (!pull(d, &ready))
      return false;
  auto key = randomBytes(16).toBase64();
  auto request = "GET / HTTP/1.1\r\nHost: " + authority + ':' +
                 QByteArray::number(port) +
                 "\r\nUpgrade: websocket\r\nConnection: "
                 "Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " +
                 key + "\r\nSec-WebSocket-Protocol: " + protocol + "\r\n\r\n";
  if (!writePlain(request, d))
    return false;
  qsizetype end;
  while ((end = input.indexOf("\r\n\r\n")) < 0) {
    if (input.size() > 8192)
      return fail("Upgrade headers exceed limit");
    if (!pull(d))
      return false;
  }
  if (end > 8192 || !upgrade(input.left(end + 1), key))
    return fail("Invalid upgrade response");
  input.remove(0, end + 4);
  if (!frame(1, "CAP LS 302", d))
    return false;
  enum Phase { Listing, Requesting, Challenge, Account, Success, Welcome };
  Phase phase = Listing;
  QByteArray server;
  bool plainOffered = false, accountNotifyOffered = false;
  for (int messages = 0; messages < 128; ++messages) {
    Message m{};
    if (!next(m, d, 16384, true))
      return false;
    auto lines = m.bytes.split('\n');
    for (qsizetype i = 0; i < lines.size(); ++i) {
      auto line = lines[i];
      if (line.endsWith('\r'))
        line.chop(1);
      if (line.contains('\r') || line.contains('\0'))
        return fail("Invalid IRC line");
      if (line.isEmpty())
        continue;
      const auto parsed = ircv3::parse({line.constData(), size_t(line.size())});
      if (!parsed)
        return fail("Invalid registration line");
      const auto &m = *parsed;
      const auto cmd = QByteArray::fromStdString(m.command).toUpper();
      const auto prefix = QByteArray::fromStdString(m.prefix);
      const auto target = param(m, 0);
      if (revoked(m, server, nick, account))
        return fail("Registration owner or capability changed");
      // Tagged notices can revoke a grant. Only direct registration replies can
      // advance it.
      if (!m.tags.empty())
        continue;
      if (cmd == "PING" && m.parameters.size() == 1) {
        if (!frame(1, "PONG :" + target, d))
          return false;
        continue;
      }
      if (cmd == "ERROR" || cmd == "FAIL" || cmd == "904" || cmd == "905" ||
          cmd == "906" || cmd == "907")
        return fail("IRC authentication rejected");
      if (!server.isEmpty() && prefix == server && target == nick &&
          ((cmd == "001" && phase != Welcome) ||
           (cmd == "900" && phase != Account) ||
           (cmd == "903" && phase != Success)))
        return fail("Unexpected registration identity sequence");
      if (phase == Listing && cmd == "CAP" && param(m, 1) == "LS" &&
          (target == "*" || target == nick)) {
        if (!serverPrefix(prefix) || (!server.isEmpty() && prefix != server))
          return fail("Invalid capability origin");
        server = prefix;
        const bool more = m.parameters.size() == 4 && param(m, 2) == "*";
        if (!more && m.parameters.size() != 3)
          return fail("Invalid capability list");
        for (const auto &cap : param(m, m.parameters.size() - 1).split(' ')) {
          if (cap == "sasl" || (cap.startsWith("sasl=") &&
                                cap.mid(5).split(',').contains("PLAIN")))
            plainOffered = true;
          if (cap == "account-notify")
            accountNotifyOffered = true;
        }
        if (more)
          continue;
        if (!plainOffered || !accountNotifyOffered)
          return fail("Missing required capability");
        if (!frame(1, "CAP REQ :sasl account-notify", d))
          return false;
        phase = Requesting;
      } else if (phase == Requesting && prefix == server && cmd == "CAP" &&
                 param(m, 1) == "ACK" && (target == "*" || target == nick) &&
                 m.parameters.size() == 3) {
        auto caps = param(m, 2).split(' ');
        caps.removeAll(QByteArray());
        if (caps.size() != 2 || !caps.contains("sasl") ||
            !caps.contains("account-notify"))
          return fail("Missing required capability");
        if (!frame(1, "NICK " + nick, d) ||
            !frame(1, "USER fixture 0 * :Media transport", d) ||
            !frame(1, "AUTHENTICATE PLAIN", d))
          return false;
        phase = Challenge;
      } else if (phase == Challenge && (prefix.isEmpty() || prefix == server) &&
                 cmd == "AUTHENTICATE" && m.parameters.size() == 1 &&
                 target == "+") {
        QByteArray secret(1, '\0');
        secret += account;
        secret += '\0';
        secret.append(password.data(), password.size());
        auto encoded = secret.toBase64();
        wipe(secret);
        auto command = QByteArray("AUTHENTICATE ") + encoded;
        wipe(encoded);
        bool sent = frame(1, command, d);
        wipe(command);
        if (!sent)
          return false;
        phase = Account;
      } else if (phase == Account && prefix == server && cmd == "900" &&
                 boundLogin(m, nick, account)) {
        phase = Success;
      } else if (phase == Success && prefix == server && cmd == "903" &&
                 target == nick) {
        if (!frame(1, "CAP END", d))
          return false;
        phase = Welcome;
      } else if (phase == Welcome && prefix == server && cmd == "001" &&
                 target == nick) {
        for (auto pending : lines.sliced(i + 1)) {
          if (pending.endsWith('\r'))
            pending.chop(1);
          if (pending.isEmpty())
            continue;
          const auto control =
              ircv3::parse({pending.constData(), size_t(pending.size())});
          if (!control || revoked(*control, server, nick, account))
            return fail("Invalid welcome context");
        }
        afterWelcome = lines.sliced(i + 1).join('\n');
        authenticated = active(d);
        return authenticated;
      }
    }
  }
  return fail("Registration message budget exceeded");
}
