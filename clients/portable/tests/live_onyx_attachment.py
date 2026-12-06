"""Run the Qt attachment test against two disposable localhost Onyx daemons."""
import argparse
import os
from pathlib import Path
import re
import socket
import subprocess
import tempfile
import time


def run(server, client, exact):
    with tempfile.TemporaryDirectory(prefix="comic-chat-onyx-") as directory:
        root = Path(directory)
        fixture = Path(__file__).with_name("tls_fixture.h").read_text()
        for name, pem in re.findall(r'char (ca|cert|key)\[\] = R"PEM\((.*?)\)PEM";', fixture, re.S):
            path = root / f"{name}.pem"
            path.write_text(pem, encoding="ascii")
            path.chmod(0o600)
        with socket.socket() as plain, socket.socket() as tls:
            plain.bind(("127.0.0.1", 0))
            tls.bind(("127.0.0.1", 0))
            plain_port, tls_port = plain.getsockname()[1], tls.getsockname()[1]
        config = root / "test.toml"
        config.write_text(f"""[node]
id = 1
[network]
server_name = "localhost"
[listen]
host = "127.0.0.1"
irc = {plain_port}
[tls]
enabled = true
port = {tls_port}
cert_path = "cert.pem"
key_path = "key.pem"
dns_name = "localhost"
[sasl]
enabled = true
account_db = "accounts.db"
[accounts]
pbkdf2_rounds = 10000
[sessions]
resume_composite_issuance = {str(exact).lower()}
[limits]
num_shards = 1
""", encoding="utf-8")
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", COMIC_CHAT_CA_FILE=str(root / "ca.pem"))
        with subprocess.Popen([server, config], cwd=root, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as daemon:
            try:
                deadline = time.monotonic() + 20
                while True:
                    if daemon.poll() is not None:
                        raise RuntimeError(f"Onyx failed to start (exit {daemon.returncode})")
                    try:
                        with socket.create_connection(("127.0.0.1", plain_port), timeout=0.25):
                            break
                    except OSError:
                        if time.monotonic() >= deadline:
                            raise TimeoutError("Onyx loopback listener did not start")
                        time.sleep(0.05)
                subprocess.run([client, "--live-onyx-attachment", str(plain_port), str(tls_port)],
                               env=env, cwd=root, timeout=90, check=True)
            finally:
                daemon.terminate()
                try:
                    daemon.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    daemon.kill()
                    daemon.wait()
        print("Passed Onyx", "exact attachment restore" if exact else "legacy logical session resume",
              "with private replies, sibling messages, read markers and bouncer rewind")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server", type=Path, help="Onyx Server executable")
    parser.add_argument("client_test", type=Path, help="Built qt_irc_test executable")
    args = parser.parse_args()
    for exact in (False, True):
        run(args.server.resolve(), args.client_test.resolve(), exact)
