"""Drive the native MFC socket against a local OpenSSL server using public test credentials."""
import base64
import pathlib
import re
import socket
import ssl
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor


def room_policy(tls, revoke_pending):
    with tls.makefile("rb") as reader:
        def expect(*lines):
            for line in lines:
                assert reader.readline(1024) == line.encode() + b"\r\n", line

        def send(*lines):
            tls.sendall("".join(line+"\r\n" for line in lines).encode())

        query = "PROP {} SECURITY,encryption-policy"
        expect("CAP LS 302")
        send(":srv CAP * LS :onyx/e2ee")
        expect("CAP END")
        send(":srv 001 tester :welcome", ":tester!i@h JOIN #one", ":tester!i@h JOIN #two", "PING :check")
        expect("IRCX", "PONG :checked")
        send(":srv 800 tester 1 0 0 512 :OID=visible")
        expect(query.format("#one"), query.format("#two"))
        send(":srv 818 tester #one SECURITY :e2ee=required", ":srv 819 tester #one :End",
             ":srv 818 tester #two SECURITY :e2ee=optional", ":srv 819 tester #two :End", "PING :check")
        expect("PRIVMSG #two :second draft", "PONG :checked")
        send(":op!i@h PROP #two encryption-policy :required", "PING :check",
             ":op!i@h PROP #two encryption-policy :required",
             ":srv 818 tester #two SECURITY :e2ee=off", ":srv 819 tester #two :End", "PING :check")
        expect(query.format("#two"), "PONG :checked", query.format("#two"), "PONG :checked")
        send(":srv 818 tester #two SECURITY :e2ee=required", ":srv 819 tester #two :End",
             ":op!i@h PROP #one encryption-policy :off")
        expect(query.format("#one"))
        send(":srv 818 tester #one SECURITY :e2ee=off", ":srv 819 tester #one :End", "PING :check")
        expect("PRIVMSG #one :first draft", "DATA #one CCUDI1 :# Appears as bolo", "PONG :checked")
        if revoke_pending:
            send("PING :hold", ":op!i@h PROP #one encryption-policy :required")
            assert reader.readline(1024)==b"", "pending plaintext reached the server after revocation"
        else:
            send(":sender!i@h PRIVMSG #one :ONYXROOM1 secret-cipher", "PING :two")


def account_flow(tls, mode):
    with tls.makefile("rb") as wire:
        def expect(line):
            assert wire.readline(1024) == (line + "\r\n").encode(), "unexpected frame while waiting for " + line.split()[0]

        def send(*lines):
            tls.sendall("".join(line + "\r\n" for line in lines).encode())

        if mode.startswith("sasl-dialog-fail-cancel"):
            try:
                first_byte = tls.recv(1)
            except ConnectionResetError:
                first_byte = b""
            assert not first_byte, "cancelling the credential dialog sent IRC traffic"
            return
        expect("CAP LS 302")
        expect("NICK MFCProbe")
        expect("USER comicchat 0 * :Comic Chat")
        if mode == "sasl-fail-timeout":
            send("PING :timeout")
        elif mode == "sasl-fail-guest":
            send(":srv 001 MFCProbe :early welcome")
        elif mode == "sasl-fail-no-cap":
            send(":srv 421 * CAP :unknown command")
        else:
            send(":srv CAP * LS * :other-cap", ":srv CAP * LS :sasl=PLAIN,SESSION-TOKEN onyx/e2ee")
            expect("CAP REQ :sasl")
            if mode == "sasl-fail-nak":
                send(":srv CAP * NAK :sasl")
            else:
                send(":srv CAP * ACK :sasl")
                token = mode == "sasl-token"
                expect("AUTHENTICATE " + ("SESSION-TOKEN" if token else "PLAIN"))
                send("AUTHENTICATE +")
                secret = {"sasl-framing": b"x"*289, "sasl-long": b"y"*610}.get(mode, b"fixture-secret")
                encoded = base64.b64encode((b"" if token else b"\0") + b"stageacct\0" + secret).decode()
                for i in range(0, len(encoded), 400):
                    expect("AUTHENTICATE " + encoded[i:i+400])
                if len(encoded) % 400 == 0:
                    expect("AUTHENTICATE +")
                if mode == "sasl-fail-bad-proof":
                    send(":srv 904 * :rejected")
                elif mode == "sasl-fail-wrong-account":
                    send(":srv 900 * MFCProbe impostor :logged in")
                elif mode == "sasl-fail-no-account":
                    send(":srv 903 * :success")
                else:
                    send(":srv 900 * MFCProbe stageacct :logged in", ":srv 903 * :success")
                    expect("CAP END")
                    if mode == "sasl-fail-welcome-timeout":
                        send("PING :timeout")
                        assert wire.readline(1024) == b""
                        return
                    send(":srv NOTICE MFCProbe :SESSIONTOKEN stageacct fixture-secret expires=0",
                         ":srv 001 MFCProbe :welcome")
                    if mode == "sasl-policy-refresh":
                        send(":MFCProbe!id@host JOIN #test")
                        expect("IRCX")
                        send(":srv 800 MFCProbe 1 0 0 512 :OID=test")
                        expect("PROP #test SECURITY,encryption-policy")
                        send(":srv 818 MFCProbe #test SECURITY :e2ee=optional", ":srv 819 MFCProbe #test :end",
                             "PING :policy-check")
                        expect("PONG :allowed")
                        send("@batch=sync :op!id@host PROP #test encryption-policy :required", "PING :policy-check")
                        expect("PROP #test SECURITY,encryption-policy")
                        expect("PONG :locked")
                        send("@label=old :srv 818 MFCProbe #test SECURITY :e2ee=off",
                             "@label=old :srv 819 MFCProbe #test :end", "PING :policy-check")
                        expect("PONG :locked")
                        send(":srv 818 MFCProbe #test SECURITY :e2ee=required", ":srv 819 MFCProbe #test :end",
                             "PING :policy-check")
                        expect("PONG :locked")
                    if mode == "sasl-fail-registered-owner":
                        send(":srv REGISTER SUCCESS other :Account registered")
                    elif mode == "sasl-fail-labeled-owner":
                        send("@label=changed :srv NOTICE MFCProbe :You are now identified as other")
                    elif mode == "sasl-fail-logout":
                        send(":srv 901 MFCProbe :logged out")
                    else:
                        send(":other!id@host NOTICE MFCProbe :You are now identified as other",
                             ":srv NOTICE OtherNick :You are now identified as other", "PING :two")
                        assert wire.readline(1024) == b""
                        return
        assert wire.readline(1024) == b"", "account failure did not close the connection"


def server(listener, context, mode):
    with listener:
        connection, _ = listener.accept()
        with connection:
            connection.settimeout(15)
            hello = connection.recv(4096, socket.MSG_PEEK)
            assert hello.startswith(b"\x16\x03") and b"early-secret" not in hello
            if mode == "malformed":
                connection.recv(4096)
                connection.sendall(b"this is not a TLS record\r\n")
                return
            try:
                with context.wrap_socket(connection, server_side=True) as tls:
                    if mode.startswith("sasl-"):
                        account_flow(tls, mode)
                        return
                    if mode in {"policy","revokepending"}:
                        room_policy(tls,mode=="revokepending")
                        return
                    assert mode in {"accept", "backpressure"}, "unverified TLS session reached application data"
                    expected = b"OPER test-user fixture-only\r\n"
                    if mode == "backpressure":
                        time.sleep(0.2)
                        expected += b"".join(b"PRIVMSG #test :" + str(i).encode() + b" " + b"q" * 450 + b"\r\n" for i in range(110))
                    data = b""
                    while len(data) < len(expected):
                        block = tls.recv(2048)
                        assert block
                        data += block
                    assert data == expected
                    tls.sendall(b"PING :o")
                    tls.sendall(b"ne\r\nPING :two\r\n")
            except (ssl.SSLError, ConnectionResetError):
                if mode.startswith("sasl-") or mode in {"accept", "backpressure", "policy", "revokepending"}:
                    raise


def main():
    test = pathlib.Path(sys.argv[1]).resolve()
    fixture = pathlib.Path(__file__).resolve().parents[2] / "portable-client/tests/tls_fixture.h"
    values = dict(re.findall(r'char (\w+)\[\] = R"PEM\((.*?)\)PEM";', fixture.read_text(), re.S))
    with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(max_workers=1) as pool:
        root = pathlib.Path(tmp)
        for name, pem in values.items():
            (root / name).write_text(pem)
        ca = root / "root.der"
        ca.write_bytes(ssl.PEM_cert_to_DER_cert(values["ca"]))
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.minimum_version = ssl.TLSVersion.TLSv1_3
        ctx.load_cert_chain(root / "cert", root / "key")
        scenarios = [("accept", ca, "localhost"), ("accept", ca, "127.0.0.1"),
                                  ("untrusted", "system", "localhost"), ("wrong-name", ca, "wrong.invalid"),
                                  ("malformed", ca, "localhost"), ("backpressure", ca, "localhost")]
        if "--room-policy" in sys.argv[2:]:
            scenarios.extend((mode,ca,"localhost") for mode in ("policy","revokepending"))
            scenarios.extend(("sasl-" + case, ca, "localhost") for case in
                             ("plain", "token", "framing", "long", "policy-refresh", "fail-guest", "fail-timeout", "fail-no-cap",
                              "fail-nak", "fail-welcome-timeout", "fail-bad-proof", "fail-wrong-account", "fail-no-account", "fail-registered-owner", "fail-labeled-owner", "fail-logout"))
        native = pathlib.Path(sys.argv[sys.argv.index("--native-client") + 1]).resolve() if "--native-client" in sys.argv else None
        if native:
            scenarios.extend((mode, ca, "localhost") for mode in ("sasl-dialog-fail-cancel-plain", "sasl-dialog-fail-cancel-token"))
        for mode, trust, host in scenarios:
            listener = socket.socket()
            if mode == "backpressure":
                listener.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 2048)
            listener.bind(("127.0.0.1", 0))
            listener.listen()
            listener.settimeout(20)
            port = listener.getsockname()[1]
            result = pool.submit(server, listener, ctx, mode)
            args = [test, str(port), trust, host, mode]
            if "-dialog-" in mode:
                args.append(native)
            child = subprocess.run(args, timeout=25)
            if child.returncode:
                print(f"Native client exited with status 0x{child.returncode & 0xffffffff:08x}", flush=True)
            result.result(timeout=20)
            child.check_returncode()
            print(f"MFC ArmorTLS {mode} {host} passed")


if __name__ == "__main__":
    main()
