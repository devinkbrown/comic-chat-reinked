"""Check the pinned browser sender's handshake on a disposable authenticated WSS relay."""
import argparse
import contextlib
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time

from live_onyx_group import Wire, vacant_port
from live_onyx_media import free_port


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("daemon", "client-source", "cert", "key", "ca"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--wrap-peer", type=Path, help="optional native group-key wrap fixture executable")
    parser.add_argument("--ws-peer", type=Path, help="optional native signed binary WSS fixture executable")
    parser.add_argument("--owner-peer", type=Path, help="run the live native owner session in place of the fixed-vector relay scenario")
    parser.add_argument("--owner-ending", choices=("leave","mute","device","cap","policy"), default="leave")
    parser.add_argument("--qt-seam", action="store_true", help="exercise queued Qt endpoint checks on the supplied Qt owner peer")
    parser.add_argument("--armor-wss-probe", type=Path, help="exercise the standalone verified Qt transport")
    args = parser.parse_args()
    if args.qt_seam and not args.owner_peer:
        parser.error("--qt-seam requires --owner-peer")
    if args.owner_peer and (args.ws_peer or args.wrap_peer):
        parser.error("the live-owner and independent wire-vector fixtures run in separate disposable daemons")
    ports = set()
    while len(ports) < 3:
        ports.add(vacant_port())
    irc, tls, wss = ports
    udp_ports = set()
    while len(udp_ports) < 2:
        udp_ports.add(free_port(socket.SOCK_DGRAM))
    media, native = udp_ports
    with tempfile.TemporaryDirectory() as tmp, contextlib.ExitStack() as stack:
        config = Path(tmp) / "onyx.toml"
        config.write_text(f"""[node]
id = 1
[network]
name = "Onyx"
server_name = "localhost"
[listen]
host = "127.0.0.1"
irc = {irc}
ws = {wss}
media = {media}
native_media = {native}
media_host = "127.0.0.1"
[tls]
enabled = true
port = {tls}
cert_path = "{args.cert.resolve().as_posix()}"
key_path = "{args.key.resolve().as_posix()}"
dns_name = "localhost"
[sasl]
enabled = true
account_db = "accounts.db"
[accounts]
pbkdf2_rounds = 10000
[media]
enabled = true
ws_media_relay = true
ws_media_require_mac = true
[limits]
num_shards = 1
""", encoding="utf-8")
        daemon = subprocess.Popen([args.daemon.resolve(), config], cwd=tmp,
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        stack.callback(daemon.wait, 10)
        stack.callback(daemon.terminate)
        for _ in range(100):
            if daemon.poll() is not None:
                raise RuntimeError("Daemon exited before startup")
            try:
                with socket.create_connection(("127.0.0.1", irc), .1):
                    break
            except OSError:
                time.sleep(.05)
        else:
            raise TimeoutError("Daemon listener")
        for account in ("alice", "bob"):
            with contextlib.closing(Wire(tls, args.ca, account, timeout=45)) as bootstrap:
                bootstrap.send("QUIT :Account created for SASL fixture")
        if args.armor_wss_probe:
            command = [args.armor_wss_probe.resolve(), "localhost", str(wss)]
            env = {**os.environ, "COMIC_CHAT_CA_FILE": str(args.ca.resolve()),
                   "ONYX_FIXTURE_PASSWORD": "disposable-alice-password"}
            for changes in ({"COMIC_CHAT_CA_FILE": str(Path(tmp) / "missing-ca")},
                            {"ONYX_FIXTURE_PASSWORD": "wrong-password"}):
                if subprocess.run(command, env={**env, **changes}, timeout=20).returncode != 1:
                    raise AssertionError("Unexpected result for invalid trust or credentials")
            subprocess.run(command, env=env, check=True, timeout=20)
            return
        oracle = Path(__file__).resolve().parents[3] / "armortls/tests/media_handshake_oracle.mjs"
        native_args = [args.wrap_peer.resolve()] if args.wrap_peer else []
        if args.ws_peer:
            native_args = [args.wrap_peer.resolve() if args.wrap_peer else "", args.ws_peer.resolve()]
        if args.owner_peer:
            for name in ("alice", "bob"):
                (Path(tmp) / name).mkdir()
            native_args = ["", "", args.owner_peer.resolve(), tmp]
        subprocess.run(["node", oracle, args.client_source.resolve(), str(wss), *native_args], check=True, timeout=120,
                       env={**os.environ, "ONYX_QT_SEAM": "1" if args.qt_seam else "0", "ONYX_FIXTURE_ENDING": args.owner_ending, "NODE_EXTRA_CA_CERTS": str(args.ca.resolve()),
                            "NODE_TLS_REJECT_UNAUTHORIZED": "1"})


if __name__ == "__main__":
    main()
