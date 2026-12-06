"""Exercise experimental Qt/ArmorTLS framing against a TLS fixture with disposable keys."""
import argparse
import base64
import hashlib
import os
from pathlib import Path
import socket
import ssl
import struct
import subprocess
import tempfile
import time


def exact(s, n):
    data = bytearray()
    while len(data) < n:
        chunk = s.recv(n - len(data))
        if not chunk:
            raise EOFError()
        data.extend(chunk)
    return bytes(data)


def receive(s):
    flags, size = exact(s, 2)
    assert flags & 128 and size & 128
    n = size & 127
    if n == 126:
        n = int.from_bytes(exact(s, 2), "big")
        assert n >= 126
    elif n == 127:
        n = int.from_bytes(exact(s, 8), "big")
        assert n >= 65536
    assert n <= 4 * 1024 * 1024
    mask = exact(s, 4)
    return flags & 15, bytes(c ^ mask[i % 4] for i, c in enumerate(exact(s, n)))


def frame(op, payload, final=True):
    n = len(payload)
    size = bytes([n]) if n < 126 else (b"\x7e" + struct.pack(">H", n) if n <= 65535 else
                                        b"\x7f" + struct.pack(">Q", n))
    return bytes([(128 if final else 0) | op]) + size + payload


def run(args, mode, bad=b""):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(args.cert, args.key)
    host = "127.0.0.2" if mode == "wrong-name" else "localhost"
    address = "127.0.0.2" if mode == "wrong-name" else "127.0.0.1"
    with socket.create_server((address, 0)) as listener:
        listener.settimeout(5)
        if mode=="cancel-write":
            listener.setsockopt(socket.SOL_SOCKET,socket.SO_RCVBUF,8192)
        env = {**os.environ, "COMIC_CHAT_CA_FILE": str(args.ca), "ONYX_FIXTURE_PASSWORD": "test"}
        proc = subprocess.Popen([args.probe, host, str(listener.getsockname()[1]), mode], env=env)
        try:
            raw, _ = listener.accept()
            if mode in ("wrong-name", "wrong-root"):
                with raw:
                    try:
                        with ctx.wrap_socket(raw, server_side=True) as s:
                            assert not s.recv(1), "Client wrote before verifying its peer"
                    except (ssl.SSLError, ConnectionError):
                        pass
                    assert proc.wait(4) == 1
                    return
            with raw, ctx.wrap_socket(raw, server_side=True) as s:
                s.settimeout(5)
                header = bytearray()
                while not header.endswith(b"\r\n\r\n"):
                    assert len(header) < 8192
                    header.extend(exact(s, 1))
                key = next(line.split(b": ", 1)[1] for line in header.splitlines()
                           if line.startswith(b"Sec-WebSocket-Key: "))
                accept = base64.b64encode(hashlib.sha1(key + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest())
                response = (b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: keep-alive, Upgrade\r\n"
                            b"Sec-WebSocket-Accept: " + accept + b"\r\nSec-WebSocket-Protocol: onyx.irc-media.v1\r\n\r\n")
                if mode == "bad-upgrade":
                    response = response.replace(accept, b"not-a-server-proof")
                elif mode == "bad-header-control":
                    response = response.replace(b"Connection: keep-alive", b"Connection: \x0bkeep-alive")
                elif mode == "bad-protocol":
                    response = response.replace(b"onyx.irc-media.v1", b"text.ircv3.net")
                elif mode=="bad-status":
                    response=response.replace(b" 101 ",b" 200 ")
                elif mode=="extension":
                    response=response[:-2]+b"Sec-WebSocket-Extensions: deflate\r\n\r\n"
                elif mode=="duplicate":
                    response=response[:-2]+b"Sec-WebSocket-Accept: "+accept+b"\r\n\r\n"
                for i in range(0, len(response), 7):
                    s.sendall(response[i:i+7])
                if mode in ("bad-upgrade", "bad-header-control", "bad-protocol","bad-status","extension","duplicate"):
                    assert proc.wait(4) == 1
                    return
                def expect(text):
                    assert receive(s) == (1, text)
                def line(text):
                    s.sendall(frame(1, text))
                expect(b"CAP LS 302")
                if mode in ("registration-limit","registration-binary"):
                    s.sendall(b"\x81\x7e\x40\x01" if mode=="registration-limit" else b"\x82\x01")
                    assert proc.wait(4)==1 and not s.recv(1)
                    return
                line(b":server CAP * LS * :sasl=PLAIN")
                line(b":server CAP * LS :account-notify")
                expect(b"CAP REQ :sasl account-notify")
                if mode=="wrong-cap-target":
                    line(b":server CAP SomeoneElse ACK :sasl account-notify\r\nERROR :finished")
                    assert proc.wait(4)==1 and not s.recv(1)
                    return
                line(b":server CAP * ACK :sasl account-notify")
                expect(b"NICK TransportAlice")
                expect(b"USER fixture 0 * :Media transport")
                expect(b"AUTHENTICATE PLAIN")
                if mode=="early-welcome":
                    line(b":server 001 TransportAlice :welcome")
                    assert proc.wait(4)==1 and not s.recv(1)
                    return
                line(b"AUTHENTICATE +")
                expect(b"AUTHENTICATE " + base64.b64encode(b"\0alice\0test"))
                registration = b":server 900 TransportAlice TransportAlice!user@local alice :logged in\r\n:server 903 TransportAlice :success"
                if mode in ("bad-account", "bad-nick", "bad-prefix","bad-mask"):
                    before, after = registration.split(b"\r\n")
                    replaced = {"bad-account": (b"local alice", b"local bob"),
                                "bad-mask": (b"TransportAlice!user@", b"Another!user@"),
                                "bad-nick": (b"TransportAlice", b"OtherNick"),
                                "bad-prefix": (b":server", b":other!user@host")}
                    line(before.replace(*replaced[mode]) + b"\r\n" + after + b"\r\nERROR :fixture complete")
                    assert proc.wait(4) == 1
                    assert not s.recv(1), "Client advanced registration with unbound identity"
                    return
                transitions={
                    "logout":b":server 901 TransportAlice TransportAlice :logged out",
                    "replaced":b":server 900 TransportAlice TransportAlice bob :replacement",
                    "self-account":b":TransportAlice!user@local ACCOUNT *",
                    "self-nick":b":TransportAlice!user@local NICK :NewNick",
                    "cap-loss":b"@batch=test :server CAP TransportAlice DEL :sasl",
                }
                if mode in transitions:
                    before,after=registration.split(b"\r\n")
                    line(b"\r\n".join((before,transitions[mode],after)))
                    assert proc.wait(4)==1 and not s.recv(1)
                    return
                line(registration)
                expect(b"CAP END")
                if mode=="welcome-logout":
                    line(b":server 001 TransportAlice :welcome\r\n"+transitions["logout"])
                    assert proc.wait(4)==1 and not s.recv(1)
                    return
                line(b":server 001 TransportAlice :welcome" +
                     (b"\r\n:server NOTICE TransportAlice :batched" if mode == "fragment" else b""))
                if mode == "fragment":
                    data = frame(2, b"x"*65536, False) + frame(9, b"ping") + frame(0, b"x")
                    for i in range(0, len(data), 1021):
                        s.sendall(data[i:i+1021])
                    assert receive(s) == (10, b"ping")
                    assert receive(s) == (2, b"x"*65537)
                    op, payload = receive(s)
                    assert op == 8
                    s.sendall(frame(8, payload))
                elif mode == "reject":
                    s.sendall(bad)
                elif mode == "limit":
                    half = b"x" * (2 * 1024 * 1024)
                    s.sendall(frame(2, half, False))
                    s.sendall(frame(0, half))
                    expect(b"LIMIT OK")
                    op, payload = receive(s)
                    assert op == 8
                    s.sendall(frame(8, payload))
                elif mode == "cancel":
                    time.sleep(.25)
                elif mode == "cancel-write":
                    # Confirm data arrived, then leave the small TCP window full.
                    assert exact(s, 2) == b"\x82\xff"
                    assert struct.unpack(">Q", exact(s, 8)) == (4 * 1024 * 1024,)
                    exact(s, 5)  # Four mask bytes and one payload byte.
                    assert proc.wait(4) == 0
                    return
                assert proc.wait(4) == 0
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.wait()


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("probe", "ca", "cert", "key"):
        p.add_argument("--"+name, type=Path, required=True)
    args = p.parse_args()
    run(args, "wrong-name")
    with tempfile.TemporaryDirectory() as tmp:
        trust = Path(tmp) / "unrelated-ca.pem"
        root = ssl.create_default_context().get_ca_certs(binary_form=True)[0]
        trust.write_text(ssl.DER_cert_to_PEM_cert(root), encoding="ascii")
        run(argparse.Namespace(**{**vars(args), "ca": trust}), "wrong-root")
    for mode in ("bad-upgrade", "bad-header-control", "bad-protocol","bad-status","extension","duplicate"):
        run(args, mode)
    for mode in ("bad-account", "bad-nick", "bad-prefix","bad-mask","wrong-cap-target",
                 "logout","replaced","self-account","self-nick","cap-loss","welcome-logout",
                 "registration-limit","registration-binary","early-welcome"):
        run(args, mode)
    run(args, "fragment")
    run(args, "cancel")
    run(args, "cancel-write")
    run(args, "limit")
    for bad in (b"\x82\x80", b"\x80\x00", b"\xc1\x00", b"\x82\x7e\x00\x01", b"\x09\x00",
                frame(1, b"\xff"), frame(8, b"x"), frame(8, b"\x03\xed"),
                b"\x82\x7f"+struct.pack(">Q", 4194305)):
        run(args, "reject", bad)
    run(args, "reject", frame(2, b"xx", False) + b"\x80\x7f" + struct.pack(">Q", 4194303))
    print("Verified fragmented echo, ping/pong, close, read/write cancellation, the 4 MiB boundary and ten invalid frames.")
    print("Verified multipart capability listing, target/identity binding and six registration ownership transitions.")
