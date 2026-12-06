"""Verify both native MFC account mechanisms against a disposable local Onyx daemon."""
import os
from pathlib import Path
import re
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import base64
import hashlib
import hmac
import struct


def totp(secret, when):
    """RFC 6238 code (SHA-1, 6 digits, 30 s), as the daemon's authenticator URI says."""
    key = base64.b32decode(secret + "=" * (-len(secret) % 8))
    digest = hmac.new(key, struct.pack(">Q", int(when) // 30), hashlib.sha1).digest()
    offset = digest[-1] & 15
    return "%06d" % ((struct.unpack(">I", digest[offset:offset + 4])[0] & 0x7fffffff) % 1000000)


def run(server, client, native=None):
    fixture = Path(__file__).resolve().parents[3] / "clients/portable/tests/tls_fixture.h"
    with tempfile.TemporaryDirectory(prefix="native-onyx-account-") as directory:
        root = Path(directory)
        certs = dict(re.findall(r'char (ca|cert|key)\[\] = R"PEM\((.*?)\)PEM";', fixture.read_text(), re.S))
        for name, pem in certs.items():
            (root / name).write_text(pem, encoding="ascii")
        der = root / "root.der"
        der.write_bytes(ssl.PEM_cert_to_DER_cert(certs["ca"]))
        with socket.socket() as a, socket.socket() as b:
            a.bind(("127.0.0.1", 0))
            b.bind(("127.0.0.1", 0))
            plain, tls = a.getsockname()[1], b.getsockname()[1]
        config = root / "onyx.toml"
        config.write_text(f"""[node]
id = 1
[network]
server_name = "localhost"
[listen]
host = "127.0.0.1"
irc = {plain}
[tls]
enabled = true
port = {tls}
cert_path = "cert"
key_path = "key"
dns_name = "localhost"
[sasl]
enabled = true
account_db = "accounts.db"
[accounts]
pbkdf2_rounds = 10000
[limits]
num_shards = 1
""", encoding="ascii")
        # Keep the daemon's output so a start-up failure explains itself.
        daemon_log = open(root / "onyx.log", "wb")

        def daemon_output():
            daemon_log.flush()
            text = (root / "onyx.log").read_text(errors="replace")[-4000:]
            return "\n--- Onyx output ---\n" + (text or "(none)")

        daemon = subprocess.Popen([server, config], cwd=root, stdout=daemon_log, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 20
            while True:
                if daemon.poll() is not None:
                    raise RuntimeError("Onyx fixture exited before becoming ready" + daemon_output())
                try:
                    with socket.create_connection(("127.0.0.1", plain), .2):
                        break
                except OSError:
                    if time.monotonic() >= deadline:
                        raise TimeoutError("Onyx did not start" + daemon_output())
                    time.sleep(.05)
            ctx = ssl.create_default_context(cafile=str(root / "ca"))
            with ctx.wrap_socket(socket.create_connection(("127.0.0.1", tls), timeout=15),
                                 server_hostname="localhost") as provisioner, provisioner.makefile("rb") as lines:
                def until(marker):
                    for _ in range(500):
                        line = lines.readline(16384)
                        if not line:
                            break
                        if marker in line:
                            return line
                    raise RuntimeError("Onyx provisioning failed")

                def probe(mode, secret, **extra):
                    args = [client, str(tls), der, "localhost", mode]
                    if "-dialog-" in mode:
                        args.append(native)
                    subprocess.run(args, cwd=root, check=True, timeout=25,
                                   env=dict(os.environ, NATIVE_SASL_TEST_SECRET=secret, **extra))

                password = "stage-test-password-2026"
                provisioner.sendall(b"NICK Provisioner\r\nUSER fixture 0 * :fixture\r\n")
                until(b" 001 ")
                provisioner.sendall(f"REGISTER stageacct * {password}\r\n".encode())
                until(b"REGISTER SUCCESS")
                probe("live-dialog-plain" if native else "live-plain", password)
                if native:
                    probe("live-dialog-fail-rejected-plain", "wrong-fixture-password")
                    probe("live-dialog-fail-cancel-plain", password)
                provisioner.sendall(b"SESSIONTOKEN\r\n")
                line = until(b" :SESSIONTOKEN stageacct ")
                token = re.search(rb"\bsst_[0-9a-f]{32}\b", line)
                if token is None:
                    raise RuntimeError("Onyx did not issue a fixture token")
                if native:
                    probe("live-dialog-fail-cancel-token", token[0].decode("ascii"))
                probe("live-dialog-token" if native else "live-token", token[0].decode("ascii"))
                if native:
                    print("Verified shipped password/token dialogs on private desktops, masked entries, rejected password, and cancellation")
                if native:
                    provisioner.sendall(b"REGISTER stageother * other-fixture-password\r\n")
                    until(b"REGISTER SUCCESS stageother")
                    def send_peer_notice():
                        until(b" NOTICE Provisioner :account origin fixture ready")
                        provisioner.sendall(b"NOTICE MFCProbe :You are now identified as stageother\r\n")

                    peer = threading.Thread(target=send_peer_notice, daemon=True)
                    peer.start()
                    try:
                        probe("live-fail-owner-switch", password)
                    finally:
                        peer.join(20)
                    print("The native client kept its owner after an ordinary peer notice, fenced reauthentication commands and retired the owner on the actual server notice")
                    # Two-factor sign-in: SASL proves the password, the daemon
                    # refuses it without a code, and IDENTIFY completes it.
                    # REGISTER stageother moved the provisioner to that account.
                    provisioner.sendall(f"IDENTIFY stageacct {password}\r\n".encode())
                    until(b"You are now identified as stageacct")
                    provisioner.sendall(b"TOTP ENROLL\r\n")
                    secret = re.search(rb"secret=([A-Z2-7]+)", until(b"otpauth://"))[1].decode("ascii")
                    provisioner.sendall(f"TOTP CONFIRM {totp(secret, time.time())}\r\n".encode())
                    until(b"two-factor authentication is now ACTIVE")
                    # The confirmation used this step's code; the replay guard
                    # refuses it again, so sign in with the next step's code.
                    probe("live-dialog-2fa", password, NATIVE_SASL_TEST_CODE=totp(secret, time.time() + 30))
                    print("Native MFC completed Onyx two-factor sign-in: SCRAM proof, code dialog, IDENTIFY and held welcome")
                print("Native MFC authenticated account stageacct over verified ArmorTLS with SCRAM-SHA-512 and SESSION-TOKEN")
        finally:
            daemon.terminate()
            try:
                daemon.wait(5)
            except subprocess.TimeoutExpired:
                daemon.kill()
                daemon.wait()
            daemon_log.close()


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
