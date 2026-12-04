"""Check Comic Chat's native Cadence audio/video against a disposable TLS Onyx daemon."""
import argparse
import base64
import os
import queue
import threading
from contextlib import ExitStack
from pathlib import Path
import socket
import ssl
import subprocess
import tempfile
import time


def free_port(transport):
    with socket.socket(socket.AF_INET, transport) as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("daemon", "native", "dialog", "cert", "key", "ca"):
        cli.add_argument("--" + name, type=Path, required=True)
    args = cli.parse_args()
    ports = [free_port(socket.SOCK_STREAM) for _ in range(2)]
    media, native = (free_port(socket.SOCK_DGRAM) for _ in range(2))
    with tempfile.TemporaryDirectory() as temporary, ExitStack() as stack:
        cfg = Path(temporary) / "server.toml"
        cfg.write_text(f"""[node]
id = 1
[network]
name = "Onyx"
server_name = "localhost"
[listen]
host = "127.0.0.1"
irc = {ports[0]}
media = {media}
native_media = {native}
media_host = "127.0.0.1"
[tls]
enabled = true
port = {ports[1]}
cert_path = "{args.cert.resolve().as_posix()}"
key_path = "{args.key.resolve().as_posix()}"
[media]
enabled = true
native_media_require_mac = true
""", encoding="utf-8")
        process = subprocess.Popen([str(args.daemon.resolve()), str(cfg)], cwd=temporary,
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        stack.callback(process.wait, 10)
        stack.callback(process.terminate)
        tls = ssl.create_default_context(cafile=str(args.ca))
        tls.minimum_version = ssl.TLSVersion.TLSv1_3
        peers = []
        for nick in ("alice", "bob"):
            for _ in range(100):
                if process.poll() is not None:
                    raise RuntimeError("daemon exited before startup")
                try:
                    tcp = socket.create_connection(("127.0.0.1", ports[1]), timeout=3)
                    break
                except ConnectionRefusedError:
                    time.sleep(.05)
            else:
                raise TimeoutError("daemon listener")
            conn = stack.enter_context(tls.wrap_socket(tcp, server_hostname="localhost"))
            reader = stack.enter_context(conn.makefile("rb"))
            def send(line):
                conn.sendall((line+"\r\n").encode())
            def until(marker):
                for _ in range(100):
                    raw = reader.readline(8192)
                    if not raw:
                        raise RuntimeError("connection closed")
                    line = raw.decode().strip()
                    if marker in line:
                        return line
                    if " FAIL " in line:
                        raise RuntimeError("daemon refused media operation")
                raise RuntimeError("missing daemon reply")
            send("NICK "+nick)
            send("USER "+nick+" 0 * :Media test")
            until(" 001 ")
            send("JOIN #media")
            until(" 366 ")
            gui = subprocess.Popen([str(args.dialog.resolve()), "--signal-peer", nick],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                                   env={**os.environ, "QT_QPA_PLATFORM": "offscreen"})
            stack.callback(gui.wait, 5)
            stack.callback(gui.terminate)
            responses = queue.Queue()
            def read_dialog_output(pipe, replies):
                for line in pipe:
                    replies.put(line.rstrip("\r\n"))
                replies.put("")
            threading.Thread(target=read_dialog_output, args=(gui.stdout, responses), daemon=True).start()

            def dispatch(reply=None):
                if reply is not None:
                    gui.stdin.write(reply+"\n")
                    gui.stdin.flush()
                commands=[]
                for _ in range(6):
                    line=responses.get(timeout=8)
                    if not line:
                        raise RuntimeError("native dialog ended before signaling completed")
                    if line in ("END", "PREPARED"):
                        return commands,line
                    commands.append(line)
                raise RuntimeError("unexpected dialog signaling")
            commands,_=dispatch()
            assert len(commands)==1 and commands[0].startswith("PING :comic-media-")
            send(commands[0])
            commands,_=dispatch(until(" PONG localhost :"+commands[0].split(":",1)[1]))
            assert commands==["MEDIA JOIN #media voice","MEDIA JOIN #media video","MEDIA ANSWER #media cadencevox,cadencevis"]
            for command in commands:
                send(command)
            if not peers:
                refusal=until("FAIL MEDIA NO_OFFER")
                assert refusal.startswith(f":localhost NOTICE {nick} :FAIL MEDIA NO_OFFER: ")
                commands,_=dispatch(refusal)
                assert commands==["MEDIA OFFER #media cadencevox,cadencevis"]
                send(commands[0])
            ack=until("ACK #media codecs=cadencevox,cadencevis")
            action="OFFER-ACK" if not peers else "ANSWER-ACK"
            assert ack.startswith(f":localhost EVENT {nick} MEDIA {action} #media ")
            assert dispatch(ack)==([],"END")
            candidate=until(" MEDIA NATIVE #media ")
            assert candidate.startswith(f":localhost EVENT {nick} MEDIA NATIVE #media ")
            assert dispatch(candidate)==([],"END")
            key=until(" MEDIA NATIVE-MACKEY #media ")
            assert key.startswith(f":localhost EVENT {nick} MEDIA NATIVE-MACKEY #media ")
            # The dialog validates the key, then stops at the device boundary. Keep this disposable socket's server membership for
            # the synthetic sender/receiver during the data-plane checks.
            assert dispatch(key)==(["MEDIA LEAVE #media"],"PREPARED")
            assert gui.wait(timeout=5)==0
            print(f"Passed native Qt call signaling for {nick}")
            def field(line, name):
                return next(token[len(name)+1:] for token in line.split() if token.startswith(name+"="))
            assert field(candidate,"candidate") == f"127.0.0.1:{native}"
            stream = field(candidate,"stream")
            assert stream == field(key,"stream") and field(candidate,"mac") == "hmac-sha256-128"
            udp = stack.enter_context(socket.socket(socket.AF_INET,socket.SOCK_DGRAM))
            udp.bind(("127.0.0.1",0))
            udp.settimeout(3)
            peers.append((udp, stream, field(key,"key")))

        def codec(peer, verb, kind, packet=None):
            stdin = peer[1]+"\n"+peer[2]+"\n"
            if packet is not None:
                stdin += base64.b64encode(packet).decode()+"\n"
            return subprocess.run([str(args.native.resolve()), verb, kind], input=stdin, text=True,
                                  stdout=subprocess.PIPE, check=True, timeout=10).stdout
        a,b = peers
        target = ("127.0.0.1",native)
        b[0].sendto(base64.b64decode(codec(b,"encode","voice")),target)
        for kind in ("voice","video"):
            encoded = base64.b64decode(codec(a,"encode",kind))
            a[0].sendto(encoded,target)
            relayed, address = b[0].recvfrom(65535)
            assert address == target
            codec(b,"decode",kind,relayed)
            print(f"Passed real Onyx native {kind} relay and desktop decode")
if __name__ == "__main__":
    main()
